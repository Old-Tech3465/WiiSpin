#ifndef DISC_LED_H
#define DISC_LED_H
#include "common.h"

/* Wii disc-slot LED via libwiilight.
   Compiled in only when vendor/wiilight/{wiilight.h,libwiilight.a} exist AND
   the build/ pass sees them (Makefile defines ENABLE_WIILIGHT, links -lwiilight).
   THREADING: main thread only, never from an interrupt handler. */

void disc_led_init(void);
void disc_led_shutdown(void);
void disc_led_set_enabled(int on);
int  disc_led_enabled(void);
int  disc_led_available(void);      /* 1 if built with libwiilight */
int  disc_led_ready(void);          /* 1 if WIILIGHT_Init() has run */
void disc_led_beat(int downbeat);
void disc_led_test(void);           /* 1 s pulse; auto-inits (explicit opt-in) */
void disc_led_tick(void);
#endif