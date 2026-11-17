/* noise.c */
#include "noise.h"
#include "crypto.h"
#include "b64.h"
#include "monocypher.h"
#include "cJSON.h"

const u8 SENTINEL_PSK[32] = {
  0x1b,0x5e,0x24,0xdb,0xc1,0xae,0xd9,0x5f,0xc2,0xa5,0xa3,0x38,0xa9,0x0c,0x05,0xdf,
  0x44,0xbd,0x10,0xf5,0xec,0x1f,0x4c,0xd6,0x6c,0xbf,0x86,0x27,0x27,0x67,0xb9,0xd3
}; /* SHA256("sendspin-sentinel-psk-v1") - verified against spec + Android app */

static const char PROTO[] = "Noise_KKpsk2_25519_ChaChaPoly_SHA256"; /* 36 bytes > 32 */

typedef struct { u8 h[32], ck[32], k[32]; u64 n; int has_key; } sym_t;

static void mix_hash(sym_t *s, const u8 *d, size_t n) {
  SHA256_CTX c; sha256_init(&c);
  sha256_update(&c, s->h, 32); sha256_update(&c, d, n); sha256_final(&c, s->h);
}
static void mix_key(sym_t *s, const u8 *ikm, size_t n) {
  u8 out[2][32]; hkdf(s->ck, ikm, n, out, 2);
  memcpy(s->ck, out[0], 32); memcpy(s->k, out[1], 32); s->n = 0; s->has_key = 1;
}
static void mix_key_and_hash(sym_t *s, const u8 *ikm, size_t n) {
  u8 out[3][32]; hkdf(s->ck, ikm, n, out, 3);
  memcpy(s->ck, out[0], 32); mix_hash(s, out[1], 32);
  memcpy(s->k, out[2], 32); s->n = 0; s->has_key = 1;
}
static int dh(const u8 priv[32], const u8 pub[32], u8 shared[32]) {
  crypto_x25519(shared, priv, pub);
  u8 nz = 0; for (int i = 0; i < 32; i++) nz |= shared[i];
  return nz ? 0 : -1;   /* reject all-zero shared secret, like the Java code */
}
/* encrypt/decrypt with AD = current hash, then mixHash(ciphertext) */
static int enc_hash(sym_t *s, const u8 *pt, size_t n, u8 *ct, size_t *ctlen) {
  if (!s->has_key) { memcpy(ct, pt, n); *ctlen = n; }
  else *ctlen = aead_seal(s->k, s->n, s->h, 32, pt, n, ct);
  s->n++; mix_hash(s, ct, *ctlen); return 0;
}
static int dec_hash(sym_t *s, const u8 *ct, size_t n, u8 *pt, int *ptlen) {
  if (!s->has_key) { memcpy(pt, ct, n); *ptlen = (int)n; }
  else { *ptlen = aead_open(s->k, s->n, s->h, 32, ct, n, pt); if (*ptlen < 0) return -1; }
  s->n++; mix_hash(s, ct, n); return 0;
}

static void psk_id(const u8 psk[32], char out[44]) {
  SHA256_CTX c; u8 h[32];
  sha256_init(&c);
  sha256_update(&c, (const u8*)"sendspin-psk-id-v1", 18);
  sha256_update(&c, psk, 32);
  sha256_final(&c, h);
  b64url_encode(h, 32, out);
}

int noise_responder(const u8 client_priv[32], const u8 server_pub[32],
                    const u8 *prologue, size_t prologue_len, const char *msg1_b64,
                    const noise_psk *cands, int ncands, int allow_fallback,
                    char *msg2_b64, size_t cap, noise_session *out) {
  sym_t s; memset(&s, 0, sizeof s);
  SHA256_CTX c; sha256_init(&c);
  sha256_update(&c, (const u8*)PROTO, sizeof PROTO - 1); sha256_final(&c, s.h);
  memcpy(s.ck, s.h, 32);
  mix_hash(&s, prologue, prologue_len);

  u8 client_pub[32]; crypto_x25519_public_key(client_pub, client_priv);
  mix_hash(&s, server_pub, 32);       /* KK pre-message: initiator (server) static */
  mix_hash(&s, client_pub, 32);       /* then responder (client) static */

  static u8 frame[2048]; size_t flen;
  if (b64url_decode(msg1_b64, frame, sizeof frame, &flen) < 0 || flen < 48) return -1;
  const u8 *re = frame;
  u8 shared[32], payload[1024]; int plen;

  /* -> e, es, ss */
  mix_hash(&s, re, 32);
  mix_key(&s, re, 32);
  if (dh(client_priv, re, shared) < 0) return -1;         mix_key(&s, shared, 32);
  if (dh(client_priv, server_pub, shared) < 0) return -1; mix_key(&s, shared, 32);
  if (dec_hash(&s, frame + 32, flen - 32, payload, &plen) < 0) return -1;
  payload[plen] = 0;

  cJSON *j = cJSON_Parse((char*)payload);
  if (!j) return -1;
  const cJSON *jid = cJSON_GetObjectItem(j, "psk_id");
  const cJSON *jcat = cJSON_GetObjectItem(j, "psk_category");
  if (!cJSON_IsString(jid) || !cJSON_IsString(jcat)) { cJSON_Delete(j); return -1; }
  const char *cat = jcat->valuestring;
  if (strcmp(cat,"lt") && strcmp(cat,"pr") && strcmp(cat,"sn")) { cJSON_Delete(j); return -1; }

  /* select PSK by category + psk_id */
  const noise_psk *sel = NULL;
  char id[44], sid[44];
  b64url_encode(server_pub, 32, sid);
  for (int i = 0; i < ncands; i++) {
    if (strcmp(cands[i].category, cat)) continue;
    psk_id(cands[i].psk, id);
    if (!strcmp(id, jid->valuestring)) { sel = &cands[i]; break; }
  }
  cJSON_Delete(j);
  const u8 *psk = sel ? sel->psk : SENTINEL_PSK;
  int mismatch = sel == NULL;
  if (mismatch && !allow_fallback) return -1;             /* spec: no fallback on re-handshake */
  if (sel && !strcmp(sel->category, "lt") && strcmp(sel->server_id, sid)) return -1;

  /* <- e, ee, se, psk2 */
  u8 e_priv[32], e_pub[32];
  rand_bytes(e_priv, 32); crypto_x25519_public_key(e_pub, e_priv);
  mix_hash(&s, e_pub, 32);
  mix_key(&s, e_pub, 32);
  if (dh(e_priv, re, shared) < 0) return -1;         mix_key(&s, shared, 32);
  if (dh(e_priv, server_pub, shared) < 0) return -1; mix_key(&s, shared, 32);
  mix_key_and_hash(&s, psk, 32);

  u8 resp[64 + 18]; size_t rlen;
  memcpy(resp, e_pub, 32);
  enc_hash(&s, (const u8*)"{}", 2, resp + 32, &rlen);
  if ((rlen + 32) * 8 / 6 + 2 > cap) return -1;
  b64url_encode(resp, 32 + rlen, msg2_b64);

  u8 keys[2][32]; hkdf(s.ck, (const u8*)"", 0, keys, 2);
  memcpy(out->recv.key, keys[0], 32); out->recv.n = 0;
  memcpy(out->send.key, keys[1], 32); out->send.n = 0;
  memcpy(out->h, s.h, 32);
  memcpy(out->category, mismatch ? "sn" : sel->category, 3);
  out->mismatch = mismatch;
  return 0;
}

/* transport: plaintext = [type byte][payload], AD empty */
size_t noise_seal(noise_cipher *c, u8 type, const u8 *payload, size_t len, u8 *out) {
  static u8 pt[65535];                 /* net thread only */
  pt[0] = type; memcpy(pt + 1, payload, len);
  size_t n = aead_seal(c->key, c->n, NULL, 0, pt, len + 1, out);
  c->n++;
  return n;
}
int noise_open(noise_cipher *c, const u8 *in, size_t inlen, u8 *out, u8 *type) {
  static u8 pt[65535];                 /* net thread only */
  if (inlen > 65535 || inlen < 17) return -1;
  int n = aead_open(c->key, c->n, NULL, 0, in, inlen, pt);
  if (n < 1) return -1;
  c->n++;
  *type = pt[0];
  memcpy(out, pt + 1, n - 1);
  return n - 1;
}