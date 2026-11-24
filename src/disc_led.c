#include "disc_led.h"
#include "log.h"

/* ---------------------------------------------------------------------------
   KILL SWITCH - do not set to 1 with the prebuilt archive.

   vendor/wiilight/libwiilight.a was compiled in 2007 (devkitPPC r15,
   GCC 4.2.3). It links against the 2026 toolchain, but WIILIGHT_Init()
   spawns an LWP worker thread that immediately dies with a Program
   exception: PC 0x8009A004, CTR = 0, GPR00 = 0, Thrd != main - an indirect
   call through a null pointer inside the new thread. The library exports
   no stop/join, so once Init runs the crash is unavoidable.

   Only flip this to 1 after rebuilding libwiilight FROM SOURCE with the
   current devkitPPC. The wrapper logic below is correct and ready for that.
   --------------------------------------------------------------------------- */
#define DISC_LED_USE_LIBWIILIGHT 0

#if defined(ENABLE_WIILIGHT) && DISC_LED_USE_LIBWIILIGHT
#define WIILIGHT_ACTIVE 1
#include <wiilight.h>
#else
#define WIILIGHT_ACTIVE 0
#endif

#define BEAT_ON_US    120000
#define DOWN_ON_US    200000
#define MIN_GAP_US     80000
#define IDLE_OFF_US   700000
#define TEST_ON_US   1000000
#define TEST_OFF_US  1000000
#define TEST_CYCLES        4
#define LEVEL_NORMAL     200
#define LEVEL_DOWNBEAT   255

static int started;
static int enabled;
static int hw_on;
static s64 switch_us;
static s64 last_beat_us = -1;
static s64 hold_us = BEAT_ON_US;
static int test_left;
static int warned;

int disc_led_available(void) { return WIILIGHT_ACTIVE; }
int disc_led_ready(void)     { return started; }
int disc_led_enabled(void)   { return enabled; }
int disc_led_hw_on(void)     { return hw_on; }

#if WIILIGHT_ACTIVE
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
#if WIILIGHT_ACTIVE
  if (started) return;
  WIILIGHT_Init();
  started = 1;
  hw_set(0, 0, 1);
  log_printf("disc led: libwiilight initialised (worker thread started)");
#else
  if (!warned) {
    warned = 1;
    log_printf("disc led: DISABLED - the 2007 libwiilight binary crashes in its "
               "worker thread on this toolchain. Rebuild it from source to enable.");
  }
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
}

void disc_led_set_enabled(int on) {
  enabled = on ? 1 : 0;
  if (!enabled) disc_led_off();
}

void disc_led_test(void) {
#if WIILIGHT_ACTIVE
  if (!started) {
    log_printf("disc led test: not initialised");
    return;
  }
  test_left = TEST_CYCLES;
  log_printf("disc led test: %d cycles of 1 s on / 1 s off", TEST_CYCLES);
  hw_set(1, 255, 1);
#else
  log_printf("disc led test: unavailable (libwiilight disabled, see disc_led.c)");
#endif
}

void disc_led_beat(int downbeat) {
  if (!started || !enabled || test_left) return;
  s64 now = now_us();
  last_beat_us = now;
  if (hw_on) {
    if (downbeat) hold_us = DOWN_ON_US;
    return;
  }
  if (now - switch_us < MIN_GAP_US) return;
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

  if (hw_on &&
      (now - switch_us >= hold_us ||
       (last_beat_us >= 0 && now - last_beat_us > IDLE_OFF_US))) {
    hw_set(0, 0, 0);
  }
}