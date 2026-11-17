#ifndef COMMON_H
#define COMMON_H
#include <gccore.h>
#include <lwp_watchdog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Monotonic microseconds since the Wii epoch (2000-01-01). Integer math only,
   safe in IRQ context. ticks_to_nanosecs() OVERFLOWS on this epoch - do not use. */
static inline s64 now_us(void) { return (s64)ticks_to_microsecs(gettime()); }
static inline s64 now_ns(void) { return now_us() * 1000; }

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif