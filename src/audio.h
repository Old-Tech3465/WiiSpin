#ifndef AUDIO_H
#define AUDIO_H
#include "common.h"

/* Playback ring.
 *
 * The arena is statically sized at AUDIO_BUF_MAX_BYTES and buffer_ms only
 * moves the usable ceiling inside it: large buffers are static, never stack
 * (see AGENTS.md). Sizing for the worst case (stereo) means mono streams get
 * roughly twice the requested wall-clock depth, which is harmless.
 *
 * 48 kHz * 2 ch * 2 bytes = 192 bytes per ms, so 10000 ms = 1,920,000 B,
 * comfortably inside the 2 MiB arena. */
#define AUDIO_BUF_MAX_BYTES      (2 * 1024 * 1024)
#define AUDIO_BUF_MIN_MS         500
#define AUDIO_BUF_MAX_MS         10000
#define AUDIO_BUF_DEFAULT_MS     3000
#define AUDIO_BUF_STEP_MS        500

#define AUDIO_LATENCY_DEFAULT_US 4000
#define AUDIO_LATENCY_MAX_US     20000

void audio_init(void);
void audio_shutdown(void);
void audio_begin(int channels);
void audio_end(void);
void audio_clear(s64 from_server_ts, int has_from);
int  audio_enqueue(s64 local_start_us, s64 server_ts, const u8 *pcm_le, u32 len, int channels);
void audio_set_gain(int volume, int muted);
u32  audio_dma_count(void);

/* Wii DAC/DMA compensation. 0 = let MA's delay slider be the total delay. */
void audio_set_latency_us(int us);
int  audio_get_latency_us(void);

/* Dropout resilience. Changing the depth clears the queue and re-anchors.
 * buffer_capacity is advertised in client/hello, so a change is only fully
 * in effect after a reconnect; client/state min_buffer_ms updates at once. */
void audio_set_buffer_ms(int ms);
int  audio_get_buffer_ms(void);
u32  audio_capacity_bytes(void);
u32  audio_bytes_for_ms(int ms);

void audio_shift_targets(s64 delta_us);

typedef struct {
    u32 played_chunks, late_chunks, late_frames, gap_frames, underrun_frames;
    u32 cap_drops, queued_bytes, queued_chunks;
    u32 dma_calls, snap_events, resync_frames;
    u32 capacity_bytes;
    s32 latency_us;
    int buffer_ms;
    s64 first_target_us, timeline_us, head_start_us;
} audio_stats_t;

void audio_get_stats(audio_stats_t *s);
#endif