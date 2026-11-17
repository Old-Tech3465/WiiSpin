#ifndef VIZ_H
#define VIZ_H
#include "common.h"

#define VIZ_MAX_BINS  32
#define VIZ_DEF_BINS  26
#define VIZ_RATE_MAX  30
#define VIZ_BUF_CAP   4096      /* advertised buffer_capacity (bytes) */
#define VIZ_RING      128

#define VIZ_T_LOUDNESS 16
#define VIZ_T_BEAT     17
#define VIZ_T_FPEAK    18
#define VIZ_T_SPECTRUM 19
#define VIZ_T_PEAK     20

typedef struct {
  int active;                 /* visualizer stream is open */
  int n_bins;
  int rate_max;
  int tracks_downbeats;
  u16 bins[VIZ_MAX_BINS];
  u16 peak[VIZ_MAX_BINS];     /* decaying peak hold */
  u16 loudness;
  u16 f_hz, f_amp;
  u8  beat;                   /* 0..255 flash */
  u8  downbeat;
  u8  peak_flash;
  u32 rx, dropped, late;
} viz_view_t;

void viz_init(void);
void viz_reset(void);
void viz_stream_start(int n_bins, int rate_max, int has_spectrum, int tracks_downbeats);
void viz_stream_end(void);
void viz_clear(void);
/* type 16..20, payload AFTER the 8-byte timestamp, local display time */
void viz_push(int type, s64 local_us, const u8 *data, u32 len);
void viz_tick(viz_view_t *out);
int  viz_is_active(void);
#endif