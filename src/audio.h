#ifndef AUDIO_H
#define AUDIO_H
#include "common.h"
#define AUDIO_BUF_CAPACITY (256 * 1024)   /* advertised buffer_capacity */

void audio_init(void);
void audio_shutdown(void);                            /* pause DSP output on exit */
void audio_begin(int channels);                       /* stream/start */
void audio_end(void);                                 /* stream/end */
void audio_clear(s64 from_server_ts, int has_from);   /* stream/clear */
int  audio_enqueue(s64 local_start_us, s64 server_ts, const u8 *pcm_le, u32 len, int channels);
void audio_set_gain(int volume, int muted);

typedef struct {
  u32 played_chunks, late_chunks, late_frames, gap_frames, underrun_frames;
  u32 cap_drops, queued_bytes, queued_chunks;
} audio_stats_t;
void audio_get_stats(audio_stats_t *s);
#endif