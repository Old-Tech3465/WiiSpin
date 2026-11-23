#include "disc_led.h"
#include "log.h"

#ifdef ENABLE_WIILIGHT
#include <wiilight.h>
#endif

#define BEAT_DECAY_US 200000
#define TEST_DECAY_US 1000000
#define LEVEL_STEPS   16
#define PEAK_NORMAL   170
#define PEAK_DOWNBEAT 255

static int inited;
static int enabled = 1;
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

void disc_led_init(void) {
#ifdef ENABLE_WIILIGHT
  WIILIGHT_Init();
  WIILIGHT_SetLevel(0);
  WIILIGHT_TurnOff();
  inited = 1;
  last_sent = -1;
  log_printf("disc led: libwiilight initialised");
#else
  inited = 0;
  log_printf("disc led: NOT BUILT - add third_party/wiilight/{wiilight.h,libwiilight.a}");
#endif
}

void disc_led_shutdown(void) {
#ifdef ENABLE_WIILIGHT
  if (inited) {
    WIILIGHT_SetLevel(0);
    WIILIGHT_TurnOff();
  }
#endif
  inited = 0;
  testing = 0;
  pulse_us = -1;
  last_sent = -1;
}

void disc_led_set_enabled(int on) {
  enabled = on ? 1 : 0;
  if (!enabled && !testing) {
    pulse_us = -1;
#ifdef ENABLE_WIILIGHT
    if (inited) { WIILIGHT_SetLevel(0); WIILIGHT_TurnOff(); }
#endif
    last_sent = -1;
  }
  log_printf("disc led: %s", enabled ? "enabled" : "disabled");
}

int disc_led_enabled(void) { return enabled; }

void disc_led_beat(int downbeat) {
  if (!inited || !enabled || testing) return;
  pulse_us = now_us();
  decay_us = BEAT_DECAY_US;
  peak = downbeat ? PEAK_DOWNBEAT : PEAK_NORMAL;
}

void disc_led_test(void) {
  if (!inited) {
    log_printf("disc led test: unavailable (libwiilight not built in)");
    return;
  }
  testing = 1;
  pulse_us = now_us();
  decay_us = TEST_DECAY_US;
  peak = 255;
  log_printf("disc led test: 1 s full-brightness pulse");
}

void disc_led_tick(void) {
#ifdef ENABLE_WIILIGHT
  if (!inited) return;
  if (!enabled && !testing) return;

  int level = 0;
  if (pulse_us >= 0) {
    s64 age = now_us() - pulse_us;
    if (age < 0) age = 0;
    if (age >= decay_us) {
      pulse_us = -1;
      testing = 0;
    } else {
      s64 l = (s64)peak * (decay_us - age) / decay_us;
      level = (int)((l * LEVEL_STEPS / 255) * 255 / LEVEL_STEPS);
      if (level < 0) level = 0;
      if (level > 255) level = 255;
    }
  }

  if (level == last_sent) return;   /* only talk to IOS when the step changes */
  last_sent = level;

  if (level > 0) {
    WIILIGHT_SetLevel(level);
    WIILIGHT_TurnOn();
  } else {
    WIILIGHT_SetLevel(0);
    WIILIGHT_TurnOff();
  }
#endif
}