#ifndef VIZ_H
#define VIZ_H
#include "common.h"

#define VIZ_MAX_BINS 32
#define VIZ_DEF_BINS 26
#define VIZ_RATE_MAX 30
#define VIZ_RING 128

/* Advertise what we can actually hold. viz_push() rejects anything beyond
 * VIZ_RING-1 queued frames, so telling the server 4096 only invites it to
 * overflow us: a climbing "viz drop" with vizlate=0 in the Dolphin log is
 * exactly that. */
#define VIZ_BUF_CAP (VIZ_RING - 1)

/* Frames up to this far behind arrival are still rendered (immediately, at
 * their own already-past timestamp); anything older is decorative-confusion
 * and is dropped. Group mixes can stamp frames at or just behind "now". */
#define VIZ_LATE_SLACK_US 1500000

#define VIZ_T_LOUDNESS 16
#define VIZ_T_BEAT 17
#define VIZ_T_FPEAK 18
#define VIZ_T_SPECTRUM 19
#define VIZ_T_PEAK 20

typedef struct {
  int active;
  int n_bins;
  int rate_max;
  int tracks_downbeats;
  u16 bins[VIZ_MAX_BINS];
  u16 peak[VIZ_MAX_BINS];
  u16 loudness;
  u16 f_hz, f_amp;
  u8 beat;
  u8 downbeat;
  u8 peak_flash;
  u32 beat_count; /* monotonic, process-wide: every applied beat */
  s64 beat_ts_us; /* timestamp of the newest applied beat frame  */
  u32 rx, dropped, late;
} viz_view_t;

void viz_init(void);
void viz_reset(void);
void viz_stream_start(int n_bins, int rate_max, int has_spectrum,
                      int tracks_downbeats);
void viz_stream_end(void);
void viz_clear(void);
void viz_push(int type, s64 local_us, const u8* data, u32 len);
void viz_tick(viz_view_t* out);
int viz_is_active(void);
#endif