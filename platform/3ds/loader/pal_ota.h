#ifndef PAL_OTA_H
#define PAL_OTA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PAL_RUNNER_VERSION
#define PAL_RUNNER_VERSION "0.1.1-beta"
#endif

#ifndef PAL_OTA_RUNNER_MANIFEST_URL
#define PAL_OTA_RUNNER_MANIFEST_URL \
    "https://github.com/CheeserLPC/PSX2CTR/releases/latest/download/manifest.json"
#endif

/* Runner CIA Title ID matching platform/3ds/runner.rsf (UniqueId: 0x0F2C1) */
#define PAL_RUNNER_TITLE_ID 0x0004000000F2C100ULL

/* Result codes for OTA update operations */
typedef enum {
    PAL_OTA_RES_UPDATED_HOOKS   = 0,  /* hooks.p2c replaced atomically */
    PAL_OTA_RES_UPDATED_3DSX    = 1,  /* .3dsx replaced atomically; user should relaunch */
    PAL_OTA_RES_UPDATED_CIA     = 2,  /* .cia installed via am:net; ready to APT jump */
    PAL_OTA_RES_UP_TO_DATE      = 3,  /* Already at latest version */
    PAL_OTA_RES_CANCELLED       = 4,  /* Cancelled by user */
    PAL_OTA_RES_ERROR           = -1, /* Error (see out_msg) */
} PalOtaResult;

/* Progress callback: return false to cancel the transfer. */
typedef bool (*PalOtaProgressFn)(const char *stage, uint32_t done, uint32_t total, void *user);

/*
 * Initialize 3DS networking (acInit + 128KB aligned socInit + curl_global_init).
 * Call ONLY while checking/downloading updates; always pair with pal_ota_session_end()
 * before booting any game so zero FCRAM is wasted during gameplay.
 */
bool pal_ota_session_begin(char *err, size_t err_cap);
void pal_ota_session_end(void);

/* Returns the compile-time Runner version string (e.g. "1.0.0"). */
const char *pal_ota_get_runner_version(void);

/* Read installed hooks version & optional repo from sdmc:/psx2ctr/<dir>/ota.json. */
void pal_ota_read_game_meta(const char *game_dir,
                            char *out_ver, size_t ver_cap,
                            char *out_repo, size_t repo_cap);

/*
 * Check and install a Runner update (from PAL_OTA_RUNNER_MANIFEST_URL).
 * - If envIsHomebrew(): downloads runner_3dsx, verifies SHA-256, atomically replaces argv0.
 * - If !envIsHomebrew(): downloads runner_cia, verifies SHA-256, installs via am:net.
 */
PalOtaResult pal_ota_update_runner(const char *argv0,
                                   PalOtaProgressFn progress_cb, void *progress_user,
                                   char *out_msg, size_t msg_cap);

/*
 * Check and install a hooks.p2c update for the specified game.
 * Reads manifest_url or repo from sdmc:/psx2ctr/<game_dir>/ota.json
 * (falling back to CheeserLPC/Spyro-PSX2CTR for game_id "spyro").
 */
PalOtaResult pal_ota_update_hooks(const char *game_id, const char *game_dir,
                                  PalOtaProgressFn progress_cb, void *progress_user,
                                  char *out_msg, size_t msg_cap);

/* Relaunch the installed Runner CIA via APT_DoApplicationJump. */
bool pal_ota_relaunch_self_cia(char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif /* PAL_OTA_H */
