#include "disc_led.h"

#include <irq.h>
#include <ogc/ipc.h>
#include <unistd.h>

#include "log.h"

/* Slot LED = bit 5 of the Hollywood GPIO output register (uncached mirror). */
#define LED_REG ((volatile u32*)0xCD0000C0)
#define LED_BIT 0x20u

/* Software PWM. 8 steps x 1 ms = 8 ms period = 125 Hz carrier.
   If low brightness visibly flickers, drop PWM_STEPS to 4 (250 Hz, 4 levels).
 */
#define PWM_STEPS 8
#define PWM_TICK_US 1000
#define IDLE_TICK_US 5000

/* Envelope: ramp INTO the predicted beat, decay out of it. */
#define ATTACK_US 90000      /* fade-in before the beat */
#define DECAY_US 200000      /* fade-out after the beat */
#define DOWN_DECAY_US 280000 /* downbeats linger a little */
#define MISS_US                                                            \
  450000                   /* grace for a late or interpolated beat: viz.c \
                              interpolates missed beats at pred+300 ms, so \
                              this must sit above that to avoid a phantom  \
                              pulse landing before the fill-in */
#define IBI_MIN_US 200000  /* 300 BPM */
#define IBI_MAX_US 2000000 /*  30 BPM */
#define STALE_US 1500000   /* beats stopped -> forget the tempo */

#define TEST_ON_US 1000000
#define TEST_OFF_US 1000000
#define TEST_CYCLES 4

#define LED_STACK_SZ 8192
#define LED_PRIO 60 /* below the net thread (65) */
#define STACK_FILL 0x5A

static int platform_ok = -1;
static int started, enabled;
static volatile int target_duty; /* 0..PWM_STEPS, written by main thread */
static volatile int running;
static lwp_t led_tid;
static u8 led_stack[LED_STACK_SZ] ATTRIBUTE_ALIGN(32);

static s64 last_beat_us = -1;
static s64 ibi_us;         /* smoothed inter-beat interval */
static s64 pred_us;        /* predicted next beat */
static int armed;          /* prediction valid for one beat */
static s64 centre_us = -1; /* real beat we are decaying from */
static s64 decay_us = DECAY_US;
static int pulsing;

static int bright_pct = 100;
static int decay_pct = 100;

static int test_left;
static s64 switch_us;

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

/* Single 32-bit RMW, only bit 5 touched. */
static void led_write(int on) {
  if (platform_ok != 1) return;
  u32 lvl = IRQ_Disable();
  u32 v = *LED_REG;
  if (on)
    v |= LED_BIT;
  else
    v &= ~LED_BIT;
  *LED_REG = v;
  IRQ_Restore(lvl);
}

static void* led_loop(void* arg) {
  (void)arg;
  int phase = 0;
  while (running) {
    int d = target_duty;
    if (d <= 0) { /* solid off: cheap idle */
      led_write(0);
      phase = 0;
      usleep(IDLE_TICK_US);
      continue;
    }
    if (d >= PWM_STEPS) { /* solid on: no toggling needed */
      led_write(1);
      phase = 0;
      usleep(IDLE_TICK_US);
      continue;
    }
    led_write(phase < d);
    if (++phase >= PWM_STEPS) phase = 0;
    usleep(PWM_TICK_US);
  }
  led_write(0); /* never leave it lit */
  return NULL;
}

int disc_led_available(void) { return check_platform(); }
int disc_led_ready(void) { return started; }
int disc_led_enabled(void) { return enabled; }
int disc_led_hw_on(void) { return target_duty > 0; }

void disc_led_init(void) {
  if (started) return;
  if (!check_platform()) return;
  led_write(0);
  target_duty = 0;
  running = 1;
  memset(led_stack, STACK_FILL, sizeof led_stack);
  if (LWP_CreateThread(&led_tid, led_loop, NULL, led_stack, LED_STACK_SZ,
                       LED_PRIO) != 0) {
    running = 0;
    log_printf("disc led: PWM thread create failed");
    return;
  }
  started = 1;
  log_printf("disc led: PWM thread up, %d steps, ~%d Hz carrier, %d B stack",
             PWM_STEPS, 1000000 / (PWM_STEPS * PWM_TICK_US), LED_STACK_SZ);
}

/* Peak-driven pulse. Peaks arrive on any transient (spec rate-limits them to
 * ~80 ms apart), so the tempo machinery is cleared rather than fed irregular
 * intervals - otherwise ibi_us would wander and the attack ramp would fire
 * off-grid. Decay is 70 % of the beat decay so individual hits stay readable
 * when they arrive fast. Switching back to beat mode re-learns the grid. */
void disc_led_peak(void) {
  if (!enabled || !started) return;
  last_beat_us = -1;
  ibi_us = 0;
  pred_us = 0;
  armed = 0;
  centre_us = now_us();
  decay_us = DECAY_US * 7 / 10;
  pulsing = 1;
}

void disc_led_off(void) {
  test_left = 0;
  last_beat_us = -1;
  ibi_us = 0;
  pred_us = 0;
  armed = 0;
  pulsing = 0;
  target_duty = 0;
}

void disc_led_shutdown(void) {
  disc_led_off();
  enabled = 0;
  if (started) {
    running = 0;
    LWP_JoinThread(led_tid, NULL);
    started = 0;
    led_write(0);
    u32 i = 0;
    while (i < LED_STACK_SZ && led_stack[i] == STACK_FILL) i++;
    log_printf("disc led: stopped, LED off, stack free %lu B",
               (unsigned long)i);
  }
}

void disc_led_set_brightness(int percent) {
  if (percent < 1) percent = 1;
  if (percent > 100) percent = 100;
  bright_pct = percent;
}

void disc_led_set_decay(int percent) {
  if (percent < 20) percent = 20;
  if (percent > 300) percent = 300;
  decay_pct = percent;
}

void disc_led_set_enabled(int on) {
  enabled = on ? 1 : 0;
  if (!enabled) disc_led_off();
  log_printf("disc led: beat pulsing %s", enabled ? "enabled" : "disabled");
}

void disc_led_test(void) {
  if (!check_platform()) {
    log_printf("disc led test: no slot LED on this platform");
    return;
  }
  if (!started) disc_led_init();
  if (!started) return;
  test_left = TEST_CYCLES;
  switch_us = now_us();
  target_duty = PWM_STEPS;
  log_printf("disc led test: %d cycles of 1 s on / 1 s off", TEST_CYCLES);
}

void disc_led_beat(int downbeat, s64 beat_us) {
  if (!started || !enabled || test_left) return;
  s64 now = now_us();
  /* Tempo and prediction stay on the frame's true beat grid. */
  if (beat_us <= 0 || beat_us > now) beat_us = now;

  /* Learn the tempo. Reject wild intervals so one dropped beat can't
     throw the prediction off by an octave. */
  if (last_beat_us >= 0) {
    s64 dt = beat_us - last_beat_us;
    if (dt >= IBI_MIN_US && dt <= IBI_MAX_US) {
      if (ibi_us == 0)
        ibi_us = dt;
      else if (dt * 100 > ibi_us * 65 && dt * 100 < ibi_us * 135)
        ibi_us = (ibi_us * 3 + dt) / 4;
    }
  }
  last_beat_us = beat_us;

  /* The fade-IN (attack) already peaked on the grid via the prediction.
   * Anchor the decay tail to NOW so a late-arriving frame still produces a
   * full-brightness pulse instead of one that starts partly faded. */
  centre_us = now;
  decay_us = downbeat ? DOWN_DECAY_US : DECAY_US;
  pulsing = 1;

  /* Arm exactly ONE prediction for the next beat. */
  armed = 0;
  pred_us = 0;
  if (ibi_us > 0) {
    pred_us = beat_us + ibi_us;
    armed = 1;
  }
}

void disc_led_tick(void) {
  if (!started) return;
  s64 now = now_us();

  if (test_left) {
    if (target_duty > 0 && now - switch_us >= TEST_ON_US) {
      target_duty = 0;
      switch_us = now;
    } else if (target_duty == 0 && now - switch_us >= TEST_OFF_US) {
      if (--test_left > 0) {
        target_duty = PWM_STEPS;
        switch_us = now;
      } else
        log_printf("disc led test: done");
    }
    return;
  }
  if (!enabled) {
    target_duty = 0;
    return;
  }

  /* Beats stopped: forget the tempo so we never pulse on a stale guess.
   * Slow material legitimately spaces beats 1.5-2.4 s apart; the fixed
   * 1.5 s window disarmed the prediction between nearly every pair of
   * beats and left missed beats uncovered. Scale it to three learned
   * intervals once the tempo is known. */
  s64 stale_us = (ibi_us > 0 && ibi_us * 3 > STALE_US) ? ibi_us * 3 : STALE_US;
  if (last_beat_us >= 0 && now - last_beat_us > stale_us) {
    ibi_us = 0;
    armed = 0;
    pulsing = 0;
  }
  /* Prediction missed (beat frame dropped): give a full-brightness pulse
   * now rather than a decay anchored to a pred_us that is already stale. */
  if (armed && now > pred_us + MISS_US) {
    centre_us = now;
    decay_us = DECAY_US;
    pulsing = 1;
    armed = 0;
    pred_us = 0;
  }

  int duty = 0;
  /* Predictive attack: ramp up so full brightness lands ON the beat. */
  if (armed) {
    s64 t0 = pred_us - ATTACK_US;
    if (now >= t0) {
      s64 num = now - t0;
      if (num > ATTACK_US) num = ATTACK_US; /* hold at peak if beat is late */
      int a = (int)((s64)PWM_STEPS * num / ATTACK_US);
      if (a > duty) duty = a;
    }
  }
  /* Real-beat decay, length scaled by the appearance knob. The fade-IN and
   * the tempo grid are untouched, so the pulse still peaks on the beat. */
  if (pulsing) {
    s64 dur = decay_us * decay_pct / 100;
    s64 age = now - centre_us;
    if (age < 0) age = 0;
    if (age >= dur) {
      pulsing = 0;
    } else {
      int b = (int)((s64)PWM_STEPS * (dur - age) / dur);
      if (b > duty) duty = b;
    }
  }
  /* Brightness cap. PWM_STEPS is full scale, so 25/50/75 % map to duty 2/4/6
   * - three visibly distinct levels, and never fully dark. */
  if (bright_pct < 100) {
    int cap = PWM_STEPS * bright_pct / 100;
    if (cap < 1) cap = 1;
    if (duty > cap) duty = cap;
  }
  target_duty = duty;
}