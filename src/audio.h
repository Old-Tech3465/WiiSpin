#ifndef AUDIO_H
#define AUDIO_H
#include "common.h"
#define AUDIO_BUF_CAPACITY (256 * 1024)   /* advertised buffer_capacity */

#define AUDIO_LATENCY_DEFAULT_US 4000     /* DAC/DMA pipeline estimate */
#define AUDIO_LATENCY_MAX_US     20000

void audio_init(void);
void audio_shutdown(void);
void audio_begin(int channels);                       /* stream/start */
void audio_end(void);                                 /* stream/end */
void audio_clear(s64 from_server_ts, int has_from);   /* stream/clear */
int  audio_enqueue(s64 local_start_us, s64 server_ts, const u8 *pcm_le, u32 len, int channels);
void audio_set_gain(int volume, int muted);
u32  audio_dma_count(void);

/* Hardware latency: self-compensated, separate from MA's output_delay_ms.
   Set latency_us=0 to make MA's slider the only delay in the system. */
void audio_set_latency_us(int us);
int  audio_get_latency_us(void);

/* Re-time every queued chunk when the delay changes live.
   delta_us = (old_delay_ms - new_delay_ms) * 1000 */
void audio_shift_targets(s64 delta_us);

typedef struct {
  u32 played_chunks, late_chunks, late_frames, gap_frames, underrun_frames;
  u32 cap_drops, queued_bytes, queued_chunks;
  u32 dma_calls, snap_events, resync_frames;
  s32 latency_us;
  s64 first_target_us;
  s64 timeline_us;
  s64 head_start_us;
} audio_stats_t;
void audio_get_stats(audio_stats_t *s);
#endif