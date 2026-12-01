#ifndef UI_GX_H
#define UI_GX_H

#include "common.h"
#include <gccore.h>

int ui_gx_init(GXRModeObj *mode, void *xfb);
int ui_gx_ready(void);
void ui_gx_set_art(const u32 *pixels, int width, int height);
void ui_gx_clear_art(void);
void ui_gx_begin(int theme);
void ui_gx_end(void);
void ui_gx_fill(int x, int y, int width, int height, u32 rgba);
void ui_gx_circle(int x, int y, int radius, u32 rgba);
void ui_gx_text(int x, int y, int size, u32 rgba, const char *text);
int ui_gx_text_width(int size, const char *text);

#endif
