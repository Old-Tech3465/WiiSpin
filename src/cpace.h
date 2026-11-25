#ifndef CPACE_H
#define CPACE_H

#include "common.h"

/* CPACE-X25519-SHA512, draft-irtf-cfrg-cpace-21, initiator-responder mode
 * with explicit mutual key confirmation. This is the PAKE behind the
 * Sendspin pairing code: both sides prove knowledge of the short code
 * without revealing it and derive a strong shared key (the ISK).
 *
 * Ported from the working SendspinLegacy Android client and checked against
 * the draft's G_25519 known-answer vector plus the Sendspin round vectors.
 *
 * Single-thread use only (net thread): the framing scratch is static. */

#define CPACE_MAX_PRS  64
#define CPACE_MAX_CI   64
#define CPACE_MAX_SID 256
#define CPACE_MAX_AD   32

#define CPACE_SHARE_BYTES 32
#define CPACE_TAG_BYTES   64
#define CPACE_ISK_BYTES   64

typedef struct {
  int initiator, derived, have_scalar;
  u8 scalar[32];
  u8 share[32];
  u8 peer_share[32];
  u8 sid[CPACE_MAX_SID];   size_t sid_len;
  u8 ad[CPACE_MAX_AD];     size_t ad_len;
  u8 peer_ad[CPACE_MAX_AD]; size_t peer_ad_len;
  u8 isk[64];
  u8 mac_key[64];
} cpace_session;

/* Begin a run. The caller supplies the 32-byte scalar (rand_bytes() in the
 * player, a fixed vector in the tests). 0 on success. */
int cpace_start(cpace_session *s, int initiator,
                const u8 *prs, size_t prs_len,
                const u8 *ci, size_t ci_len,
                const u8 *sid, size_t sid_len,
                const u8 *ad, size_t ad_len,
                const u8 scalar[32]);

/* Ingest the peer's share. Consumes the scalar even on failure, so a
 * rejected derive can never be retried with the same scalar. 0 on success. */
int cpace_derive(cpace_session *s, const u8 peer_share[32],
                 const u8 *peer_ad, size_t peer_ad_len);

int cpace_isk(const cpace_session *s, u8 out[64]);
int cpace_tag(const cpace_session *s, u8 out[64]);

/* 1 when the peer's tag proves knowledge of the same code, else 0.
 * Rejects reflection (peer echoing our own share and AD). */
int cpace_verify(const cpace_session *s, const u8 peer_tag[64]);

#endif