#ifndef DISPLAY_H
#define DISPLAY_H
#include "common.h"
#include <gccore.h>

/* TV geometry trim. The Wii cannot query a display (no HDMI/EDID), so this
 * is operator calibration, not detection. Only VI scan-out registers move:
 * fbWidth/efbHeight are untouched, so GX rendering is unaffected. */
#define DISPLAY_WIDTH_MIN (-60)
#define DISPLAY_WIDTH_MAX ( 60)
#define DISPLAY_SHIFT_MIN (-40)
#define DISPLAY_SHIFT_MAX ( 40)
#define DISPLAY_Y_MIN     (-24)
#define DISPLAY_Y_MAX     ( 24)

typedef struct { int width, shift_x, shift_y; } display_cfg_t;

/* Capture the UNMODIFIED mode geometry. Call once, before any trim. */
void display_init(GXRModeObj *mode, void *xfb);
void display_set(const display_cfg_t *cfg);
void display_get(display_cfg_t *out);
void display_reset(void);
void display_apply(void);
void display_geometry(char *out, size_t cap);

/* Modal calibration screen. 1 = saved, 0 = cancelled (geometry restored).
 * Modern UI only: it renders through GX. */
int display_calibrate(int sleep_minutes);
#endif