/* b64.h */
#ifndef B64_H
#define B64_H
#include "common.h"
void b64url_encode(const u8 *in, size_t n, char *out);           /* out: (n*8+5)/6 + 1 */
int  b64url_decode(const char *in, u8 *out, size_t cap, size_t *outlen);
void b64std_encode(const u8 *in, size_t n, char *out);           /* with '=' padding */
#endif