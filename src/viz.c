#include "viz.h"

#include <mutex.h>

#include "log.h"

typedef struct {
  u8 type;
  s64 t_us;
  u16 n, amp, hz;
  u16 bins[VIZ_MAX_BINS];
} vframe_t;

static vframe_t ring[VIZ_RING];
static u32 r_head, r_tail;
static mutex_t viz_mu;
static int mu_ok;

static int active, n_bins = VIZ_DEF_BINS, rate_max = VIZ_RATE_MAX, downbeats;
static u16 cur_bins[VIZ_MAX_BINS], cur_peak[VIZ_MAX_BINS];
static u16 cur_loud, cur_hz, cur_amp;
static s64 beat_us = -1, peak_us = -1, last_tick;
static s64 spec_ts = -1; /* newest spectrum stamp applied */
static s64 beat_flash_us =
    -1; /* visible flash anchor (stale beats re-anchor) */
static u8 beat_down, peak_str;
static u32 rx, dropped, late;

/* Process-wide, NOT reset by viz_reset(), so the UI and the heartbeat can
 * diff them across reconnects without underflow. */
static u32 beat_total, beat_rx, beat_lost;

#define BEAT_FLASH_US 180000
#define PEAK_FLASH_US 120000
#define PEAK_FALL_US 700000

static u16 be16(const u8* p) { return (u16)(((u16)p[0] << 8) | p[1]); }

/* Caller holds viz_mu. Every ring flush is a place a queued beat can vanish;
 * count them so a miss can be attributed instead of guessed at. */
static void flush_count_beats(void) {
  for (u32 i = r_tail; i != r_head; i = (i + 1) % VIZ_RING)
    if (ring[i].type == VIZ_T_BEAT) beat_lost++;
}

void viz_init(void) {
  if (!mu_ok) {
    LWP_MutexInit(&viz_mu, false);
    mu_ok = 1;
  }
  viz_reset();
}

void viz_reset(void) {
  if (!mu_ok) return;
  LWP_MutexLock(viz_mu);
  flush_count_beats();
  r_head = r_tail = 0;
  active = 0;
  n_bins = VIZ_DEF_BINS;
  rate_max = VIZ_RATE_MAX;
  downbeats = 0;
  memset(cur_bins, 0, sizeof cur_bins);
  memset(cur_peak, 0, sizeof cur_peak);
  cur_loud = cur_hz = cur_amp = 0;
  beat_us = peak_us = -1;
  last_tick = 0;
  spec_ts = beat_flash_us = -1;
  beat_down = peak_str = 0;
  rx = dropped = late = 0;
  LWP_MutexUnlock(viz_mu);
}

void viz_stream_start(int nb, int rm, int has_spectrum, int td) {
  if (nb < 1) nb = 1;
  if (nb > VIZ_MAX_BINS) nb = VIZ_MAX_BINS;
  if (rm < 1) rm = 1;
  LWP_MutexLock(viz_mu);
  /* Music Assistant re-announces the SAME stream two or three times per
   * track. Flushing on each one discarded whatever was in flight, beats
   * included, with no counter. Only a real parameter change resets. */
  if (active && n_bins == nb && rate_max == rm && downbeats == td) {
    LWP_MutexUnlock(viz_mu);
    return;
  }
  flush_count_beats();
  r_head = r_tail = 0;
  memset(cur_bins, 0, sizeof cur_bins);
  memset(cur_peak, 0, sizeof cur_peak);
  spec_ts = -1;
  n_bins = nb;
  rate_max = rm;
  downbeats = td;
  active = 1; /* stream open even if only events requested */
  LWP_MutexUnlock(viz_mu);
  log_printf("viz: stream start bins=%d rate=%d spectrum=%d downbeats=%d", nb,
             rm, has_spectrum, td);
}

void viz_stream_end(void) {
  LWP_MutexLock(viz_mu);
  flush_count_beats();
  active = 0;
  r_head = r_tail = 0;
  memset(cur_bins, 0, sizeof cur_bins);
  memset(cur_peak, 0, sizeof cur_peak);
  cur_loud = cur_hz = cur_amp = 0;
  spec_ts = -1;
  LWP_MutexUnlock(viz_mu);
  log_printf("viz: stream end");
}

void viz_clear(void) {
  LWP_MutexLock(viz_mu);
  flush_count_beats();
  r_head = r_tail = 0;
  memset(cur_bins, 0, sizeof cur_bins);
  memset(cur_peak, 0, sizeof cur_peak);
  spec_ts = -1;
  LWP_MutexUnlock(viz_mu);
  log_printf("viz: cleared");
}

int viz_is_active(void) {
  LWP_MutexLock(viz_mu);
  int a = active;
  LWP_MutexUnlock(viz_mu);
  return a;
}

void viz_push(int type, s64 local_us, const u8* d, u32 len) {
  vframe_t f;
  memset(&f, 0, sizeof f);
  f.type = (u8)type;
  f.t_us = local_us;

  switch (type) {
    case VIZ_T_LOUDNESS:
      if (len < 2) return;
      f.amp = be16(d);
      break;
    case VIZ_T_BEAT:
      /* A beat with no payload is still a beat (just not a downbeat). */
      f.amp = (len >= 1) ? d[0] : 0;
      break;
    case VIZ_T_FPEAK:
      if (len < 4) return;
      f.hz = be16(d);
      f.amp = be16(d + 2);
      break;
    case VIZ_T_SPECTRUM: {
      if (len < 2) return;
      u32 n = len / 2;
      if (n > VIZ_MAX_BINS) n = VIZ_MAX_BINS;
      f.n = (u16)n;
      for (u32 i = 0; i < n; i++) f.bins[i] = be16(d + 2 * i);
      break;
    }
    case VIZ_T_PEAK:
      if (len < 1) return;
      f.amp = d[0];
      break;
    default:
      return;
  }

  LWP_MutexLock(viz_mu);
  if (type == VIZ_T_BEAT) beat_rx++;
  if (!active) {
    dropped++;
    if (type == VIZ_T_BEAT) beat_lost++;
    LWP_MutexUnlock(viz_mu);
    return;
  }
  /* Only throw away frames older than the slack. Anything more recent keeps
   * its real timestamp and is applied immediately by viz_tick(). */
  if (local_us < now_us() - VIZ_LATE_SLACK_US) {
    late++;
    if (type == VIZ_T_BEAT) beat_lost++;
    LWP_MutexUnlock(viz_mu);
    return;
  }
  u32 next = (r_head + 1) % VIZ_RING;
  if (next == r_tail) {
    dropped++;
    if (type == VIZ_T_BEAT) beat_lost++;
    LWP_MutexUnlock(viz_mu);
    return;
  }
  ring[r_head] = f;
  r_head = next;
  rx++;
  LWP_MutexUnlock(viz_mu);
}

void viz_tick(viz_view_t* o) {
  s64 now = now_us();
  if (!mu_ok) {
    memset(o, 0, sizeof *o);
    return;
  }

  s64 late_beat_age = -1;
  u32 beat_rx_snap = 0, beat_applied_snap = 0;

  LWP_MutexLock(viz_mu);
  /* Apply EVERY due frame and keep only the future ones. Breaking at the
   * first future frame parked due beats behind slightly-future spectrum or
   * loudness frames - invisible in the bars, a missed one-shot beat event.
   * In-place compaction: w <= i always, so an unread entry is never
   * overwritten, and no scratch buffer is needed. */
  u32 w = r_tail, i = r_tail;
  while (i != r_head) {
    vframe_t* f = &ring[i];
    if (f->t_us > now) {
      if (w != i) ring[w] = *f;
      w = (w + 1) % VIZ_RING;
      i = (i + 1) % VIZ_RING;
      continue;
    }
    switch (f->type) {
      case VIZ_T_SPECTRUM: {
        if (f->t_us >= spec_ts) { /* newest by stamp, not by arrival */
          spec_ts = f->t_us;
          int n = f->n;
          if (n > VIZ_MAX_BINS) n = VIZ_MAX_BINS;
          n_bins = n;
          for (int j = 0; j < n; j++) {
            cur_bins[j] = f->bins[j];
            if (f->bins[j] > cur_peak[j]) cur_peak[j] = f->bins[j];
          }
          for (int j = n; j < VIZ_MAX_BINS; j++) {
            cur_bins[j] = 0;
            cur_peak[j] = 0;
          }
        }
        break;
      }
      case VIZ_T_LOUDNESS:
        cur_loud = f->amp;
        break;
      case VIZ_T_FPEAK:
        cur_hz = f->hz;
        cur_amp = f->amp;
        break;
      case VIZ_T_BEAT: {
        beat_total++;
        if (f->t_us >= beat_us) {
          beat_us = f->t_us;
          beat_down = (u8)(f->amp & 1);
          s64 age = now - f->t_us;
          /* Same rule as the slot LED: a beat delivered past half the flash
           * window would be applied already faded. Keep the true stamp for
           * the LED's grid, re-anchor only the visible flash. */
          beat_flash_us = (age > BEAT_FLASH_US / 2) ? now : f->t_us;
          if (age > 100000) late_beat_age = age;
        }
        break;
      }
      case VIZ_T_PEAK:
        if (f->t_us >= peak_us) {
          peak_us = f->t_us;
          peak_str = (u8)(f->amp & 0xFF);
        }
        break;
    }
    i = (i + 1) % VIZ_RING;
  }
  r_head = w;

  s64 dt = last_tick ? (now - last_tick) : 0;
  last_tick = now;
  if (dt < 0) dt = 0;
  if (dt > 200000) dt = 200000;
  u32 fall = (u32)((65535LL * dt) / PEAK_FALL_US);
  for (int j = 0; j < VIZ_MAX_BINS; j++) {
    cur_peak[j] = (cur_peak[j] > fall) ? (u16)(cur_peak[j] - fall) : 0;
    if (cur_peak[j] < cur_bins[j]) cur_peak[j] = cur_bins[j];
  }

  o->active = active;
  o->n_bins = n_bins;
  o->rate_max = rate_max;
  o->tracks_downbeats = downbeats;
  memcpy(o->bins, cur_bins, sizeof cur_bins);
  memcpy(o->peak, cur_peak, sizeof cur_peak);
  o->loudness = cur_loud;
  o->f_hz = cur_hz;
  o->f_amp = cur_amp;
  o->beat = 0;
  o->downbeat = 0;
  if (beat_flash_us >= 0) {
    s64 age = now - beat_flash_us;
    if (age >= 0 && age < BEAT_FLASH_US) {
      o->beat = (u8)(255 - (age * 255) / BEAT_FLASH_US);
      o->downbeat = beat_down;
    }
  }
  o->peak_flash = 0;
  if (peak_us >= 0) {
    s64 age = now - peak_us;
    if (age >= 0 && age < PEAK_FLASH_US)
      o->peak_flash = (u8)((peak_str * (PEAK_FLASH_US - age)) / PEAK_FLASH_US);
  }
  o->beat_count = beat_total;
  o->beat_rx = beat_rx;
  o->beat_lost = beat_lost;
  o->beat_ts_us = beat_us;
  o->rx = rx;
  o->dropped = dropped;
  o->late = late;
  if (late_beat_age >= 0) {
    beat_rx_snap = beat_rx;
    beat_applied_snap = beat_total;
  }
  LWP_MutexUnlock(viz_mu);

  /* Outside the mutex: never do SD I/O while the net thread may want viz_mu. */
  if (late_beat_age >= 0) {
    static s64 next_beat_log_us;
    if (now >= next_beat_log_us) {
      next_beat_log_us = now + 5000000;
      log_printf("viz: beat applied %lld ms late (rx=%lu applied=%lu)",
                 (long long)(late_beat_age / 1000), (unsigned long)beat_rx_snap,
                 (unsigned long)beat_applied_snap);
    }
  }
}