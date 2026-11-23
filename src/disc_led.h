#ifndef DISC_LED_H
#define DISC_LED_H
#include "common.h"

/* Wii disc-slot LED via libwiilight.
   Compiled in only when third_party/wiilight/{wiilight.h,libwiilight.a} exist
   (the Makefile then defines ENABLE_WIILIGHT and links -lwiilight).

   THREADING: wiilight calls go through IOS IPC and may block. Never call any
   of these from an interrupt handler - main thread only. */

void disc_led_init(void);
void disc_led_shutdown(void);
void disc_led_set_enabled(int on);
int  disc_led_enabled(void);
int  disc_led_available(void);      /* 1 if built with libwiilight */

/* Register a beat. downbeat = brighter, longer pulse. */
void disc_led_beat(int downbeat);
/* Drive the decay envelope. Call once per frame from the main loop. */
void disc_led_tick(void);
#endif