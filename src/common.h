#ifndef COMMON_H
#define COMMON_H
#include <gccore.h>
#include <lwp_watchdog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Monotonic microseconds since boot (Java: nowMicros()). */
static inline s64 now_us(void) { return (s64)ticks_to_microsecs(gettime()); }
static inline s64 now_ns(void) { return (s64)ticks_to_nanosecs(gettime()); }
static inline s64 ticks_to_ns(s64 t) { return (s64)ticks_to_nanosecs((u64)t); }

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif