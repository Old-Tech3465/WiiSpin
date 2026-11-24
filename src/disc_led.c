#include "disc_led.h"
#include "log.h"
#include <ogc/ipc.h>
#include <irq.h>

#define LED_REG ((volatile u32 *)0xCD0000C0)   /* HW GPIO out, uncached */
#define LED_BIT 0x20u                          /* bit 5 = slot LED */

/* Binary flash timing - only millisecond accuracy needed, no PWM. */
#define BEAT_ON_US   120000
#define DOWN_ON_US   200000
#define MIN_GAP_US    80000
#define IDLE_OFF_US  700000
#define TEST_ON_US  1000000
#define TEST_OFF_US 1000000
#define TEST_CYCLES       4

static int platform_ok = -1;
static int started, enabled, hw_on;
static s64 switch_us;
static s64 last_beat_us = -1;
static s64 hold_us = BEAT_ON_US;
static int test_left;

static int check_platform(void) {
  if (platform_ok >= 0) return platform_ok;
  int fd = IOS_Open("/dev/dolphin", 0);
  if (fd >= 0) {
    IOS_Close(fd);
    platform_ok = 0;
    log_printf("disc led: Dolphin detected - no slot LED");
    return 0;
  }
  platform_ok = 1;
  return 1;
}

/* Single 32-bit RMW. Only bit 5 is touched; every other GPIO is preserved.
   Uncached mirror, so no DCFlushRange is needed. */
static void hw_set(int on, int verbose) {
  if (platform_ok == 1) {
    u32 lvl = IRQ_Disable();
    u32 v = *LED_REG;
    if (on) v |= LED_BIT;
    else    v &= ~LED_BIT;
    *LED_REG = v;
    IRQ_Restore(lvl);
  }
  hw_on = on;
  switch_us = now_us();
  if (verbose) log_printf("disc led: %s", on ? "ON" : "OFF");
}

int disc_led_available(void) { return check_platform(); }
int disc_led_ready(void)     { return started; }
int disc_led_enabled(void)   { return enabled; }
int disc_led_hw_on(void)     { return hw_on; }

void disc_led_init(void) {
  if (started) return;
  if (!check_platform()) return;
  started = 1;
  hw_set(0, 1);
  log_printf("disc led: GPIO backend ready (0xCD0000C0 bit 5, no thread)");
}

void disc_led_off(void) {
  test_left = 0;
  last_beat_us = -1;
  if (hw_on) hw_set(0, 0);
}

void disc_led_shutdown(void) {
  disc_led_off();
  enabled = 0;
  if (started) {
    hw_set(0, 0);
    started = 0;
    log_printf("disc led: stopped, LED off");
  }
}

void disc_led_set_enabled(int on) {
  enabled = on ? 1 : 0;
  if (!enabled) disc_led_off();
  log_printf("disc led: beat pulsing %s", enabled ? "enabled" : "disabled");
}

void disc_led_beat(int downbeat) {
  if (!started || !enabled || test_left) return;
  s64 now = now_us();
  last_beat_us = now;
  if (hw_on) {
    if (downbeat) hold_us = DOWN_ON_US;   /* stretch a downbeat */
    return;
  }
  if (now - switch_us < MIN_GAP_US) return;
  hold_us = downbeat ? DOWN_ON_US : BEAT_ON_US;
  hw_set(1, 0);
}

void disc_led_test(void) {
  if (!check_platform()) {
    log_printf("disc led test: no slot LED on this platform");
    return;
  }
  if (!started) disc_led_init();
  if (!started) return;
  test_left = TEST_CYCLES;
  log_printf("disc led test: %d cycles of 1 s on / 1 s off", TEST_CYCLES);
  hw_set(1, 1);
}

void disc_led_tick(void) {
  if (!started) return;
  s64 now = now_us();

  if (test_left) {
    if (hw_on && now - switch_us >= TEST_ON_US) {
      hw_set(0, 1);
    } else if (!hw_on && now - switch_us >= TEST_OFF_US) {
      if (--test_left > 0) hw_set(1, 1);
      else log_printf("disc led test: done");
    }
    return;
  }

  if (!enabled) { if (hw_on) hw_set(0, 0); return; }

  if (hw_on &&
      (now - switch_us >= hold_us ||
       (last_beat_us >= 0 && now - last_beat_us > IDLE_OFF_US))) {
    hw_set(0, 0);
  }
}