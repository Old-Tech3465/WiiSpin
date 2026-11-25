#ifndef HOST_LWP_WATCHDOG_SHIM_H
#define HOST_LWP_WATCHDOG_SHIM_H

/* Host stand-in: the tests never call the clock helpers, they only need to
 * compile. The Wii build uses the real libogc header. */

static inline unsigned long long gettime(void) { return 0; }
static inline unsigned int gettick(void) { return 0; }
#define ticks_to_microsecs(t) ((unsigned long long)(t) / 40ULL)

#endif