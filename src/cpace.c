#include "cpace.h"
#include "f25519.h"
#include "hash512.h"
#include "monocypher.h"

#define GEN_BUF 640
#define ISK_BUF 512
#define MAC_BUF 384
#define TAG_BUF  96

static const u8 DSI_GEN[] = "CPace255";       /* 8 bytes */
static const u8 DSI_ISK[] = "CPace255_ISK";   /* 12 bytes */
static const u8 MAC_LABEL[] = "CPaceMac";     /* 8 bytes */

static size_t leb_len(size_t n) {
  size_t k = 0;
  do { k++; n >>= 7; } while (n);
  return k;
}

/* LV framing: LEB128 length, then the bytes. */
static int lv_put(u8 *buf, size_t cap, size_t *off, const u8 *d, size_t n) {
  if (*off + leb_len(n) + n > cap) return -1;
  size_t v = n;
  for (;;) {
    u8 b = (u8)(v & 0x7F);
    v >>= 7;
    if (v == 0) { buf[(*off)++] = b; break; }
    buf[(*off)++] = (u8)(b | 0x80);
  }
  if (n) memcpy(buf + *off, d, n);
  *off += n;
  return 0;
}

static int is_zero(const u8 *p, size_t n) {
  u8 o = 0;
  for (size_t i = 0; i < n; i++) o |= p[i];
  return o == 0;
}

static int generator(u8 out[32], const u8 *prs, size_t prs_len,
                     const u8 *ci, size_t ci_len,
                     const u8 *sid, size_t sid_len) {
  static u8 buf[GEN_BUF];
  static const u8 zeros[128] = {0};

  size_t used = 1 + (leb_len(prs_len) + prs_len) + (leb_len(8) + 8);
  if (used >= 128) return -1;
  size_t zpad = 128 - used;

  size_t off = 0;
  if (lv_put(buf, sizeof buf, &off, DSI_GEN, 8)) return -1;
  if (lv_put(buf, sizeof buf, &off, prs, prs_len)) return -1;
  if (lv_put(buf, sizeof buf, &off, zeros, zpad)) return -1;
  if (lv_put(buf, sizeof buf, &off, ci, ci_len)) return -1;
  if (lv_put(buf, sizeof buf, &off, sid, sid_len)) return -1;

  u8 h[64], field[32];
  hash512(buf, off, h);
  memcpy(field, h, 32);
  field[31] &= 0x7F;              /* RFC 7748: ignore the unused top bit */
  f25519_elligator2(out, field);
  return 0;
}

int cpace_start(cpace_session *s, int initiator,
                const u8 *prs, size_t prs_len,
                const u8 *ci, size_t ci_len,
                const u8 *sid, size_t sid_len,
                const u8 *ad, size_t ad_len,
                const u8 scalar[32]) {
  if (prs_len > CPACE_MAX_PRS || ci_len > CPACE_MAX_CI ||
      sid_len > CPACE_MAX_SID || ad_len > CPACE_MAX_AD) return -1;

  memset(s, 0, sizeof *s);
  s->initiator = initiator ? 1 : 0;
  memcpy(s->sid, sid, sid_len);   s->sid_len = sid_len;
  memcpy(s->ad, ad, ad_len);      s->ad_len = ad_len;
  memcpy(s->scalar, scalar, 32);  s->have_scalar = 1;

  u8 g[32];
  if (generator(g, prs, prs_len, ci, ci_len, sid, sid_len) < 0) return -1;
  crypto_x25519(s->share, scalar, g);
  if (is_zero(s->share, 32)) return -1;   /* low-order generator */
  return 0;
}

int cpace_derive(cpace_session *s, const u8 peer_share[32],
                 const u8 *peer_ad, size_t peer_ad_len) {
  static u8 buf[ISK_BUF];
  static u8 mbuf[MAC_BUF];

  if (!s->have_scalar) return -1;
  if (peer_ad_len > CPACE_MAX_AD) return -1;

  /* Consume the scalar BEFORE anything that can fail: single use. */
  u8 own[32];
  memcpy(own, s->scalar, 32);
  memset(s->scalar, 0, 32);
  s->have_scalar = 0;

  u8 shared[32];
  crypto_x25519(shared, own, peer_share);
  if (is_zero(shared, 32)) return -1;     /* low-order peer share */

  memcpy(s->peer_share, peer_share, 32);
  memcpy(s->peer_ad, peer_ad, peer_ad_len);
  s->peer_ad_len = peer_ad_len;

  const u8 *y1, *a1, *y2, *a2;
  size_t a1len, a2len;
  if (s->initiator) {
    y1 = s->share;      a1 = s->ad;      a1len = s->ad_len;
    y2 = s->peer_share; a2 = s->peer_ad; a2len = s->peer_ad_len;
  } else {
    y1 = s->peer_share; a1 = s->peer_ad; a1len = s->peer_ad_len;
    y2 = s->share;      a2 = s->ad;      a2len = s->ad_len;
  }

  size_t off = 0;
  if (lv_put(buf, sizeof buf, &off, DSI_ISK, 12)) return -1;
  if (lv_put(buf, sizeof buf, &off, s->sid, s->sid_len)) return -1;
  if (lv_put(buf, sizeof buf, &off, shared, 32)) return -1;
  if (lv_put(buf, sizeof buf, &off, y1, 32)) return -1;
  if (lv_put(buf, sizeof buf, &off, a1, a1len)) return -1;
  if (lv_put(buf, sizeof buf, &off, y2, 32)) return -1;
  if (lv_put(buf, sizeof buf, &off, a2, a2len)) return -1;
  hash512(buf, off, s->isk);

  /* mac_key = SHA-512("CPaceMac" || sid || ISK), raw concatenation. */
  size_t m = 0;
  memcpy(mbuf + m, MAC_LABEL, 8);   m += 8;
  memcpy(mbuf + m, s->sid, s->sid_len); m += s->sid_len;
  memcpy(mbuf + m, s->isk, 64);     m += 64;
  hash512(mbuf, m, s->mac_key);

  s->derived = 1;
  return 0;
}

int cpace_isk(const cpace_session *s, u8 out[64]) {
  if (!s->derived) return -1;
  memcpy(out, s->isk, 64);
  return 0;
}

int cpace_tag(const cpace_session *s, u8 out[64]) {
  static u8 buf[TAG_BUF];
  if (!s->derived) return -1;
  size_t off = 0;
  if (lv_put(buf, sizeof buf, &off, s->share, 32)) return -1;
  if (lv_put(buf, sizeof buf, &off, s->ad, s->ad_len)) return -1;
  hmac_sha512(s->mac_key, 64, buf, off, out);
  return 0;
}

int cpace_verify(const cpace_session *s, const u8 peer_tag[64]) {
  static u8 buf[TAG_BUF];
  if (!s->derived) return 0;

  /* Reflection: a peer echoing our own share and AD is not a peer. */
  if (!memcmp(s->share, s->peer_share, 32) &&
      s->ad_len == s->peer_ad_len &&
      !memcmp(s->ad, s->peer_ad, s->ad_len)) return 0;

  size_t off = 0;
  if (lv_put(buf, sizeof buf, &off, s->peer_share, 32)) return 0;
  if (lv_put(buf, sizeof buf, &off, s->peer_ad, s->peer_ad_len)) return 0;

  u8 expect[64];
  hmac_sha512(s->mac_key, 64, buf, off, expect);
  return crypto_verify64(expect, peer_tag) == 0 ? 1 : 0;
}