#include "audio.h"
#include <aesndlib.h>
#include <cache.h>
#include <irq.h>
#include <math.h>

#define MAX_CHUNKS 1024
#define LATENCY_NS 5000000LL          /* ~5ms DMA/backend latency estimate */
#define FRAME_NS_NUM 125000           /* ns per frame = 125000/6 (exact at 48kHz) */
#define FRAME_NS_DEN 6

typedef struct {
  u32 off, len, consumed, frames;
  s64 start_us, server_ts;
  u8 ch;
} chunk_t;

static u8 arena[AUDIO_BUF_CAPACITY] ATTRIBUTE_ALIGN(32);
static chunk_t chunks[MAX_CHUNKS];
static volatile u32 head, tail, wr_pos, arena_used, acct_used;
static volatile int active;
static volatile s64 base_ns;
static volatile u64 samples;
static volatile s32 gain_cur = 65536, gain_target = 65536;
static volatile audio_stats_t st;

static inline s16 rd16(u32 o) {
  u8 a = arena[o];
  u8 b = arena[o + 1 < AUDIO_BUF_CAPACITY ? o + 1 : 0];
  return (s16)((u16)a | ((u16)b << 8));   /* Sendspin PCM is little-endian */
}

static void pop_head(void) {
  arena_used -= chunks[head].len;
  acct_used  -= chunks[head].len + 13;
  head = (head + 1) % MAX_CHUNKS;
  st.played_chunks++;
}

/* AESND IRQ callback: len is 384 bytes = 96 stereo s16 frames, big-endian out. */
static void dsp_fill(void *buf, u32 len) {
  u8 *out = buf;
  u32 frames = len / 4;
  static s16 last_l, last_r;
  static u32 gap_run;

  if (!active) {
    memset(out, 0, len);
    DCFlushRange(out, len);
    return;
  }
  for (u32 i = 0; i < frames; i++) {
    s64 t = base_ns + (s64)(samples * FRAME_NS_NUM / FRAME_NS_DEN);
    s16 l = 0, r = 0;
    int have = 0;
    while (head != tail) {
      chunk_t *c = &chunks[head];
      s64 start = c->start_us * 1000;
      s64 next  = start + (s64)c->consumed * FRAME_NS_NUM / FRAME_NS_DEN;
      s64 end   = start + (s64)c->frames   * FRAME_NS_NUM / FRAME_NS_DEN;
      if (t >= end) {                       /* whole remainder is late -> drop */
        st.late_chunks++;
        st.late_frames += c->frames - c->consumed;
        pop_head();
        continue;
      }
      if (t < next) break;                  /* early -> pad this frame */
      if (t > next) {                       /* late prefix inside chunk -> skip */
        u32 skip = (u32)(((t - next) * FRAME_NS_DEN) / FRAME_NS_NUM);
        if (skip > c->frames - c->consumed) skip = c->frames - c->consumed;
        c->consumed += skip;
        st.late_frames += skip;
      }
      u32 fo = (c->off + c->consumed * 2 * c->ch) % AUDIO_BUF_CAPACITY;
      l = rd16(fo);
      r = (c->ch == 2) ? rd16((fo + 2) % AUDIO_BUF_CAPACITY) : l;
      c->consumed++;
      if (c->consumed == c->frames) pop_head();
      have = 1;
      break;
    }
    if (!have) {
      gap_run++;
      if (head == tail) st.underrun_frames++; else st.gap_frames++;
      if (gap_run <= 4) { l = last_l; r = last_r; }   /* tiny gap: repeat frame */
      else { l = 0; r = 0; }
    } else gap_run = 0;

    /* ~2ms ramp to target gain, (v/100)^1.5 taper like the Android app */
    if (gain_cur < gain_target) { gain_cur += 683; if (gain_cur > gain_target) gain_cur = gain_target; }
    else if (gain_cur > gain_target) { gain_cur -= 683; if (gain_cur < gain_target) gain_cur = gain_target; }
    l = (s16)(((s32)l * gain_cur) >> 16);
    r = (s16)(((s32)r * gain_cur) >> 16);
    last_l = l; last_r = r;
    out[0] = (u8)(l >> 8); out[1] = (u8)l;   /* DSP/AI wants big-endian */
    out[2] = (u8)(r >> 8); out[3] = (u8)r;
    out += 4;
    samples++;
  }
  DCFlushRange(buf, len);
}

void audio_init(void) {
  AESND_Init();
  AESND_RegisterAudioCallback(dsp_fill);   /* no voices allocated: we own the mix buffer */
  AESND_Pause(false);
}

void audio_shutdown(void) {
  AESND_Pause(true);
}

static void reset_queue_locked(void) {
  head = tail = wr_pos = arena_used = acct_used = 0;
  samples = 0;
  base_ns = (s64)now_us() * 1000 + LATENCY_NS;
}

void audio_begin(int channels) {
  u32 lvl = IRQ_Disable();
  reset_queue_locked();
  active = 1;
  IRQ_Restore(lvl);
  (void)channels;
}

void audio_end(void) {
  u32 lvl = IRQ_Disable();
  active = 0;
  reset_queue_locked();
  IRQ_Restore(lvl);
}

void audio_clear(s64 from_ts, int has_from) {
  u32 lvl = IRQ_Disable();
  if (!has_from) {
    reset_queue_locked();
  } else {
    /* drop only buffered chunks at/after from_timestamp (they sit at the tail) */
    while (tail != head) {
      u32 last = (tail + MAX_CHUNKS - 1) % MAX_CHUNKS;
      if (chunks[last].server_ts < from_ts) break;
      wr_pos = chunks[last].off;
      arena_used -= chunks[last].len;
      acct_used  -= chunks[last].len + 13;
      tail = last;
    }
  }
  IRQ_Restore(lvl);
}

int audio_enqueue(s64 local_start_us, s64 server_ts, const u8 *pcm, u32 len, int ch) {
  if (len == 0 || len % (2 * ch)) return -3;
  u32 lvl = IRQ_Disable();
  if (acct_used + len + 13 > AUDIO_BUF_CAPACITY ||
      arena_used + len > AUDIO_BUF_CAPACITY ||
      (tail + 1) % MAX_CHUNKS == head) {
    st.cap_drops++;
    IRQ_Restore(lvl);
    return -1;
  }
  u32 n1 = AUDIO_BUF_CAPACITY - wr_pos;
  if (n1 > len) n1 = len;
  memcpy(arena + wr_pos, pcm, n1);
  if (len > n1) memcpy(arena, pcm + n1, len - n1);
  chunk_t *c = &chunks[tail];
  c->off = wr_pos; c->len = len; c->consumed = 0;
  c->frames = len / (2 * ch);
  c->start_us = local_start_us; c->server_ts = server_ts; c->ch = (u8)ch;
  wr_pos = (wr_pos + len) % AUDIO_BUF_CAPACITY;
  arena_used += len;
  acct_used += len + 13;
  tail = (tail + 1) % MAX_CHUNKS;
  IRQ_Restore(lvl);
  return 0;
}

void audio_set_gain(int volume, int muted) {
  if (muted || volume <= 0) { gain_target = 0; return; }
  if (volume > 100) volume = 100;
  gain_target = (s32)(65536.0 * pow(volume / 100.0, 1.5));
}

void audio_get_stats(audio_stats_t *s) {
  u32 lvl = IRQ_Disable();
  s->played_chunks   = st.played_chunks;
  s->late_chunks     = st.late_chunks;
  s->late_frames     = st.late_frames;
  s->gap_frames      = st.gap_frames;
  s->underrun_frames = st.underrun_frames;
  s->cap_drops       = st.cap_drops;
  s->queued_bytes    = acct_used;
  s->queued_chunks   = (tail + MAX_CHUNKS - head) % MAX_CHUNKS;
  IRQ_Restore(lvl);
}