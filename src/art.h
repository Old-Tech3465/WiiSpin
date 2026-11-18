#ifndef ART_H
#define ART_H
#include "common.h"

#define ART_REQ_PX     160          /* request 160x160 JPEG from the server */
#define ART_MAX_BYTES  (128 * 1024)

#define ART_COLS_SMALL 24           /* player page: 1 char per cell */
#define ART_ROWS_SMALL 12
#define ART_COLS_BIG   40           /* album-art page */
#define ART_ROWS_BIG   20

typedef struct {
  int valid;
  u8 small[ART_COLS_SMALL * ART_ROWS_SMALL];   /* ANSI palette index 0..15 */
  u8 big[ART_COLS_BIG * ART_ROWS_BIG];
  u32 rx_images, rx_bytes, dropped;
} art_view_t;

void art_init(void);
void art_reset(void);
void art_stream_start(void);
void art_stream_end(void);
void art_clear_pending(void);
void art_set_flip(int flip);

/* p points at the FLAGS byte (type byte already stripped).
   Returns 0, or -1 for a protocol error (caller must close). */
int  art_message(int type, s64 local_us, const u8 *p, u32 len);

void art_tick(void);
void art_get(art_view_t *out);
int  art_active(void);
int  art_palette_luma(int idx);
#endif