/* b64.c */
#include "b64.h"

static const char URLA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static const char STDA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void enc(const char *alpha, const u8 *in, size_t n, char *out, int pad) {
  int buf = 0, bits = 0; size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    buf = (buf << 8) | in[i]; bits += 8;
    while (bits >= 6) { out[o++] = alpha[(buf >> (bits - 6)) & 63]; bits -= 6; }
    buf &= bits ? (1 << bits) - 1 : 0;
  }
  if (bits) out[o++] = alpha[(buf << (6 - bits)) & 63];
  if (pad) while (o % 4) out[o++] = '=';
  out[o] = 0;
}

void b64url_encode(const u8 *in, size_t n, char *out) { enc(URLA, in, n, out, 0); }
void b64std_encode(const u8 *in, size_t n, char *out) { enc(STDA, in, n, out, 1); }

int b64url_decode(const char *in, u8 *out, size_t cap, size_t *outlen) {
  size_t len = strlen(in), o = 0;
  if (len % 4 == 1) return -1;
  int buf = 0, bits = 0;
  for (size_t i = 0; i < len; i++) {
    const char *p = strchr(URLA, in[i]);
    if (!p || in[i] == 0) return -1;
    buf = (buf << 6) | (int)(p - URLA); bits += 6;
    if (bits >= 8) {
      if (o >= cap) return -1;
      out[o++] = (u8)((buf >> (bits - 8)) & 255); bits -= 8;
    }
    buf &= bits ? (1 << bits) - 1 : 0;
  }
  if (bits && buf) return -1;   /* non-canonical trailing bits */
  *outlen = o;
  return 0;
}