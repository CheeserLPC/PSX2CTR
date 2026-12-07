/*
 * Standalone C test harness for pal_ed25519.c and pal_ota_verify.c.
 * Compile on host:
 *   cc -O2 -Wall -Wextra -Iplatform/3ds/loader tools/test_ota_c.c \
 *      platform/3ds/loader/pal_ed25519.c platform/3ds/loader/pal_ota_verify.c -o test_ota_c
 * Or called from tools/test_ota.py with paths to signed test manifests.
 */

#include "pal_ed25519.h"
#include "pal_ota_verify.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *read_all(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 0) { fclose(fp); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(fp); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[n] = 0;
    *out_len = n;
    return buf;
}

static int test_rfc8032_vectors(void) {
    /* RFC 8032 Section 7.1 Vector 1 (empty message) */
    uint8_t pk1[32], sig1[64];
    pal_ota_parse_hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pk1, 32);
    pal_ota_parse_hex(
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
        "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", sig1, 64);
    if (!pal_ed25519_verify(sig1, (const uint8_t *)"", 0, pk1)) {
        fprintf(stderr, "FAIL: RFC 8032 Vector 1 failed\n");
        return 1;
    }

    /* RFC 8032 Section 7.1 Vector 2 (1-byte 0x72) */
    uint8_t pk2[32], sig2[64], msg2[1] = { 0x72 };
    pal_ota_parse_hex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", pk2, 32);
    pal_ota_parse_hex(
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
        "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00", sig2, 64);
    if (!pal_ed25519_verify(sig2, msg2, 1, pk2)) {
        fprintf(stderr, "FAIL: RFC 8032 Vector 2 failed\n");
        return 1;
    }

    /* RFC 8032 Section 7.1 Vector 3 (2-byte 0xaf82) */
    uint8_t pk3[32], sig3[64], msg3[2] = { 0xaf, 0x82 };
    pal_ota_parse_hex("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", pk3, 32);
    pal_ota_parse_hex(
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
        "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a", sig3, 64);
    if (!pal_ed25519_verify(sig3, msg3, 2, pk3)) {
        fprintf(stderr, "FAIL: RFC 8032 Vector 3 failed\n");
        return 1;
    }

    /* Tampered signature bit must be rejected */
    sig3[0] ^= 0x01;
    if (pal_ed25519_verify(sig3, msg3, 2, pk3)) {
        fprintf(stderr, "FAIL: Tampered signature was accepted!\n");
        return 1;
    }

    printf("PASS: C Ed25519 RFC 8032 vectors 1..3 + tamper check\n");
    return 0;
}

int main(int argc, char **argv) {
    if (test_rfc8032_vectors() != 0) return 1;

    if (argc < 6) {
        return 0;
    }

    const char *pub_hex     = argv[1];
    const char *runner_json = argv[2];
    const char *runner_sig  = argv[3];
    const char *hooks_json  = argv[4];
    const char *hooks_sig   = argv[5];

    uint8_t pub[32], wrong_pub[32];
    if (!pal_ota_parse_hex(pub_hex, pub, 32)) {
        fprintf(stderr, "FAIL: Invalid pubkey hex\n");
        return 1;
    }
    memcpy(wrong_pub, pub, 32);
    wrong_pub[0] ^= 0xFF;

    size_t rlen = 0, rslen = 0, hlen = 0, hslen = 0;
    uint8_t *rj = read_all(runner_json, &rlen);
    uint8_t *rs = read_all(runner_sig, &rslen);
    uint8_t *hj = read_all(hooks_json, &hlen);
    uint8_t *hs = read_all(hooks_sig, &hslen);
    if (!rj || !rs || rslen != 64 || !hj || !hs || hslen != 64) {
        fprintf(stderr, "FAIL: Could not read test manifests/sigs\n");
        return 1;
    }

    PalOtaRunnerManifest rm;
    PalOtaHooksManifest  hm;
    char err[192] = { 0 };

    /* 1. Valid runner manifest -> update available */
    int rc = pal_ota_verify_and_parse_runner(rj, rlen, rs, pub, 1, "1.0.0", &rm, err, sizeof(err));
    if (rc != PAL_OTA_OK_UPDATE_AVAILABLE || strcmp(rm.version, "1.2.0") != 0 ||
        !rm.runner_3dsx.present || !rm.runner_cia.present) {
        fprintf(stderr, "FAIL: Valid runner manifest rejected (rc=%d, err=%s)\n", rc, err);
        return 1;
    }

    /* 2. Already up-to-date runner */
    rc = pal_ota_verify_and_parse_runner(rj, rlen, rs, pub, 1, "1.2.0", &rm, err, sizeof(err));
    if (rc != PAL_OTA_OK_UP_TO_DATE) {
        fprintf(stderr, "FAIL: Up-to-date runner check failed (rc=%d)\n", rc);
        return 1;
    }

    /* 3. Incompatible ABI major must be rejected */
    rc = pal_ota_verify_and_parse_runner(rj, rlen, rs, pub, 2, "1.0.0", &rm, err, sizeof(err));
    if (rc != PAL_OTA_ERR_ABI_MISMATCH) {
        fprintf(stderr, "FAIL: ABI mismatch not rejected (rc=%d)\n", rc);
        return 1;
    }

    /* 4. Wrong public key must be rejected */
    rc = pal_ota_verify_and_parse_runner(rj, rlen, rs, wrong_pub, 1, "1.0.0", &rm, err, sizeof(err));
    if (rc != PAL_OTA_ERR_BAD_SIG) {
        fprintf(stderr, "FAIL: Wrong public key not rejected (rc=%d)\n", rc);
        return 1;
    }

    /* 5. Tampered manifest JSON byte must be rejected */
    rj[rlen / 2] ^= 0x01;
    rc = pal_ota_verify_and_parse_runner(rj, rlen, rs, pub, 1, "1.0.0", &rm, err, sizeof(err));
    rj[rlen / 2] ^= 0x01;
    if (rc != PAL_OTA_ERR_BAD_SIG) {
        fprintf(stderr, "FAIL: Tampered runner manifest not rejected (rc=%d)\n", rc);
        return 1;
    }

    /* 6. Valid hooks manifest -> update available */
    rc = pal_ota_verify_and_parse_hooks(hj, hlen, hs, pub, "spyro", 1, "1.0.0", "1.0.0", &hm, err, sizeof(err));
    if (rc != PAL_OTA_OK_UPDATE_AVAILABLE || strcmp(hm.game_id, "spyro") != 0 || !hm.hooks_p2c.present) {
        fprintf(stderr, "FAIL: Valid hooks manifest rejected (rc=%d, err=%s)\n", rc, err);
        return 1;
    }

    /* 7. Wrong game_id rejected */
    rc = pal_ota_verify_and_parse_hooks(hj, hlen, hs, pub, "mgs1", 1, "1.0.0", "1.0.0", &hm, err, sizeof(err));
    if (rc != PAL_OTA_ERR_GAME_MISMATCH) {
        fprintf(stderr, "FAIL: game_id mismatch not rejected (rc=%d)\n", rc);
        return 1;
    }

    /* 8. Runner too old for min_runner_version rejected */
    rc = pal_ota_verify_and_parse_hooks(hj, hlen, hs, pub, "spyro", 1, "0.9.0", "", &hm, err, sizeof(err));
    if (rc != PAL_OTA_ERR_RUNNER_TOO_OLD) {
        fprintf(stderr, "FAIL: Runner too old not rejected (rc=%d)\n", rc);
        return 1;
    }

    free(rj); free(rs); free(hj); free(hs);
    printf("PASS: All 8 C OTA manifest + Ed25519 + ABI + tamper checks succeeded!\n");
    return 0;
}
