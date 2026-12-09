#ifndef VIZ_H
#define VIZ_H
#include "common.h"

#define VIZ_MAX_BINS 32
#define VIZ_DEF_BINS 26
#define VIZ_RATE_MAX 30

/* Ring depth. Sized so the byte budget below binds before the frame count
 * does at any realistic traffic mix, giving the server room to send frames
 * AHEAD of playback the way the spec intends. 512 * sizeof(vframe_t) = 44 KiB
 * of .bss, against the audio arena's 562 KiB. */
#define VIZ_RING 512

/* visualizer@v1 buffer_capacity is in BYTES, counting each reassembled
 * message's type byte + 8-byte timestamp + data -- NOT frames. Advertising
 * VIZ_RING-1 (127) told the server it had 127 BYTES, i.e. two spectrum frames
 * (~34 ms), so it could never send ahead and had to omit frames when the
 * budget was full: frames arriving 0-30 ms late and beat_rx stalling with
 * beat_lost=0 were both that.
 *
 * Derive from the SMALLEST frame (beat/peak = 1+8+1) so the server can never
 * have more than VIZ_RING-1 messages outstanding regardless of type mix.
 * Using the largest frame instead would advertise ~37 KB and permit ~3700
 * tiny frames, overflowing the ring again. */
#define VIZ_FRAME_MIN_BYTES (1 + 8 + 1)
#define VIZ_BUF_CAP ((VIZ_RING - 1) * VIZ_FRAME_MIN_BYTES)

/* SAFETY NET, not spec behaviour. The spec says data already past on arrival
 * is dropped and stale frames are never rendered. With the capacity above
 * fixed, frames should arrive ahead and this should never trigger; it stays
 * until a log confirms that, then it comes out. */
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
  /* Beat telemetry, process-wide and monotonic so they can be diffed across
   * reconnects: arrived / applied / discarded. applied > rx counts fill-ins. */
  u32 beat_count;
  u32 beat_rx;
  u32 beat_lost;
  s64 beat_ts_us;
  u32 peak_count; /* monotonic applied-peak counter, for the LED edge detector
                   */
  /* Peak equivalents, for led_source = peak. Process-wide and monotonic for
   * the same reason beat_count is: the heartbeat diffs them across
   * reconnects, so they must never go backwards. */
  u32 peak_count;
  s64 peak_ts_us;
  u32 rx, dropped, late;
} viz_view_t;

void viz_init(void);
void viz_reset(void);
void viz_stream_start(int n_bins, int rate_max, int has_spectrum,
                      int tracks_downbeats);
void viz_stream_end(void);
void viz_clear(void);
void viz_push(int type, s64 local_us, const u8* data, u32 len);
/* Peak-cap fall speed (Track A). Main-thread only; read by viz_tick(). */
void viz_set_peak_fall_us(s64 us);
void viz_tick(viz_view_t* out);
int viz_is_active(void);
#endif