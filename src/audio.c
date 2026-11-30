#include "audio.h"
#include "log.h"
#include <ogc/audio.h>
#include <cache.h>
#include <irq.h>
#include <math.h>

#define MAX_CHUNKS   1024
#define DMA_BYTES    384            /* 96 stereo s16 frames = 2 ms @ 48 kHz */
#define DMA_FRAMES   (DMA_BYTES / 4)
#define FRAME_NS_NUM 125000         /* ns per frame = 125000/6, exact at 48 kHz */
#define FRAME_NS_DEN 6
#define RESYNC_SNAP_US 250000
#define STARVE_REANCHOR 24000       /* 500 ms of empty queue -> re-anchor */

typedef struct {
    u32 off, len, consumed, frames;
    s64 start_us, server_ts;
    u8 ch;
} chunk_t;

/* Static at the maximum; buf_cap is the runtime ceiling inside it. */
static u8 arena[AUDIO_BUF_MAX_BYTES] ATTRIBUTE_ALIGN(32);
static chunk_t chunks[MAX_CHUNKS];

static volatile u32 buf_cap = (u32)AUDIO_BUF_DEFAULT_MS * 192u;
static volatile int buf_ms  = AUDIO_BUF_DEFAULT_MS;

static volatile u32 head, tail, wr_pos, arena_used, acct_used;
static volatile int active, anchored;
static volatile s64 base_ns;
static volatile u64 samples;
static volatile s32 gain_cur = 65536, gain_target = 65536;
static volatile audio_stats_t st;
static volatile s64 latency_ns = (s64)AUDIO_LATENCY_DEFAULT_US * 1000;
static volatile u32 dma_ctr;

static u8 dma_buf[2][DMA_BYTES] ATTRIBUTE_ALIGN(32);
static volatile u32 dma_idx;

/* 48 kHz * 2 ch * 2 B = 192 B/ms. Worst case (stereo) sizing. */
u32 audio_bytes_for_ms(int ms) {
    if (ms < 0) ms = 0;
    return (u32)ms * 192u;
}

static inline s16 rd16(u32 o) {
    u32 cap = buf_cap;
    u8 a = arena[o];
    u8 b = arena[o + 1 < cap ? o + 1 : 0];
    return (s16)((u16)a | ((u16)b << 8));   /* Sendspin PCM is little-endian */
}

static void pop_head(int counted) {
    arena_used -= chunks[head].len;
    acct_used  -= chunks[head].len + 13;
    head = (head + 1) % MAX_CHUNKS;
    if (counted) st.played_chunks++;
}

static void fill_block(u8 *out) {
    static s16 last_l, last_r;
    static u32 gap_run, starve_run;
    dma_ctr++;
    if (!active) { memset(out, 0, DMA_BYTES); return; }

    /* Anchor the timeline to the first chunk we received. */
    if (!anchored) {
        if (head == tail) { memset(out, 0, DMA_BYTES); return; }
        s64 target = chunks[head].start_us * 1000;
        s64 now = now_ns();
        if (target < now + latency_ns) target = now + latency_ns;
        base_ns = target - latency_ns;
        samples = 0;
        anchored = 1;
        starve_run = 0;
        st.snap_events++;
        st.first_target_us = target / 1000;
        log_event(LEV_ANCHOR, target / 1000, now / 1000, (s32)acct_used);
    }

    /* HOLD: do not advance the playhead until wall-clock reaches the timeline
       start. Without this the playhead runs ahead of real time by the first
       chunk's lead, so every later chunk arrives "late" and gets dropped. */
    if (now_ns() < base_ns) { memset(out, 0, DMA_BYTES); return; }

    const u32 cap = buf_cap;

    for (u32 i = 0; i < DMA_FRAMES; i++) {
        s64 t = base_ns + (s64)(samples * FRAME_NS_NUM / FRAME_NS_DEN);
        s16 l = 0, r = 0;
        int have = 0;

        while (head != tail) {
            chunk_t *c = &chunks[head];
            s64 start = c->start_us * 1000;
            s64 next  = start + (s64)c->consumed * FRAME_NS_NUM / FRAME_NS_DEN;
            s64 end   = start + (s64)c->frames   * FRAME_NS_NUM / FRAME_NS_DEN;

            if (t >= end) {
                u32 left = c->frames - c->consumed;
                if (left > 0) {
                    st.late_chunks++; st.late_frames += left;
                    if (st.late_chunks <= 5 || st.late_chunks % 200 == 0)
                        log_event(LEV_LATE, st.late_chunks, left, (s32)((t - end) / 1000000));
                }
                pop_head(left == 0);
                continue;
            }
            if (t < next) break;                    /* early: pad */
            if (t > next) {
                u32 skip = (u32)(((t - next) * FRAME_NS_DEN) / FRAME_NS_NUM);
                if (skip > c->frames - c->consumed) skip = c->frames - c->consumed;
                if (skip) {
                    c->consumed += skip;
                    st.late_frames += skip; st.resync_frames += skip;
                }
            }

            u32 fo = (c->off + c->consumed * 2 * c->ch) % cap;
            l = rd16(fo);
            r = (c->ch == 2) ? rd16((fo + 2) % cap) : l;
            c->consumed++;
            if (c->consumed == c->frames) pop_head(1);
            have = 1;
            break;
        }

        if (!have) {
            gap_run++;
            if (head == tail) { st.underrun_frames++; starve_run++; }
            else { st.gap_frames++; starve_run = 0; }
            if (gap_run == 480 && head == tail)
                log_event(LEV_STARVE, st.underrun_frames, st.gap_frames, 0);
            if (gap_run <= 4) { l = last_l; r = last_r; } else { l = 0; r = 0; }
        } else { gap_run = 0; starve_run = 0; }

        if (gain_cur < gain_target) {
            gain_cur += 683;
            if (gain_cur > gain_target) gain_cur = gain_target;
        } else if (gain_cur > gain_target) {
            gain_cur -= 683;
            if (gain_cur < gain_target) gain_cur = gain_target;
        }
        l = (s16)(((s32)l * gain_cur) >> 16);
        r = (s16)(((s32)r * gain_cur) >> 16);
        last_l = l; last_r = r;

        u32 o = i * 4;
        out[o]   = (u8)((u16)l >> 8); out[o+1] = (u8)l;
        out[o+2] = (u8)((u16)r >> 8); out[o+3] = (u8)r;
        samples++;
    }

    /* Self-heal: half a second of empty queue means the timeline is wrong.
       Drop the anchor; the next chunk re-anchors it properly and waits. */
    if (starve_run > STARVE_REANCHOR) {
        starve_run = 0;
        anchored = 0;
        log_event(LEV_STARVE, st.underrun_frames, st.gap_frames, 1);
    }

    st.timeline_us = (base_ns + (s64)(samples * FRAME_NS_NUM / FRAME_NS_DEN)) / 1000;
    st.head_start_us = (head != tail) ? chunks[head].start_us : 0;
}

static void ai_dma_cb(void) {
    dma_idx ^= 1;
    u8 *b = dma_buf[dma_idx];
    fill_block(b);
    DCFlushRange(b, DMA_BYTES);
    AUDIO_InitDMA((u32)b, DMA_BYTES);
}

void audio_init(void) {
    AUDIO_Init(NULL);
    AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
    AUDIO_RegisterDMACallback(ai_dma_cb);
    memset(dma_buf, 0, sizeof dma_buf);
    DCFlushRange(dma_buf, sizeof dma_buf);
    dma_idx = 0;
    AUDIO_InitDMA((u32)dma_buf[0], DMA_BYTES);
    AUDIO_StartDMA();
    log_printf("audio: raw AI DMA started (48 kHz, %d-byte blocks), buffer %d ms / %lu B of %d B",
               DMA_BYTES, buf_ms, (unsigned long)buf_cap, AUDIO_BUF_MAX_BYTES);
}

void audio_shutdown(void) {
    AUDIO_StopDMA();
    AUDIO_RegisterDMACallback(NULL);
}

void audio_set_latency_us(int us) {
    if (us < 0) us = 0;
    if (us > AUDIO_LATENCY_MAX_US) us = AUDIO_LATENCY_MAX_US;
    u32 lvl = IRQ_Disable();
    latency_ns = (s64)us * 1000;
    anchored = 0;
    IRQ_Restore(lvl);
    log_printf("audio: hardware latency set to %d us (re-anchor)", us);
}

int audio_get_latency_us(void) {
    u32 lvl = IRQ_Disable();
    int us = (int)(latency_ns / 1000);
    IRQ_Restore(lvl);
    return us;
}

int audio_get_buffer_ms(void) {
    u32 lvl = IRQ_Disable();
    int ms = buf_ms;
    IRQ_Restore(lvl);
    return ms;
}

u32 audio_capacity_bytes(void) {
    u32 lvl = IRQ_Disable();
    u32 c = buf_cap;
    IRQ_Restore(lvl);
    return c;
}

/* The ring's wrap point moves, so queued chunks cannot survive this: clear
 * and re-anchor, exactly like a latency change. Called from the main thread
 * (menu) and once at boot. */
void audio_set_buffer_ms(int ms) {
    if (ms < AUDIO_BUF_MIN_MS) ms = AUDIO_BUF_MIN_MS;
    if (ms > AUDIO_BUF_MAX_MS) ms = AUDIO_BUF_MAX_MS;
    u32 cap = audio_bytes_for_ms(ms);
    if (cap > AUDIO_BUF_MAX_BYTES) cap = AUDIO_BUF_MAX_BYTES;

    u32 lvl = IRQ_Disable();
    if (ms == buf_ms && cap == buf_cap) { IRQ_Restore(lvl); return; }
    head = tail = wr_pos = arena_used = acct_used = 0;
    samples = 0; anchored = 0;
    base_ns = now_ns();
    buf_ms = ms;
    buf_cap = cap;
    IRQ_Restore(lvl);

    log_printf("audio: buffer set to %d ms (%lu B, queue cleared + re-anchor)",
               ms, (unsigned long)cap);
    log_printf("audio: buffer_capacity is advertised at connect - reconnect for full effect");
}

void audio_shift_targets(s64 delta_us) {
    if (delta_us == 0) return;
    u32 lvl = IRQ_Disable();
    u32 n = 0;
    for (u32 i = head; i != tail; i = (i + 1) % MAX_CHUNKS) {
        chunks[i].start_us += delta_us;
        n++;
    }
    int snap = (delta_us > RESYNC_SNAP_US || delta_us < -RESYNC_SNAP_US);
    if (snap) anchored = 0;
    IRQ_Restore(lvl);
    log_printf("audio: shifted %lu queued chunks by %lld us%s",
               (unsigned long)n, (long long)delta_us, snap ? " (snap)" : "");
}

static void reset_queue_locked(void) {
    head = tail = wr_pos = arena_used = acct_used = 0;
    samples = 0; anchored = 0;
    base_ns = now_ns();
}

void audio_begin(int channels) {
    u32 lvl = IRQ_Disable();
    reset_queue_locked();
    active = 1;
    IRQ_Restore(lvl);
    log_printf("audio: begin (%s), queue cleared, buffer %d ms",
               channels == 1 ? "mono" : "stereo", buf_ms);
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
    log_printf("audio: clear (%s)", has_from ? "from_timestamp" : "full");
}

int audio_enqueue(s64 local_start_us, s64 server_ts, const u8 *pcm, u32 len, int ch) {
    if (len == 0 || len % (2 * ch)) return -3;
    u32 lvl = IRQ_Disable();
    const u32 cap = buf_cap;
    if (acct_used + len + 13 > cap ||
        arena_used + len > cap ||
        (tail + 1) % MAX_CHUNKS == head) {
        st.cap_drops++;
        IRQ_Restore(lvl);
        return -1;
    }
    u32 n1 = cap - wr_pos;
    if (n1 > len) n1 = len;
    memcpy(arena + wr_pos, pcm, n1);
    if (len > n1) memcpy(arena, pcm + n1, len - n1);

    chunk_t *c = &chunks[tail];
    c->off = wr_pos; c->len = len; c->consumed = 0;
    c->frames = len / (2 * ch);
    c->start_us = local_start_us; c->server_ts = server_ts; c->ch = (u8)ch;
    wr_pos = (wr_pos + len) % cap;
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

u32 audio_dma_count(void) { return dma_ctr; }

void audio_get_stats(audio_stats_t *s) {
    u32 lvl = IRQ_Disable();
    s->played_chunks   = st.played_chunks;
    s->late_chunks     = st.late_chunks;
    s->late_frames     = st.late_frames;
    s->gap_frames      = st.gap_frames;
    s->underrun_frames = st.underrun_frames;
    s->cap_drops       = st.cap_drops;
    s->dma_calls       = dma_ctr;
    s->snap_events     = st.snap_events;
    s->resync_frames   = st.resync_frames;
    s->first_target_us = st.first_target_us;
    s->timeline_us     = st.timeline_us;
    s->head_start_us   = st.head_start_us;
    s->latency_us      = (s32)(latency_ns / 1000);
    s->queued_bytes    = acct_used;
    s->queued_chunks   = (tail + MAX_CHUNKS - head) % MAX_CHUNKS;
    s->capacity_bytes  = buf_cap;
    s->buffer_ms       = buf_ms;
    IRQ_Restore(lvl);
}