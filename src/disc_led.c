#include "disc_led.h"
#include "log.h"

#ifdef ENABLE_WIILIGHT
#include <wiilight.h>
#endif

#define BEAT_DECAY_US 200000      /* beat fade-out */
#define TEST_DECAY_US 1000000     /* self-test: 1 s */
#define LEVEL_STEPS   16          /* quantise so IOS sees ~8 calls per beat */
#define PEAK_NORMAL   170
#define PEAK_DOWNBEAT 255

static int started;               /* WIILIGHT_Init() called - NEVER twice */
static int enabled;
static int testing;
static s64 pulse_us = -1;
static s64 decay_us = BEAT_DECAY_US;
static int peak;
static int last_sent = -1;

int disc_led_available(void) {
#ifdef ENABLE_WIILIGHT
  return 1;
#else
  return 0;
#endif
}

#ifdef ENABLE_WIILIGHT
/* SetLevel returns int, GetLevel reads back. Log both during a self-test so a
   dark LED can be diagnosed without guessing. */
static void apply_level(int level, int verbose) {
  int rc = WIILIGHT_SetLevel(level);
  if (level > 0) WIILIGHT_TurnOn();
  else WIILIGHT_TurnOff();
  if (verbose)
    log_printf("disc led: SetLevel(%d) -> %d, GetLevel() = %d",
               level, rc, WIILIGHT_GetLevel());
}
#endif

/* Idempotent. libwiilight spawns an LWP thread that cannot be stopped, so
   Init must happen at most once per process. */
void disc_led_init(void) {
#ifdef ENABLE_WIILIGHT
  if (started) return;
  WIILIGHT_Init();
  started = 1;
  last_sent = -1;
  apply_level(0, 1);
  log_printf("disc led: libwiilight initialised (worker thread started)");
#else
  log_printf("disc led: NOT BUILT IN - commit vendor/wiilight/{wiilight.h,libwiilight.a}");
#endif
}

void disc_led_shutdown(void) {
#ifdef ENABLE_WIILIGHT
  if (started) apply_level(0, 0);
#endif
  enabled = 0;
  testing = 0;
  pulse_us = -1;
  last_sent = -1;
  /* 'started' stays set: the library thread is still alive and must not be
     re-initialised. */
}

void disc_led_set_enabled(int on) {
  enabled = on ? 1 : 0;
  if (!enabled && !testing) {
    pulse_us = -1;
#ifdef ENABLE_WIILIGHT
    if (started) { apply_level(0, 0); last_sent = 0; }
#endif
  }
  log_printf("disc led: beat pulsing %s", enabled ? "enabled" : "disabled");
}

int disc_led_enabled(void) { return enabled; }

void disc_led_beat(int downbeat) {
  if (!started || !enabled || testing) return;
  pulse_us = now_us();
  decay_us = BEAT_DECAY_US;
  peak = downbeat ? PEAK_DOWNBEAT : PEAK_NORMAL;
}

void disc_led_test(void) {
  if (!started) {
    log_printf("disc led test: unavailable (hold B + tap 2 to enable first)");
    return;
  }
  testing = 1;
  pulse_us = now_us();
  decay_us = TEST_DECAY_US;
  peak = 255;
  last_sent = -1;
  log_printf("disc led test: 1 s full-brightness pulse");
}

void disc_led_tick(void) {
#ifdef ENABLE_WIILIGHT
  if (!started) return;
  if (!enabled && !testing) return;

  int level = 0, ended = 0;
  if (pulse_us >= 0) {
    s64 age = now_us() - pulse_us;
    if (age < 0) age = 0;
    if (age >= decay_us) {
      pulse_us = -1;
      ended = testing;
      testing = 0;
    } else {
      s64 l = (s64)peak * (decay_us - age) / decay_us;
      level = (int)((l * LEVEL_STEPS / 255) * 255 / LEVEL_STEPS);
      if (level < 0) level = 0;
      if (level > 255) level = 255;
    }
  }

  if (level == last_sent) return;   /* only talk to IOS when the step changes */
  int verbose = testing || ended;
  last_sent = level;
  apply_level(level, verbose);
#endif
}