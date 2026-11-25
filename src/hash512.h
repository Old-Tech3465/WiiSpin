#ifndef HASH512_H
#define HASH512_H

#include <stddef.h>

/* SHA-512 and HMAC-SHA-512, isolated in their own translation unit so the
 * Brad Conte sha512.h typedefs never collide with sha256.h / sha1.h. */
void hash512(const unsigned char *data, size_t len, unsigned char out[64]);
void hmac_sha512(const unsigned char *key, size_t klen,
                 const unsigned char *data, size_t dlen,
                 unsigned char out[64]);

#endif