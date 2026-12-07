#ifndef PAL_ED25519_H
#define PAL_ED25519_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Verify a 64-byte RFC 8032 Ed25519 signature over msg[0..msg_len) using
 * 32-byte public key pubkey[0..32).
 *
 * Returns true if and only if the signature is valid (strict S < L check).
 */
bool pal_ed25519_verify(const uint8_t sig[64],
                        const uint8_t *msg, size_t msg_len,
                        const uint8_t pubkey[32]);

#ifdef __cplusplus
}
#endif

#endif /* PAL_ED25519_H */
