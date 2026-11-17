#ifndef AUDIO_H
#define AUDIO_H
#include "common.h"
#define AUDIO_BUF_CAPACITY (256 * 1024)   /* advertised buffer_capacity */

void audio_init(void);
void audio_shutdown(void);
void audio_begin(int channels);                       /* stream/start */
void audio_end(void);                                 /* stream/end */
void audio_clear(s64 from_server_ts, int has_from);   /* stream/clear */
int  audio_enqueue(s64 local_start_us, s64 server_ts, const u8 *pcm_le, u32 len, int channels);
void audio_set_gain(int volume, int muted);
u32  audio_dma_count(void);                           /* IRQ count, for liveness */

typedef struct {
  u32 played_chunks, late_chunks, late_frames, gap_frames, underrun_frames;
  u32 cap_drops, queued_bytes, queued_chunks;
  u32 dma_calls, snap_events, resync_frames;
  s32 latency_us;        /* measured hardware latency */
  s64 first_target_us;   /* local time the stream anchored to */
  s64 timeline_us;       /* where the playhead is now */
  s64 head_start_us;     /* next queued chunk's target */
} audio_stats_t;
void audio_get_stats(audio_stats_t *s);
#endif