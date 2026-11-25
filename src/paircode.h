#ifndef PAIRCODE_H
#define PAIRCODE_H

#include "common.h"

/* Sendspin pairing-code helpers: the nonce commitment, the six-digit code,
 * the CPace session id, and the per-field AEAD wrap keys. */

#define PAIRCODE_NONCE_BYTES 32
#define PAIRCODE_SID_BYTES   61
#define PAIRCODE_ROUND_LIMIT 20

#define PAIRCODE_PSK_WRAP_LABEL   "sendspin-pair-psk-wrap-v1"
#define PAIRCODE_NONCE_WRAP_LABEL "sendspin-pair-nonce-wrap-v1"

/* commit_B = SHA-256("sendspin-pair-commit-v1" || nonce_B) */
void paircode_commit(u8 out[32], const u8 nonce[32]);

/* Six ASCII digits from the handshake hash and both nonces, NUL terminated. */
void paircode_digits(char out[7], const u8 h[32],
                     const u8 nonce_a[32], const u8 nonce_b[32]);

/* sid = "sendspin-pair-pake-v1" || h || BE32(index) || BE32(round) */
void paircode_sid(u8 out[61], const u8 h[32], u32 pairing_index, u32 round);

/* K_wrap = SHA-256(label || sid || ISK) */
void paircode_wrap_key(u8 out[32], const char *label,
                       const u8 *sid, size_t sid_len, const u8 isk[64]);

/* ChaCha20-Poly1305 with a 12-byte zero nonce and empty AD: 32 -> 48 bytes. */
size_t paircode_wrap(const u8 key[32], const u8 value[32], u8 out[48]);
int    paircode_unwrap(const u8 key[32], const u8 in[48], u8 out[32]);

#endif