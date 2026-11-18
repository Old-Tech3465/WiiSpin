#ifndef ART_H
#define ART_H
#include "common.h"

#define ART_CELLS     12            /* 12x12 cell grid on screen */
#define ART_REQ_PX    48            /* request 48x48 (4x supersample) */
#define ART_MAX_BYTES (128 * 1024)

typedef struct {
  int valid;
  u8 cell[ART_CELLS * ART_CELLS];   /* ANSI palette index 0..15 */
  u32 rx_images, rx_bytes, dropped;
} art_view_t;

void art_init(void);
void art_reset(void);
void art_stream_start(void);
void art_stream_end(void);
void art_clear_pending(void);

/* p points at the FLAGS byte (type byte already stripped).
   local_us = announce timestamp translated to our clock.
   Returns 0, or -1 for a protocol error (caller must close). */
int  art_message(int type, s64 local_us, const u8 *p, u32 len);

void art_tick(void);                /* promote pending when due */
void art_get(art_view_t *out);
int  art_active(void);
int  art_palette_luma(int idx);     /* 0..255, for ASCII fallback */
#endif