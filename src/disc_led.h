#ifndef DISC_LED_H
#define DISC_LED_H
#include "common.h"

/* Wii disc-slot LED, direct GPIO. No libwiilight, no prebuilt binary.
 *
 * Slot LED = bit 5 of the Hollywood GPIO output register, 0xCD0000C0
 * (uncached PPC mirror of 0x0D0000C0). Confirmed two ways: the vendored
 * libwiilight.a imports ONLY LWP_CreateThread + nanosleep (no IOS_*), and
 * GlowWii pokes the same register/bit. Both use a thread solely to fake
 * brightness with software PWM.
 *
 * The pin is a binary output - there is no brightness register - so we run
 * our OWN small LWP worker (disc_led.c) that software-PWMs the pin:
 * 8 steps x 1 ms = ~125 Hz carrier. The main thread writes a target duty
 * cycle once per frame via disc_led_tick(); the worker only ever stores
 * bit 5 with interrupts disabled, so it cannot race libogc's GPIO users.
 * The worker is created at most once, and stopped + joined on shutdown
 * with the pin forced low.
 *
 * Main-thread API only. The LED is never driven from the audio IRQ.
 */

void disc_led_init(void);
void disc_led_shutdown(void); /* forces the LED off, joins the worker */
void disc_led_set_enabled(int on);
/* Energy-onset pulse for led_source = peak. Disarms the beat predictor:
 * peaks are transients, not a tempo grid. Main-thread only. */
void disc_led_peak(void);
/* Appearance knobs (Track A). Main-thread only; disc_led_tick() applies them.
 * Safe before disc_led_init() - they only store values. The self-test stays
 * at full brightness so it remains a wiring check. */
void disc_led_set_brightness(int percent); /* 1..100, caps the PWM duty */
void disc_led_set_decay(int percent);      /* 20..300, scales fade-out  */
int disc_led_enabled(void);
int disc_led_available(void); /* 0 on Dolphin (no slot LED) */
int disc_led_ready(void);
int disc_led_hw_on(void);
/* downbeat + the beat frame's own timestamp (local timeline, us). The
 * timestamp - not the moment the 20 Hz tick consumed the frame - drives the
 * tempo learning and pulse phase, so the LED lands on the real beat. Pass 0
 * to fall back to the current time. */
void disc_led_beat(int downbeat, s64 beat_us);
void disc_led_off(void);
void disc_led_test(void); /* 4 x 1 s on / 1 s off, verbose */
void disc_led_tick(void); /* call once per frame */
#endif