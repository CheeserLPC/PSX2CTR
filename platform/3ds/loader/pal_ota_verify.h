#ifndef PAL_OTA_VERIFY_H
#define PAL_OTA_VERIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char     url[256];
    char     sha256_hex[65];
    uint8_t  sha256[32];
    uint32_t size;
    bool     present;
} PalOtaArtifact;

typedef struct {
    char           version[32];
    uint16_t       abi_major;
    uint16_t       abi_minor;
    PalOtaArtifact runner_3dsx;
    PalOtaArtifact runner_cia;
    char           notes[160];
} PalOtaRunnerManifest;

typedef struct {
    char           game_id[32];
    char           version[32];
    uint16_t       abi_major;
    char           min_runner_version[32];
    PalOtaArtifact hooks_p2c;
    char           notes[160];
} PalOtaHooksManifest;

/* Return values for verify_and_parse_* */
#define PAL_OTA_OK_UPDATE_AVAILABLE  0
#define PAL_OTA_OK_UP_TO_DATE        1
#define PAL_OTA_ERR_BAD_SIG         -1
#define PAL_OTA_ERR_PARSE           -2
#define PAL_OTA_ERR_ABI_MISMATCH    -3
#define PAL_OTA_ERR_RUNNER_TOO_OLD  -4
#define PAL_OTA_ERR_GAME_MISMATCH   -5

/* Decode exactly 2*out_len hex chars into out[0..out_len). */
bool pal_ota_parse_hex(const char *hex, uint8_t *out, size_t out_len);

/* Compare semantic versions "M.m.p" (optional leading 'v'). Returns -1, 0, +1. */
int pal_ota_compare_semver(const char *a, const char *b);

/* Verify Ed25519 signature over manifest JSON, parse, and validate Runner update. */
int pal_ota_verify_and_parse_runner(const uint8_t *json, size_t json_len,
                                    const uint8_t sig[64], const uint8_t pubkey[32],
                                    uint16_t cur_abi_major, const char *cur_version,
                                    PalOtaRunnerManifest *out,
                                    char *err, size_t err_cap);

/* Verify Ed25519 signature over manifest JSON, parse, and validate Hooks update. */
int pal_ota_verify_and_parse_hooks(const uint8_t *json, size_t json_len,
                                   const uint8_t sig[64], const uint8_t pubkey[32],
                                   const char *expected_game_id,
                                   uint16_t cur_abi_major,
                                   const char *cur_runner_version,
                                   const char *cur_hooks_version,
                                   PalOtaHooksManifest *out,
                                   char *err, size_t err_cap);

/* Parse sdmc:/psx2ctr/<game_id>/ota.json (repo, manifest_url, installed_version). */
bool pal_ota_parse_game_ota_config(const char *json, size_t json_len,
                                   char *out_manifest_url, size_t url_cap,
                                   char *out_repo, size_t repo_cap,
                                   char *out_installed_ver, size_t ver_cap);

#ifdef __cplusplus
}
#endif

#endif /* PAL_OTA_VERIFY_H */
