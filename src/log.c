#include "log.h"
#include <stdarg.h>
#include <irq.h>

#define LINE_MAX     256
#define ROTATE_BYTES (256 * 1024)
#define EVT_RING     64

typedef struct { u8 code; s64 x, y; s32 z; } evt_t;

static FILE *lf;
static u32 written;
static char filebuf[4096];              /* pre-allocated: fwrite never mallocs */
static mutex_t log_mu;
static int mu_ready;

static evt_t evts[EVT_RING];
static volatile u32 ev_head, ev_tail, ev_lost;

/* ---- callers must hold log_mu ---- */
static void rotate_locked(void) {
  if (!lf) return;
  fclose(lf); lf = NULL;
  remove(LOG_PATH1);
  rename(LOG_PATH, LOG_PATH1);
  lf = fopen(LOG_PATH, "w");
  if (lf) setvbuf(lf, filebuf, _IOFBF, sizeof filebuf);
  written = 0;
}

static void write_locked(const char *s, u32 n) {
  if (!lf) return;
  if (written > ROTATE_BYTES) rotate_locked();
  if (!lf) return;
  fwrite(s, 1, n, lf);
  written += n;
}

void log_open(void) {
  ev_head = ev_tail = ev_lost = 0;
  written = 0;
  LWP_MutexInit(&log_mu, false);
  mu_ready = 1;
  lf = fopen(LOG_PATH, "a");
  if (lf) {
    setvbuf(lf, filebuf, _IOFBF, sizeof filebuf);
    fseek(lf, 0, SEEK_END);
    long p = ftell(lf);
    written = p > 0 ? (u32)p : 0;
  }
  log_printf("=== Sendspin Wii start ===");
}

void log_close(void) {
  log_pump();
  log_printf("=== Sendspin Wii exit ===");
  if (mu_ready) LWP_MutexLock(log_mu);
  if (lf) { fflush(lf); fclose(lf); lf = NULL; }
  if (mu_ready) LWP_MutexUnlock(log_mu);
  if (mu_ready) { LWP_MutexDestroy(log_mu); mu_ready = 0; }
}

static u32 stamp(char *buf, u32 cap) {
  s64 us = now_us();
  return (u32)snprintf(buf, cap, "[%5lld.%03lld] ",
                       (long long)(us / 1000000), (long long)((us / 1000) % 1000));
}

void log_printf(const char *fmt, ...) {
  if (!mu_ready) return;
  char line[LINE_MAX];
  u32 n = stamp(line, sizeof line);
  va_list ap; va_start(ap, fmt);
  n += (u32)vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
  va_end(ap);
  if (n > sizeof line - 1) n = sizeof line - 1;
  line[n++] = '\n';
  LWP_MutexLock(log_mu);
  write_locked(line, n);
  LWP_MutexUnlock(log_mu);
}

/* IRQ context: integer math + ring store only. No stdio, no malloc, no SD. */
void log_event(u8 code, s64 x, s64 y, s32 z) {
  u32 lvl = IRQ_Disable();
  u32 next = (ev_head + 1) % EVT_RING;
  if (next == ev_tail) {
    ev_lost++;
  } else {
    evts[ev_head].code = code;
    evts[ev_head].x = x;
    evts[ev_head].y = y;
    evts[ev_head].z = z;
    ev_head = next;
  }
  IRQ_Restore(lvl);
}

void log_pump(void) {
  if (!mu_ready) return;
  for (;;) {
    evt_t e;
    u32 lvl = IRQ_Disable();
    if (ev_tail == ev_head) { IRQ_Restore(lvl); break; }
    e = evts[ev_tail];
    ev_tail = (ev_tail + 1) % EVT_RING;
    IRQ_Restore(lvl);

    switch (e.code) {
    case LEV_ANCHOR:
      log_printf("audio: anchor target=%lld us now=%lld us lead=%lld ms q=%d B",
                 (long long)e.x, (long long)e.y,
                 (long long)((e.x - e.y) / 1000), (int)e.z);
      break;
    case LEV_LATE:
      log_printf("audio: late chunk #%lld skipped %lld frames (%d ms)",
                 (long long)e.x, (long long)e.y, (int)e.z);
      break;
    case LEV_STARVE:
      log_printf("audio: starvation 10ms (underrun=%lld gap=%lld)",
                 (long long)e.x, (long long)e.y);
      break;
    default:
      log_printf("audio: event %u", (unsigned)e.code);
      break;
    }
  }
  u32 lost = ev_lost;
  if (lost) { ev_lost = 0; log_printf("log: %lu IRQ events lost", (unsigned long)lost); }

  LWP_MutexLock(log_mu);
  if (lf) fflush(lf);            /* now under the mutex (was a race with rotate) */
  LWP_MutexUnlock(log_mu);
}

void log_flush(void) { log_pump(); }