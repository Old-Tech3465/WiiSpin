#ifndef HOST_GCCORE_SHIM_H
#define HOST_GCCORE_SHIM_H

/* Minimal stand-in for libogc so the pure-logic sources compile on the host.
 * Only what common.h and crypto.c actually reference is provided. */

#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;

#define ATTRIBUTE_ALIGN(x) __attribute__((aligned(x)))

static inline void VIDEO_WaitVSync(void) {}

#endif