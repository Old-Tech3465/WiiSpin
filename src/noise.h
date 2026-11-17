/* noise.h */
#ifndef NOISE_H
#define NOISE_H
#include "common.h"

extern const u8 SENTINEL_PSK[32];

typedef struct { u8 key[32]; u64 n; } noise_cipher;

typedef struct {
  noise_cipher recv, send;   /* split(): c1 = server->client, c2 = client->server */
  u8 h[32];                  /* handshake hash (prologue for re-handshake) */
  char category[3];          /* matched "lt"/"pr", or "sn" on fallback */
  int mismatch;              /* sentinel fallback used */
} noise_session;

typedef struct {
  char category[3];
  u8 psk[32];
  char server_id[44];        /* lt records only, else "" */
} noise_psk;

/* Runs the full responder side. msg2_b64 cap >= 160. 0 on success. */
int noise_responder(const u8 client_priv[32], const u8 server_pub[32],
                    const u8 *prologue, size_t prologue_len, const char *msg1_b64,
                    const noise_psk *cands, int ncands, int allow_fallback,
                    char *msg2_b64, size_t cap, noise_session *out);

/* Single-thread (net thread) use only. */
size_t noise_seal(noise_cipher *c, u8 type, const u8 *payload, size_t len, u8 *out);
int    noise_open(noise_cipher *c, const u8 *in, size_t inlen, u8 *out, u8 *type);
#endif