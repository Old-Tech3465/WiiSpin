#ifndef DISC_LED_H
#define DISC_LED_H
#include "common.h"

/* Wii disc-slot LED, direct GPIO. No libwiilight, no worker thread.
 *
 * Slot LED = bit 5 of the Hollywood GPIO output register, 0xCD0000C0
 * (uncached PPC mirror of 0x0D0000C0). Confirmed two ways: the vendored
 * libwiilight.a imports ONLY LWP_CreateThread + nanosleep (no IOS_*), and
 * GlowWii pokes the same register/bit. Both use a thread solely to fake
 * brightness with software PWM; a beat flash is binary, so we just store
 * the bit from the main loop and skip the thread entirely.
 *
 * Main-thread API only. led_write() is a single read-modify-write with
 * interrupts disabled, so it cannot race libogc's own GPIO users.
 */

void disc_led_init(void);
void disc_led_shutdown(void);      /* forces the LED off */
void disc_led_set_enabled(int on);
int  disc_led_enabled(void);
int  disc_led_available(void);     /* 0 on Dolphin (no slot LED) */
int  disc_led_ready(void);
int  disc_led_hw_on(void);

void disc_led_beat(int downbeat);
void disc_led_off(void);
void disc_led_test(void);          /* 4 x 1 s on / 1 s off, verbose */
void disc_led_tick(void);          /* call once per frame */
#endif