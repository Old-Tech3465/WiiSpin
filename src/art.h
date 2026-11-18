#ifndef ART_H
#define ART_H
#include "common.h"

#define ART_REQ_PX     320            /* ask the server for 320x320 */
#define ART_MAX_BYTES  (256 * 1024)
#define ART_SRC_MAX    320            /* decoded pixels we keep */

#define ART_MODE_OFF    0
#define ART_MODE_PIXELS 1             /* full RGB565 blit into the framebuffer */
#define ART_MODE_ANSI   2             /* 16-colour text cells (retro) */
#define ART_MODE_ASCII  3             /* luminance ramp */

#define ART_CELL_COLS 24
#define ART_CELL_ROWS 12

typedef struct {
  int valid;
  u32 rx_images, rx_bytes, dropped;
  int src_w, src_h;
  u8 avg_r, avg_g, avg_b;
  u8 cell[ART_CELL_COLS * ART_CELL_ROWS];   /* text-mode fallback grid */
} art_view_t;

void art_init(void);
void art_reset(void);
void art_stream_start(void);
void art_stream_end(void);
void art_clear_pending(void);

/* p points at the FLAGS byte (type byte already stripped).
   Returns 0, or -1 for a protocol error (caller must close). */
int  art_message(int type, s64 local_us, const u8 *p, u32 len);

void art_tick(void);
void art_get(art_view_t *out);
int  art_active(void);
int  art_palette_luma(int idx);

/* ---- pixel path ---- */
void art_bind_framebuffer(void *fb, int stride_bytes, int width, int height,
                          int bytes_per_pixel);
void art_set_mode(int mode);
int  art_get_mode(void);
void art_set_dither(int on);
int  art_get_dither(void);
void art_set_frame(int on);
int  art_get_frame(void);
int  art_pixels_available(void);
/* Draws into the bound framebuffer. Returns 1 if pixels were written. */
int  art_draw_pixels(int x, int y, int size);
#endif