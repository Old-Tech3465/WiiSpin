#include "disc_led.h"
#include "log.h"

#ifdef ENABLE_WIILIGHT
#include <wiilight.h>
#endif

/* Timing chosen to be gentle on the library's PWM thread.
   At 120 BPM (500 ms/beat) this gives a clear 120 ms flash per beat. */
#define BEAT_ON_US    120000     /* hold on this long per beat */
#define DOWN_ON_US    200000     /* downbeats get a longer flash */
#define MIN_GAP_US     80000     /* minimum off time before the next on */
#define IDLE_OFF_US   700000     /* no beat for this long -> force off */
#define TEST_ON_US   1000000     /* slow probe: 1 s on */
#define TEST_OFF_US  1000000     /* 1 s off */
#define TEST_CYCLES        4

#define LEVEL_NORMAL     200
#define LEVEL_DOWNBEAT   255

static int started;              /* WIILIGHT_Init() called - NEVER twice */
static int enabled;
static int hw_on;                /* last state we told the hardware */
static s64 switch_us;            /* when we last changed it */
static s64 last_beat_us = -1;
static s64 hold_us = BEAT_ON_US;
static int test_left;            /* remaining test cycles, 0 = not testing */

int disc_led_available(void) {
#ifdef ENABLE_WIILIGHT
  return 1;
#else
  return 0;
#endif
}

int disc_led_ready(void) { return started; }
int disc_led_enabled(void) { return enabled; }
int disc_led_hw_on(void) { return hw_on; }

#ifdef ENABLE_WIILIGHT
static void hw_set(int on, int level, int verbose) {
  if (on) {
    int rc = WIILIGHT_SetLevel(level);
    WIILIGHT_TurnOn();
    if (verbose)
      log_printf("led ON  SetLevel(%d)->%d GetLevel=%d IsOn=%d",
                 level, rc, WIILIGHT_GetLevel(), WIILIGHT_IsOn());
  } else {
    WIILIGHT_SetLevel(0);
    WIILIGHT_TurnOff();
    /* the 2007 thread can leave the pin latched; IsOn/Toggle as a belt */
    int still = WIILIGHT_IsOn();
    if (still) WIILIGHT_Toggle();
    if (verbose)
      log_printf("led OFF GetLevel=%d IsOn=%d->%d",
                 WIILIGHT_GetLevel(), still, WIILIGHT_IsOn());
  }
  hw_on = on;
  switch_us = now_us();
}
#else
static void hw_set(int on, int level, int verbose) {
  (void)level; (void)verbose;
  hw_on = on;
  switch_us = now_us();
}
#endif

void disc_led_init(void) {
#ifdef ENABLE_WIILIGHT
  if (started) return;
  WIILIGHT_Init();
  started = 1;
  hw_set(0, 0, 1);
  log_printf("disc led: libwiilight initialised (worker thread started)");
#else
  log_printf("disc led: NOT BUILT IN - check vendor/wiilight and that the "
             "build/ pass reports ENABLE_WIILIGHT=1");
#endif
}

void disc_led_off(void) {
  test_left = 0;
  last_beat_us = -1;
  if (hw_on) hw_set(0, 0, 0);
}

void disc_led_shutdown(void) {
  disc_led_off();
  enabled = 0;
  /* 'started' stays set: the library thread is alive and must not be re-inited */
}

void disc_led_set_enabled(int on) {
  enabled = on ? 1 : 0;
  if (!enabled) disc_led_off();
  log_printf("disc led: beat pulsing %s", enabled ? "enabled" : "disabled");
}

void disc_led_test(void) {
  if (!started) {
    log_printf("disc led test: unavailable (hold B + tap 2 to enable first)");
    return;
  }
  test_left = TEST_CYCLES;
  log_printf("disc led test: %d cycles of 1 s on / 1 s off", TEST_CYCLES);
  hw_set(1, 255, 1);
}

void disc_led_beat(int downbeat) {
  if (!started || !enabled || test_left) return;
  s64 now = now_us();
  last_beat_us = now;
  if (hw_on) {
    /* already lit: extend a downbeat, otherwise let the tick end the flash */
    if (downbeat) hold_us = DOWN_ON_US;
    return;
  }
  if (now - switch_us < MIN_GAP_US) return;   /* respect the off gap */
  hold_us = downbeat ? DOWN_ON_US : BEAT_ON_US;
  hw_set(1, downbeat ? LEVEL_DOWNBEAT : LEVEL_NORMAL, 0);
}

void disc_led_tick(void) {
  if (!started) return;
  s64 now = now_us();

  if (test_left) {
    if (hw_on && now - switch_us >= TEST_ON_US) {
      hw_set(0, 0, 1);
    } else if (!hw_on && now - switch_us >= TEST_OFF_US) {
      if (--test_left > 0) hw_set(1, 255, 1);
      else log_printf("disc led test: done");
    }
    return;
  }

  if (!enabled) { if (hw_on) hw_set(0, 0, 0); return; }

  if (hw_on) {
    /* end the flash, or force off if beats have stopped arriving */
    if (now - switch_us >= hold_us ||
        (last_beat_us >= 0 && now - last_beat_us > IDLE_OFF_US)) {
      hw_set(0, 0, 0);
    }
  }
}