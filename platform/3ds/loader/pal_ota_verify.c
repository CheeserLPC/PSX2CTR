/*
 * Zero-dependency JSON manifest parser, semver comparator, and Ed25519
 * verification pipeline for PSX2CTR OTA updates.
 * Portable C11 (compiles identically on New 3DS and host test suites).
 */

#include "pal_ota_verify.h"
#include "pal_ed25519.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) {
        snprintf(err, cap, "%s", msg ? msg : "unknown error");
    }
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool pal_ota_parse_hex(const char *hex, uint8_t *out, size_t out_len) {
    if (!hex || !out) return false;
    for (size_t i = 0; i < out_len; i++) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return hex[out_len * 2] == '\0';
}

static void parse_semver_parts(const char *s, int *maj, int *min, int *pat) {
    *maj = *min = *pat = 0;
    if (!s) return;
    while (*s == ' ' || *s == '\t' || *s == 'v' || *s == 'V') s++;
    char *end = NULL;
    *maj = (int)strtol(s, &end, 10);
    if (end && *end == '.') {
        s = end + 1;
        *min = (int)strtol(s, &end, 10);
        if (end && *end == '.') {
            s = end + 1;
            *pat = (int)strtol(s, &end, 10);
        }
    }
}

int pal_ota_compare_semver(const char *a, const char *b) {
    int am, an, ap, bm, bn, bp;
    parse_semver_parts(a, &am, &an, &ap);
    parse_semver_parts(b, &bm, &bn, &bp);
    if (am != bm) return (am < bm) ? -1 : 1;
    if (an != bn) return (an < bn) ? -1 : 1;
    if (ap != bp) return (ap < bp) ? -1 : 1;
    return 0;
}

/* ============================================================================
 * Minimal scoped JSON field extractor (flat & 1-level nested objects)
 * ============================================================================ */

static const char *skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

/* Skip any JSON value starting at p, returning pointer just past the value. */
static const char *skip_json_value(const char *p, const char *end) {
    p = skip_ws(p, end);
    if (p >= end) return NULL;
    if (*p == '"') {
        p++;
        while (p < end) {
            if (*p == '\\') {
                p += 2;
                continue;
            }
            if (*p == '"') return p + 1;
            p++;
        }
        return NULL;
    }
    if (*p == '{' || *p == '[') {
        char open = *p, close = (*p == '{') ? '}' : ']';
        int depth = 0;
        bool in_str = false;
        while (p < end) {
            if (in_str) {
                if (*p == '\\') { p += 2; continue; }
                if (*p == '"') in_str = false;
            } else {
                if (*p == '"') in_str = true;
                else if (*p == open) depth++;
                else if (*p == close) {
                    depth--;
                    if (depth == 0) return p + 1;
                }
            }
            p++;
        }
        return NULL;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        p++;
    }
    return p;
}

/* Find a direct child key inside a JSON object spanning [obj, obj_end).
 * Returns pointer to the value start (after ':'), or NULL if not found.
 */
static const char *json_find_key(const char *obj, const char *obj_end, const char *key) {
    const char *p = skip_ws(obj, obj_end);
    if (p >= obj_end || *p != '{') return NULL;
    p++;
    size_t klen = strlen(key);

    while (p < obj_end) {
        p = skip_ws(p, obj_end);
        if (p >= obj_end || *p == '}') return NULL;
        if (*p == ',') { p++; continue; }
        if (*p != '"') return NULL;
        p++;
        const char *kstart = p;
        while (p < obj_end && *p != '"') {
            if (*p == '\\') p++;
            if (p < obj_end) p++;
        }
        if (p >= obj_end) return NULL;
        size_t cur_len = (size_t)(p - kstart);
        p++; /* skip closing '"' */
        p = skip_ws(p, obj_end);
        if (p >= obj_end || *p != ':') return NULL;
        p++;
        p = skip_ws(p, obj_end);
        if (cur_len == klen && memcmp(kstart, key, klen) == 0) {
            return p;
        }
        p = skip_json_value(p, obj_end);
        if (!p) return NULL;
    }
    return NULL;
}

static bool json_read_string(const char *val, const char *end, char *out, size_t cap) {
    if (!val || !out || cap == 0) return false;
    val = skip_ws(val, end);
    if (val >= end || *val != '"') return false;
    val++;
    size_t n = 0;
    while (val < end && *val != '"') {
        char c = *val++;
        if (c == '\\' && val < end) {
            char esc = *val++;
            switch (esc) {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case '"': c = '"';  break;
                case '\\': c = '\\'; break;
                case '/': c = '/';  break;
                default: c = esc;   break;
            }
        }
        if (n + 1 < cap) out[n++] = c;
    }
    if (val >= end || *val != '"') return false;
    out[n] = '\0';
    return true;
}

static bool json_read_u32(const char *val, const char *end, uint32_t *out) {
    if (!val || !out) return false;
    val = skip_ws(val, end);
    if (val >= end || !isdigit((unsigned char)*val)) return false;
    uint32_t v = 0;
    while (val < end && isdigit((unsigned char)*val)) {
        v = v * 10u + (uint32_t)(*val - '0');
        val++;
    }
    *out = v;
    return true;
}

static bool parse_artifact_obj(const char *obj, const char *end, PalOtaArtifact *out) {
    memset(out, 0, sizeof(*out));
    if (!obj) return false;
    const char *obj_end = skip_json_value(obj, end);
    if (!obj_end) return false;

    const char *v_url  = json_find_key(obj, obj_end, "url");
    const char *v_sha  = json_find_key(obj, obj_end, "sha256");
    const char *v_size = json_find_key(obj, obj_end, "size");

    if (!json_read_string(v_url, obj_end, out->url, sizeof(out->url))) return false;
    if (!json_read_string(v_sha, obj_end, out->sha256_hex, sizeof(out->sha256_hex))) return false;
    if (!pal_ota_parse_hex(out->sha256_hex, out->sha256, 32)) return false;
    if (!json_read_u32(v_size, obj_end, &out->size) || out->size == 0) return false;

    out->present = true;
    return true;
}

/* ============================================================================
 * Public Verification & Parsing Entry Points
 * ============================================================================ */

int pal_ota_verify_and_parse_runner(const uint8_t *json, size_t json_len,
                                    const uint8_t sig[64], const uint8_t pubkey[32],
                                    uint16_t cur_abi_major, const char *cur_version,
                                    PalOtaRunnerManifest *out,
                                    char *err, size_t err_cap) {
    if (!json || json_len == 0 || !sig || !pubkey || !out) {
        set_err(err, err_cap, "Invalid OTA verify arguments");
        return PAL_OTA_ERR_PARSE;
    }
    memset(out, 0, sizeof(*out));

    /* 1. Verify Ed25519 signature BEFORE parsing untrusted JSON */
    if (!pal_ed25519_verify(sig, json, json_len, pubkey)) {
        set_err(err, err_cap, "Ed25519 signature verification FAILED");
        return PAL_OTA_ERR_BAD_SIG;
    }

    const char *beg = (const char *)json;
    const char *end = beg + json_len;

    char kind[24] = { 0 };
    if (!json_read_string(json_find_key(beg, end, "kind"), end, kind, sizeof(kind)) ||
        strcmp(kind, "runner") != 0) {
        set_err(err, err_cap, "Manifest kind is not 'runner'");
        return PAL_OTA_ERR_PARSE;
    }

    if (!json_read_string(json_find_key(beg, end, "version"), end, out->version, sizeof(out->version)) ||
        out->version[0] == '\0') {
        set_err(err, err_cap, "Missing 'version' in runner manifest");
        return PAL_OTA_ERR_PARSE;
    }

    uint32_t abi_maj = 0, abi_min = 0;
    if (!json_read_u32(json_find_key(beg, end, "abi_major"), end, &abi_maj) ||
        !json_read_u32(json_find_key(beg, end, "abi_minor"), end, &abi_min)) {
        set_err(err, err_cap, "Missing ABI version in runner manifest");
        return PAL_OTA_ERR_PARSE;
    }
    out->abi_major = (uint16_t)abi_maj;
    out->abi_minor = (uint16_t)abi_min;

    (void)json_read_string(json_find_key(beg, end, "notes"), end, out->notes, sizeof(out->notes));

    const char *v_3dsx = json_find_key(beg, end, "runner_3dsx");
    const char *v_cia  = json_find_key(beg, end, "runner_cia");
    if (v_3dsx && !parse_artifact_obj(v_3dsx, end, &out->runner_3dsx)) {
        set_err(err, err_cap, "Invalid runner_3dsx entry");
        return PAL_OTA_ERR_PARSE;
    }
    if (v_cia && !parse_artifact_obj(v_cia, end, &out->runner_cia)) {
        set_err(err, err_cap, "Invalid runner_cia entry");
        return PAL_OTA_ERR_PARSE;
    }
    if (!out->runner_3dsx.present && !out->runner_cia.present) {
        set_err(err, err_cap, "Manifest has no runner_3dsx or runner_cia");
        return PAL_OTA_ERR_PARSE;
    }

    if (out->abi_major != cur_abi_major) {
        if (err && err_cap > 0) {
            snprintf(err, err_cap, "ABI major mismatch (remote=%u, local=%u)",
                     (unsigned)out->abi_major, (unsigned)cur_abi_major);
        }
        return PAL_OTA_ERR_ABI_MISMATCH;
    }

    if (cur_version && cur_version[0] &&
        pal_ota_compare_semver(out->version, cur_version) <= 0) {
        return PAL_OTA_OK_UP_TO_DATE;
    }
    return PAL_OTA_OK_UPDATE_AVAILABLE;
}

int pal_ota_verify_and_parse_hooks(const uint8_t *json, size_t json_len,
                                   const uint8_t sig[64], const uint8_t pubkey[32],
                                   const char *expected_game_id,
                                   uint16_t cur_abi_major,
                                   const char *cur_runner_version,
                                   const char *cur_hooks_version,
                                   PalOtaHooksManifest *out,
                                   char *err, size_t err_cap) {
    if (!json || json_len == 0 || !sig || !pubkey || !out) {
        set_err(err, err_cap, "Invalid OTA verify arguments");
        return PAL_OTA_ERR_PARSE;
    }
    memset(out, 0, sizeof(*out));

    /* 1. Verify Ed25519 signature BEFORE parsing untrusted JSON */
    if (!pal_ed25519_verify(sig, json, json_len, pubkey)) {
        set_err(err, err_cap, "Ed25519 signature verification FAILED");
        return PAL_OTA_ERR_BAD_SIG;
    }

    const char *beg = (const char *)json;
    const char *end = beg + json_len;

    char kind[24] = { 0 };
    if (!json_read_string(json_find_key(beg, end, "kind"), end, kind, sizeof(kind)) ||
        strcmp(kind, "hooks") != 0) {
        set_err(err, err_cap, "Manifest kind is not 'hooks'");
        return PAL_OTA_ERR_PARSE;
    }

    if (!json_read_string(json_find_key(beg, end, "game_id"), end, out->game_id, sizeof(out->game_id)) ||
        !json_read_string(json_find_key(beg, end, "version"), end, out->version, sizeof(out->version))) {
        set_err(err, err_cap, "Missing game_id or version in hooks manifest");
        return PAL_OTA_ERR_PARSE;
    }

    uint32_t abi_maj = 0;
    if (!json_read_u32(json_find_key(beg, end, "abi_major"), end, &abi_maj)) {
        set_err(err, err_cap, "Missing abi_major in hooks manifest");
        return PAL_OTA_ERR_PARSE;
    }
    out->abi_major = (uint16_t)abi_maj;

    (void)json_read_string(json_find_key(beg, end, "min_runner_version"), end,
                           out->min_runner_version, sizeof(out->min_runner_version));
    (void)json_read_string(json_find_key(beg, end, "notes"), end, out->notes, sizeof(out->notes));

    const char *v_hooks = json_find_key(beg, end, "hooks_p2c");
    if (!v_hooks || !parse_artifact_obj(v_hooks, end, &out->hooks_p2c)) {
        set_err(err, err_cap, "Missing or invalid hooks_p2c entry");
        return PAL_OTA_ERR_PARSE;
    }

    if (expected_game_id && expected_game_id[0] &&
        strcmp(out->game_id, expected_game_id) != 0) {
        if (err && err_cap > 0) {
            snprintf(err, err_cap, "game_id mismatch (remote='%s', expected='%s')",
                     out->game_id, expected_game_id);
        }
        return PAL_OTA_ERR_GAME_MISMATCH;
    }

    if (out->abi_major != cur_abi_major) {
        if (err && err_cap > 0) {
            snprintf(err, err_cap, "Hooks ABI mismatch (remote=%u, runner=%u)",
                     (unsigned)out->abi_major, (unsigned)cur_abi_major);
        }
        return PAL_OTA_ERR_ABI_MISMATCH;
    }

    if (out->min_runner_version[0] && cur_runner_version && cur_runner_version[0] &&
        pal_ota_compare_semver(cur_runner_version, out->min_runner_version) < 0) {
        if (err && err_cap > 0) {
            snprintf(err, err_cap, "Requires Runner >= v%s (have v%s)",
                     out->min_runner_version, cur_runner_version);
        }
        return PAL_OTA_ERR_RUNNER_TOO_OLD;
    }

    if (cur_hooks_version && cur_hooks_version[0] &&
        pal_ota_compare_semver(out->version, cur_hooks_version) <= 0) {
        return PAL_OTA_OK_UP_TO_DATE;
    }
    return PAL_OTA_OK_UPDATE_AVAILABLE;
}

bool pal_ota_parse_game_ota_config(const char *json, size_t json_len,
                                   char *out_manifest_url, size_t url_cap,
                                   char *out_repo, size_t repo_cap,
                                   char *out_installed_ver, size_t ver_cap) {
    if (out_manifest_url && url_cap) out_manifest_url[0] = '\0';
    if (out_repo && repo_cap) out_repo[0] = '\0';
    if (out_installed_ver && ver_cap) out_installed_ver[0] = '\0';
    if (!json || json_len == 0) return false;

    const char *end = json + json_len;
    bool got_any = false;
    if (out_manifest_url && url_cap) {
        if (json_read_string(json_find_key(json, end, "manifest_url"), end, out_manifest_url, url_cap)) {
            got_any = true;
        }
    }
    if (out_repo && repo_cap) {
        if (json_read_string(json_find_key(json, end, "repo"), end, out_repo, repo_cap)) {
            got_any = true;
        }
    }
    if (out_installed_ver && ver_cap) {
        if (json_read_string(json_find_key(json, end, "installed_version"), end, out_installed_ver, ver_cap)) {
            got_any = true;
        }
    }
    return got_any;
}
