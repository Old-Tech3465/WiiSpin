#include "disc_led.h"
#include "log.h"

#ifdef ENABLE_WIILIGHT
#include <wiilight.h>
#endif

#define DECAY_US      200000      /* full fade-out time */
#define LEVEL_STEPS   16          /* quantise so we don't spam IOS */
#define PEAK_NORMAL   170
#define PEAK_DOWNBEAT 255

static int inited;
static int enabled = 1;
static s64 beat_us = -1;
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
  log_printf("disc led: not built (third_party/wiilight missing)");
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
  beat_us = -1;
  last_sent = -1;
}

void disc_led_set_enabled(int on) {
  enabled = on ? 1 : 0;
  if (!enabled) {
    beat_us = -1;
#ifdef ENABLE_WIILIGHT
    if (inited) { WIILIGHT_SetLevel(0); WIILIGHT_TurnOff(); }
#endif
    last_sent = -1;
  }
  log_printf("disc led: %s", enabled ? "enabled" : "disabled");
}

int disc_led_enabled(void) { return enabled; }

void disc_led_beat(int downbeat) {
  if (!inited || !enabled) return;
  beat_us = now_us();
  peak = downbeat ? PEAK_DOWNBEAT : PEAK_NORMAL;
}

void disc_led_tick(void) {
#ifdef ENABLE_WIILIGHT
  if (!inited || !enabled) return;

  int level = 0;
  if (beat_us >= 0) {
    s64 age = now_us() - beat_us;
    if (age < 0) age = 0;
    if (age >= DECAY_US) {
      beat_us = -1;
    } else {
      /* linear fade; quantise to LEVEL_STEPS so IOS sees few transitions */
      s64 l = (s64)peak * (DECAY_US - age) / DECAY_US;
      level = (int)((l * LEVEL_STEPS / 255) * 255 / LEVEL_STEPS);
      if (level < 0) level = 0;
      if (level > 255) level = 255;
    }
  }

  if (level == last_sent) return;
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