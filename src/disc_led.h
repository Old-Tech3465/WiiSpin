#ifndef DISC_LED_H
#define DISC_LED_H
#include "common.h"

/* Wii disc-slot LED via libwiilight.
   Compiled in only when third_party/wiilight/{wiilight.h,libwiilight.a} exist
   (the Makefile then defines ENABLE_WIILIGHT and links -lwiilight).

   THREADING: wiilight goes through IOS IPC and may block. Main thread only,
   never from an interrupt handler. */

void disc_led_init(void);
void disc_led_shutdown(void);
void disc_led_set_enabled(int on);
int  disc_led_enabled(void);
int  disc_led_available(void);      /* 1 if built with libwiilight */

void disc_led_beat(int downbeat);   /* short pulse on a beat */
void disc_led_test(void);           /* 1 s full-brightness pulse, ignores enable */
void disc_led_tick(void);           /* drive the fade; call once per frame */
#endif