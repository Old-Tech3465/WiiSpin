#ifndef UI_GX_H
#define UI_GX_H
#include <gccore.h>

#include "common.h"

int ui_gx_init(GXRModeObj* mode, void* xfb);
int ui_gx_ready(void);
void ui_gx_set_art(const u32* pixels, int width, int height);
void ui_gx_clear_art(void);
int ui_gx_art_ready(void); /* 1 when a decoded album texture is resident */
/* Crisp album-art thumbnail for the Now Playing card. Draws the decoded
 * image into the given square and returns 1 when a texture is resident,
 * 0 otherwise (the caller falls back to the placeholder). */
int ui_gx_art_thumb(int x, int y, int size);
void ui_gx_begin(int theme);
void ui_gx_end(void);

/* Primitives. Round rects, circles and gradients each emit ONE GX primitive
 * batch: the old per-scanline GX_Begin/End cost ~900 calls for one panel. */
/* Scissor a rectangle in the same 640x480 logical space as the primitives,
 * scaled to the EFB. Used by the scrolling title so glyphs cannot spill past
 * the band. Always pair with ui_gx_clip_reset() before drawing anything else.
 */
void ui_gx_clip(int x, int y, int width, int height);
void ui_gx_clip_reset(void);
void ui_gx_fill(int x, int y, int width, int height, u32 rgba);
void ui_gx_round_rect(int x, int y, int width, int height, int radius,
                      u32 rgba);
void ui_gx_round_gradient(int x, int y, int width, int height, int radius,
                          u32 top, u32 bottom);
void ui_gx_circle(int x, int y, int radius, u32 rgba);

/* Pointer transform: translate to (x,y) and rotate by deg (clockwise on
 * screen). Shapes are then drawn in LOCAL coords around the hotspot. */
void ui_gx_pointer_transform(int x, int y, f32 deg);
void ui_gx_pointer_reset(void);

/* Text. Glyph advances and atlas offsets are cached at init, so measuring
 * and drawing never call into SYS_GetFontTexture per character. */
void ui_gx_text(int x, int y, int size, u32 rgba, const char* text);
int ui_gx_text_width(int size, const char* text);
#endif