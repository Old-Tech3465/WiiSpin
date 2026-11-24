#ifndef DISC_LED_H
#define DISC_LED_H
#include "common.h"

/* Wii disc-slot LED via libwiilight (Cboomf, Beta 1).
   The library runs a software-PWM LWP thread and is designed for slow
   changes; hammering SetLevel races it and latches the pin on. We therefore
   use binary on/off with a generous dwell, never a fast fade.
   THREADING: main thread only, never from an interrupt handler. */

void disc_led_init(void);        /* idempotent - starts the thread once */
void disc_led_shutdown(void);
void disc_led_set_enabled(int on);
int  disc_led_enabled(void);
int  disc_led_available(void);   /* 1 if built with libwiilight */
int  disc_led_ready(void);       /* 1 if WIILIGHT_Init() has run */
int  disc_led_hw_on(void);       /* last state we told the hardware */

void disc_led_beat(int downbeat);
void disc_led_off(void);         /* force off now (stream end / idle) */
void disc_led_test(void);        /* slow 1s on / 1s off x4, verbose log */
void disc_led_tick(void);        /* call once per frame */
#endif