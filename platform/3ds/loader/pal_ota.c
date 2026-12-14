/*
 * PSX2CTR New 3DS OTA Updater Engine (BUILD_MODE=runner / PS1_SPLIT_RUNNER).
 *
 * Transport : libcurl + mbedTLS (embedded minimal GitHub root CA bundle)
 * Integrity : Ed25519 signature over manifest.json + streaming SHA-256 over artifacts
 * Install   : atomic hooks.p2c / .3dsx replace, or am:net CIA self-install + APT relaunch
 */

#ifdef PS1_SPLIT_RUNNER

#include "pal_ota.h"
#include "pal_ota_verify.h"
#include "ps1_abi.h"
#include "pal_3ds.h"

#include <3ds.h>
#include <curl/curl.h>
#include <mbedtls/sha256.h>

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Embedded minimal root CA bundle (generated via bin2s from platform/3ds/certs/cacert.pem) */
extern const uint8_t cacert_pem[];
extern const uint32_t cacert_pem_size;

/*
 * Baked-in Ed25519 release signing public key (64 hex chars = 32 bytes).
 * Override at build time with: make BUILD_MODE=runner OTA_DEV_PUBKEY=<64-hex>
 */
#ifndef PAL_OTA_PUBKEY_HEX
#define PAL_OTA_PUBKEY_HEX \
    "36a71bc202b797575c5d559e08d288fc922c0a865655261225917520de187958"
#endif

#define OTA_SOC_BUF_ALIGN  0x1000u
#define OTA_SOC_BUF_SIZE   0x20000u  /* 128 KB aligned SOC context buffer */
#define OTA_MAX_MANIFEST   (64u * 1024u)
#define OTA_TMP_DIR        "sdmc:/psx2ctr/.tmp"

static u32  *g_soc_buf       = NULL;
static bool  g_ac_inited     = false;
static bool  g_soc_inited    = false;
static bool  g_curl_inited   = false;

const char *pal_ota_get_runner_version(void) {
    return PAL_RUNNER_VERSION;
}

static bool get_baked_pubkey(uint8_t out_pub[32], char *err, size_t err_cap) {
    if (!pal_ota_parse_hex(PAL_OTA_PUBKEY_HEX, out_pub, 32)) {
        snprintf(err, err_cap, "Invalid baked-in Ed25519 public key");
        return false;
    }
    uint8_t any = 0;
    for (int i = 0; i < 32; i++) any |= out_pub[i];
    if (any == 0) {
        snprintf(err, err_cap, "No release public key configured (set OTA_DEV_PUBKEY)");
        return false;
    }
    return true;
}

/* ============================================================================
 * Session lifecycle (zero FCRAM retained after pal_ota_session_end)
 * ============================================================================ */

bool pal_ota_session_begin(char *err, size_t err_cap) {
    if (g_curl_inited) return true;

    if (R_SUCCEEDED(acInit())) {
        g_ac_inited = true;
    }

    g_soc_buf = (u32 *)memalign(OTA_SOC_BUF_ALIGN, OTA_SOC_BUF_SIZE);
    if (!g_soc_buf) {
        snprintf(err, err_cap, "Out of memory allocating 128KB SOC buffer");
        pal_ota_session_end();
        return false;
    }

    Result rc = socInit(g_soc_buf, OTA_SOC_BUF_SIZE);
    if (R_FAILED(rc)) {
        snprintf(err, err_cap, "socInit failed (0x%08lX)", (unsigned long)rc);
        pal_ota_session_end();
        return false;
    }
    g_soc_inited = true;

    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        snprintf(err, err_cap, "curl_global_init failed");
        pal_ota_session_end();
        return false;
    }
    g_curl_inited = true;
    return true;
}

void pal_ota_session_end(void) {
    if (g_curl_inited) {
        curl_global_cleanup();
        g_curl_inited = false;
    }
    if (g_soc_inited) {
        socExit();
        g_soc_inited = false;
    }
    if (g_soc_buf) {
        free(g_soc_buf);
        g_soc_buf = NULL;
    }
    if (g_ac_inited) {
        acExit();
        g_ac_inited = false;
    }
}

/* ============================================================================
 * libcurl helpers (RAM download & streaming SD download with SHA-256)
 * ============================================================================ */

typedef struct {
    uint8_t *buf;
    size_t   len;
    size_t   cap;
    bool     overflow;
} RamSink;

typedef struct {
    FILE                  *fp;
    mbedtls_sha256_context sha;
    uint32_t               written;
    bool                   io_err;
} FileShaSink;

typedef struct {
    PalOtaProgressFn cb;
    void            *user;
    const char      *stage;
    bool             cancelled;
} ProgressCtx;

static size_t curl_ram_write(void *ptr, size_t size, size_t nmemb, void *userdata) {
    RamSink *s = (RamSink *)userdata;
    size_t n = size * nmemb;
    if (n == 0) return 0;
    if (s->len + n > s->cap) {
        s->overflow = true;
        return 0;
    }
    memcpy(s->buf + s->len, ptr, n);
    s->len += n;
    return n;
}

static size_t curl_file_sha_write(void *ptr, size_t size, size_t nmemb, void *userdata) {
    FileShaSink *s = (FileShaSink *)userdata;
    size_t n = size * nmemb;
    if (n == 0) return 0;
    if (fwrite(ptr, 1, n, s->fp) != n) {
        s->io_err = true;
        return 0;
    }
    mbedtls_sha256_update_ret(&s->sha, (const unsigned char *)ptr, n);
    s->written += (uint32_t)n;
    return n;
}

static int curl_xfer_progress(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                              curl_off_t ultotal, curl_off_t ulnow) {
    (void)ultotal;
    (void)ulnow;
    ProgressCtx *p = (ProgressCtx *)clientp;
    if (!p || !p->cb) return 0;
    if (!p->cb(p->stage, (uint32_t)dlnow, (uint32_t)dltotal, p->user)) {
        p->cancelled = true;
        return 1; /* Abort transfer */
    }
    return 0;
}

static CURL *ota_curl_create(const char *url, long timeout_sec, ProgressCtx *pctx) {
    CURL *c = curl_easy_init();
    if (!c) return NULL;

    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "PSX2CTR-Runner/" PAL_RUNNER_VERSION);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout_sec);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);

    if (strncmp(url, "https://", 8) == 0) {
        struct curl_blob ca_blob;
        ca_blob.data  = (void *)cacert_pem;
        ca_blob.len   = (size_t)cacert_pem_size;
        ca_blob.flags = CURL_BLOB_NOCOPY;
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &ca_blob);
    }

    if (pctx && pctx->cb) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, curl_xfer_progress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, pctx);
    }
    return c;
}

static void format_curl_err(CURLcode rc, long http_code, char *err, size_t cap) {
    if (http_code >= 400) {
        snprintf(err, cap, "HTTP %ld (%s)", http_code, curl_easy_strerror(rc));
        return;
    }
    if (rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_COULDNT_CONNECT) {
        u32 wifi = 0;
        if (g_ac_inited && R_SUCCEEDED(ACU_GetWifiStatus(&wifi)) && wifi == 0) {
            snprintf(err, cap, "Offline: Wi-Fi is not connected");
            return;
        }
    }
    snprintf(err, cap, "Network error: %s (rc=%d)", curl_easy_strerror(rc), (int)rc);
}

static int ota_http_get_ram(const char *url, uint8_t *buf, size_t cap, size_t *out_len,
                            const char *stage, PalOtaProgressFn cb, void *user,
                            bool *out_cancelled, char *err, size_t err_cap) {
    if (out_cancelled) *out_cancelled = false;
    RamSink sink = { buf, 0, cap, false };
    ProgressCtx pctx = { cb, user, stage, false };

    CURL *c = ota_curl_create(url, 30L, &pctx);
    if (!c) {
        snprintf(err, err_cap, "curl_easy_init failed");
        return -1;
    }
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, curl_ram_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);

    CURLcode rc = curl_easy_perform(c);
    long http_code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(c);

    if (pctx.cancelled) {
        if (out_cancelled) *out_cancelled = true;
        snprintf(err, err_cap, "Cancelled by user");
        return -2;
    }
    if (sink.overflow) {
        snprintf(err, err_cap, "Remote file exceeds %u byte limit", (unsigned)cap);
        return -1;
    }
    if (rc != CURLE_OK) {
        format_curl_err(rc, http_code, err, err_cap);
        return -1;
    }
    *out_len = sink.len;
    return 0;
}

static int ota_http_download_verified(const PalOtaArtifact *art, const char *tmp_path,
                                      PalOtaProgressFn cb, void *user,
                                      bool *out_cancelled, char *err, size_t err_cap) {
    if (out_cancelled) *out_cancelled = false;
    mkdir("sdmc:/psx2ctr", 0777);
    mkdir(OTA_TMP_DIR, 0777);

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        snprintf(err, err_cap, "Cannot create temp file %s", tmp_path);
        return -1;
    }

    FileShaSink sink;
    memset(&sink, 0, sizeof(sink));
    sink.fp = fp;
    mbedtls_sha256_init(&sink.sha);
    mbedtls_sha256_starts_ret(&sink.sha, 0);

    ProgressCtx pctx = { cb, user, "Downloading...", false };
    CURL *c = ota_curl_create(art->url, 180L, &pctx);
    if (!c) {
        mbedtls_sha256_free(&sink.sha);
        fclose(fp);
        unlink(tmp_path);
        snprintf(err, err_cap, "curl_easy_init failed");
        return -1;
    }
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, curl_file_sha_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);

    CURLcode rc = curl_easy_perform(c);
    long http_code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(c);
    fclose(fp);

    uint8_t actual_sha[32];
    mbedtls_sha256_finish_ret(&sink.sha, actual_sha);
    mbedtls_sha256_free(&sink.sha);

    if (pctx.cancelled) {
        unlink(tmp_path);
        if (out_cancelled) *out_cancelled = true;
        snprintf(err, err_cap, "Cancelled by user");
        return -2;
    }
    if (sink.io_err) {
        unlink(tmp_path);
        snprintf(err, err_cap, "SD card write failed (disk full?)");
        return -1;
    }
    if (rc != CURLE_OK) {
        unlink(tmp_path);
        format_curl_err(rc, http_code, err, err_cap);
        return -1;
    }

    if (cb) cb("Verifying SHA-256...", art->size, art->size, user);

    if (sink.written != art->size) {
        unlink(tmp_path);
        snprintf(err, err_cap, "Size mismatch (got %lu, expected %lu)",
                 (unsigned long)sink.written, (unsigned long)art->size);
        return -1;
    }
    if (memcmp(actual_sha, art->sha256, 32) != 0) {
        unlink(tmp_path);
        snprintf(err, err_cap, "SHA-256 verification FAILED (artifact corrupted)");
        return -1;
    }
    return 0;
}

static void derive_sig_url(const char *manifest_url, char *sig_url, size_t cap) {
    size_t n = strlen(manifest_url);
    if (n > 5 && strcmp(manifest_url + n - 5, ".json") == 0) {
        snprintf(sig_url, cap, "%.*s.sig", (int)(n - 5), manifest_url);
    } else {
        snprintf(sig_url, cap, "%s.sig", manifest_url);
    }
}

static int fetch_manifest_and_sig(const char *manifest_url,
                                  uint8_t **out_json, size_t *out_json_len,
                                  uint8_t out_sig[64],
                                  PalOtaProgressFn cb, void *user,
                                  bool *out_cancelled, char *err, size_t err_cap) {
    *out_json = NULL;
    *out_json_len = 0;

    uint8_t *json_buf = (uint8_t *)malloc(OTA_MAX_MANIFEST);
    if (!json_buf) {
        snprintf(err, err_cap, "Out of memory for manifest");
        return -1;
    }

    if (cb) cb("Fetching manifest...", 0, 0, user);
    size_t json_len = 0;
    int rc = ota_http_get_ram(manifest_url, json_buf, OTA_MAX_MANIFEST, &json_len,
                              "Fetching manifest...", cb, user, out_cancelled, err, err_cap);
    if (rc != 0) {
        free(json_buf);
        return rc;
    }

    char sig_url[300];
    derive_sig_url(manifest_url, sig_url, sizeof(sig_url));

    uint8_t sig_buf[64];
    size_t sig_len = 0;
    rc = ota_http_get_ram(sig_url, sig_buf, sizeof(sig_buf), &sig_len,
                          "Fetching signature...", cb, user, out_cancelled, err, err_cap);
    if (rc != 0) {
        free(json_buf);
        return rc;
    }
    if (sig_len != 64) {
        free(json_buf);
        snprintf(err, err_cap, "Invalid manifest.sig size (%u != 64)", (unsigned)sig_len);
        return -1;
    }

    *out_json = json_buf;
    *out_json_len = json_len;
    memcpy(out_sig, sig_buf, 64);
    return 0;
}

static bool atomic_replace_with_backup(const char *tmp_path, const char *dst_path,
                                       char *err, size_t err_cap) {
    char bak_path[300];
    snprintf(bak_path, sizeof(bak_path), "%s.bak", dst_path);

    struct stat st;
    bool had_existing = (stat(dst_path, &st) == 0);
    if (had_existing) {
        unlink(bak_path);
        if (rename(dst_path, bak_path) != 0) {
            snprintf(err, err_cap, "Failed to backup %s", dst_path);
            return false;
        }
    }

    if (rename(tmp_path, dst_path) != 0) {
        if (had_existing) {
            rename(bak_path, dst_path);
        }
        snprintf(err, err_cap, "Failed to move update into %s", dst_path);
        return false;
    }
    return true;
}

/* ============================================================================
 * Game OTA metadata (sdmc:/psx2ctr/<game_dir>/ota.json)
 * ============================================================================ */

static void read_game_ota_file(const char *game_dir,
                               char *manifest_url, size_t url_cap,
                               char *repo, size_t repo_cap,
                               char *installed_ver, size_t ver_cap) {
    if (manifest_url && url_cap) manifest_url[0] = '\0';
    if (repo && repo_cap) repo[0] = '\0';
    if (installed_ver && ver_cap) installed_ver[0] = '\0';

    char path[256];
    snprintf(path, sizeof(path), "sdmc:/psx2ctr/%s/ota.json", game_dir);
    FILE *fp = fopen(path, "rb");
    if (!fp) return;

    char buf[1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';

    pal_ota_parse_game_ota_config(buf, n,
                                  manifest_url, url_cap,
                                  repo, repo_cap,
                                  installed_ver, ver_cap);
}

static void write_game_ota_file(const char *game_dir,
                                const char *manifest_url,
                                const char *repo,
                                const char *installed_ver) {
    char path[256];
    snprintf(path, sizeof(path), "sdmc:/psx2ctr/%s/ota.json", game_dir);
    FILE *fp = fopen(path, "wb");
    if (!fp) return;

    fprintf(fp, "{\n");
    bool first = true;
    if (repo && repo[0]) {
        fprintf(fp, "  \"repo\": \"%s\"", repo);
        first = false;
    }
    if (manifest_url && manifest_url[0]) {
        fprintf(fp, "%s  \"manifest_url\": \"%s\"", first ? "" : ",\n", manifest_url);
        first = false;
    }
    if (installed_ver && installed_ver[0]) {
        fprintf(fp, "%s  \"installed_version\": \"%s\"", first ? "" : ",\n", installed_ver);
    }
    fprintf(fp, "\n}\n");
    fclose(fp);
}

void pal_ota_read_game_meta(const char *game_dir,
                            char *out_ver, size_t ver_cap,
                            char *out_repo, size_t repo_cap) {
    char dummy_url[8];
    read_game_ota_file(game_dir, dummy_url, sizeof(dummy_url),
                       out_repo, repo_cap, out_ver, ver_cap);
}

/* ============================================================================
 * CIA Self-Install (am:net) & Relaunch (APT)
 * ============================================================================ */

static bool install_cia_file(const char *cia_path, uint32_t total_size,
                             PalOtaProgressFn cb, void *user,
                             char *err, size_t err_cap) {
    Result rc = amInit();
    if (R_FAILED(rc)) {
        snprintf(err, err_cap, "amInit failed (0x%08lX)", (unsigned long)rc);
        return false;
    }

    FILE *fp = fopen(cia_path, "rb");
    if (!fp) {
        amExit();
        snprintf(err, err_cap, "Failed to reopen verified CIA");
        return false;
    }

    Handle cia_handle = 0;
    rc = AM_StartCiaInstall(MEDIATYPE_SD, &cia_handle);
    if (R_FAILED(rc)) {
        fclose(fp);
        amExit();
        snprintf(err, err_cap, "AM_StartCiaInstall failed (0x%08lX)", (unsigned long)rc);
        return false;
    }

    uint8_t *chunk = (uint8_t *)malloc(64u * 1024u);
    if (!chunk) {
        AM_CancelCIAInstall(cia_handle);
        fclose(fp);
        amExit();
        snprintf(err, err_cap, "Out of memory for CIA install buffer");
        return false;
    }

    u64 offset = 0;
    bool ok = true;
    while (true) {
        size_t n = fread(chunk, 1, 64u * 1024u, fp);
        if (n == 0) break;
        u32 written = 0;
        rc = FSFILE_Write(cia_handle, &written, offset, chunk, (u32)n, 0);
        if (R_FAILED(rc) || written != (u32)n) {
            snprintf(err, err_cap, "FSFILE_Write CIA failed (0x%08lX)", (unsigned long)rc);
            ok = false;
            break;
        }
        offset += written;
        if (cb) cb("Installing CIA...", (uint32_t)offset, total_size, user);
    }

    free(chunk);
    fclose(fp);

    if (!ok) {
        AM_CancelCIAInstall(cia_handle);
        amExit();
        return false;
    }

    rc = AM_FinishCiaInstall(cia_handle);
    amExit();
    if (R_FAILED(rc)) {
        snprintf(err, err_cap, "AM_FinishCiaInstall failed (0x%08lX)", (unsigned long)rc);
        return false;
    }
    return true;
}

bool pal_ota_relaunch_self_cia(char *err, size_t err_cap) {
    Result rc = APT_PrepareToDoApplicationJump(0, PAL_RUNNER_TITLE_ID, MEDIATYPE_SD);
    if (R_FAILED(rc)) {
        if (err && err_cap) {
            snprintf(err, err_cap, "APT_PrepareToDoApplicationJump failed (0x%08lX)", (unsigned long)rc);
        }
        return false;
    }
    rc = APT_DoApplicationJump(NULL, 0, NULL);
    if (R_FAILED(rc)) {
        if (err && err_cap) {
            snprintf(err, err_cap, "APT_DoApplicationJump failed (0x%08lX)", (unsigned long)rc);
        }
        return false;
    }
    return true;
}

/* ============================================================================
 * Public Update Entry Points
 * ============================================================================ */

PalOtaResult pal_ota_update_runner(const char *argv0,
                                   PalOtaProgressFn progress_cb, void *progress_user,
                                   char *out_msg, size_t msg_cap) {
    uint8_t pubkey[32];
    if (!get_baked_pubkey(pubkey, out_msg, msg_cap)) {
        return PAL_OTA_RES_ERROR;
    }

    uint8_t *json = NULL;
    size_t json_len = 0;
    uint8_t sig[64];
    bool cancelled = false;
    int rc = fetch_manifest_and_sig(PAL_OTA_RUNNER_MANIFEST_URL,
                                    &json, &json_len, sig,
                                    progress_cb, progress_user,
                                    &cancelled, out_msg, msg_cap);
    if (cancelled) return PAL_OTA_RES_CANCELLED;
    if (rc != 0) return PAL_OTA_RES_ERROR;

    if (progress_cb) progress_cb("Verifying Ed25519...", 0, 0, progress_user);

    PalOtaRunnerManifest m;
    int vrc = pal_ota_verify_and_parse_runner(json, json_len, sig, pubkey,
                                              PS1_ABI_MAJOR, PAL_RUNNER_VERSION,
                                              &m, out_msg, msg_cap);
    free(json);

    if (vrc == PAL_OTA_OK_UP_TO_DATE) {
        snprintf(out_msg, msg_cap, "Runner is up to date (v%s)", PAL_RUNNER_VERSION);
        return PAL_OTA_RES_UP_TO_DATE;
    }
    if (vrc != PAL_OTA_OK_UPDATE_AVAILABLE) {
        return PAL_OTA_RES_ERROR;
    }

    bool is_3dsx = envIsHomebrew();
    const PalOtaArtifact *art = is_3dsx ? &m.runner_3dsx : &m.runner_cia;
    if (!art->present) {
        snprintf(out_msg, msg_cap, "Manifest missing %s artifact", is_3dsx ? "runner_3dsx" : "runner_cia");
        return PAL_OTA_RES_ERROR;
    }

    const char *tmp_path = is_3dsx ? OTA_TMP_DIR "/runner.3dsx.tmp" : OTA_TMP_DIR "/runner.cia.tmp";
    rc = ota_http_download_verified(art, tmp_path, progress_cb, progress_user,
                                    &cancelled, out_msg, msg_cap);
    if (cancelled) return PAL_OTA_RES_CANCELLED;
    if (rc != 0) return PAL_OTA_RES_ERROR;

    if (is_3dsx) {
        if (progress_cb) progress_cb("Installing .3dsx...", 0, 0, progress_user);
        char target[256];
        if (argv0 && argv0[0]) {
            size_t alen = strlen(argv0);
            if (alen > 5 && strcasecmp(argv0 + alen - 5, ".3dsx") == 0) {
                if (strncmp(argv0, "sdmc:", 5) == 0) {
                    snprintf(target, sizeof(target), "%.255s", argv0);
                } else if (argv0[0] == '/') {
                    snprintf(target, sizeof(target), "sdmc:%.249s", argv0);
                } else {
                    snprintf(target, sizeof(target), "sdmc:/%.248s", argv0);
                }
            } else {
                snprintf(target, sizeof(target), "sdmc:/3ds/PSX2CTR.3dsx");
            }
        } else {
            snprintf(target, sizeof(target), "sdmc:/3ds/PSX2CTR.3dsx");
        }

        if (!atomic_replace_with_backup(tmp_path, target, out_msg, msg_cap)) {
            unlink(tmp_path);
            return PAL_OTA_RES_ERROR;
        }
        snprintf(out_msg, msg_cap, "Updated Runner to v%s! Relaunch %s", m.version, target);
        return PAL_OTA_RES_UPDATED_3DSX;
    } else {
        if (progress_cb) progress_cb("Installing CIA...", 0, art->size, progress_user);
        bool ok = install_cia_file(tmp_path, art->size, progress_cb, progress_user, out_msg, msg_cap);
        unlink(tmp_path);
        if (!ok) return PAL_OTA_RES_ERROR;
        snprintf(out_msg, msg_cap, "Installed Runner CIA v%s!", m.version);
        return PAL_OTA_RES_UPDATED_CIA;
    }
}

PalOtaResult pal_ota_update_hooks(const char *game_id, const char *game_dir,
                                  PalOtaProgressFn progress_cb, void *progress_user,
                                  char *out_msg, size_t msg_cap) {
    uint8_t pubkey[32];
    if (!get_baked_pubkey(pubkey, out_msg, msg_cap)) {
        return PAL_OTA_RES_ERROR;
    }

    char manifest_url[256] = { 0 };
    char repo[128]         = { 0 };
    char cur_ver[32]       = { 0 };
    read_game_ota_file(game_dir,
                       manifest_url, sizeof(manifest_url),
                       repo, sizeof(repo),
                       cur_ver, sizeof(cur_ver));

    /* Default repo fallback for built-in known game_ids if ota.json doesn't exist yet */
    if (manifest_url[0] == '\0' && repo[0] == '\0') {
        if (strcmp(game_id, "spyro") == 0) {
            snprintf(repo, sizeof(repo), "CheeserLPC/Spyro-PSX2CTR-N3DS");
        } else if (strcmp(game_id, "crash") == 0) {
            snprintf(repo, sizeof(repo), "CheeserLPC/Crash-PSX2CTR-N3DS");
        }
    }

    char effective_url[300];
    if (manifest_url[0] != '\0') {
        snprintf(effective_url, sizeof(effective_url), "%s", manifest_url);
    } else if (repo[0] != '\0') {
        snprintf(effective_url, sizeof(effective_url),
                 "https://github.com/%s/releases/latest/download/manifest.json", repo);
    } else {
        snprintf(out_msg, msg_cap, "No repo configured: add sdmc:/psx2ctr/%s/ota.json", game_dir);
        return PAL_OTA_RES_ERROR;
    }

    uint8_t *json = NULL;
    size_t json_len = 0;
    uint8_t sig[64];
    bool cancelled = false;
    int rc = fetch_manifest_and_sig(effective_url,
                                    &json, &json_len, sig,
                                    progress_cb, progress_user,
                                    &cancelled, out_msg, msg_cap);
    if (cancelled) return PAL_OTA_RES_CANCELLED;
    if (rc != 0) return PAL_OTA_RES_ERROR;

    if (progress_cb) progress_cb("Verifying Ed25519...", 0, 0, progress_user);

    PalOtaHooksManifest m;
    int vrc = pal_ota_verify_and_parse_hooks(json, json_len, sig, pubkey,
                                             game_id, PS1_ABI_MAJOR,
                                             PAL_RUNNER_VERSION, cur_ver,
                                             &m, out_msg, msg_cap);
    free(json);

    if (vrc == PAL_OTA_OK_UP_TO_DATE) {
        snprintf(out_msg, msg_cap, "%s hooks up to date (v%s)", game_id, cur_ver);
        return PAL_OTA_RES_UP_TO_DATE;
    }
    if (vrc != PAL_OTA_OK_UPDATE_AVAILABLE) {
        return PAL_OTA_RES_ERROR;
    }

    const char *tmp_path = OTA_TMP_DIR "/hooks.p2c.tmp";
    rc = ota_http_download_verified(&m.hooks_p2c, tmp_path, progress_cb, progress_user,
                                    &cancelled, out_msg, msg_cap);
    if (cancelled) return PAL_OTA_RES_CANCELLED;
    if (rc != 0) return PAL_OTA_RES_ERROR;

    if (progress_cb) progress_cb("Installing hooks.p2c...", 0, 0, progress_user);

    char dst_path[256];
    snprintf(dst_path, sizeof(dst_path), "sdmc:/psx2ctr/%s/hooks.p2c", game_dir);
    if (!atomic_replace_with_backup(tmp_path, dst_path, out_msg, msg_cap)) {
        unlink(tmp_path);
        return PAL_OTA_RES_ERROR;
    }

    /* Record installed_version in ota.json while preserving manifest_url / repo */
    write_game_ota_file(game_dir, manifest_url, repo, m.version);
    snprintf(out_msg, msg_cap, "Updated %s hooks to v%s!", game_id, m.version);
    return PAL_OTA_RES_UPDATED_HOOKS;
}

#endif /* PS1_SPLIT_RUNNER */
