/* log.c */
#include "log.h"
#include <stdarg.h>
#include <irq.h>

#define RING_SZ 8192
#define LINE_MAX 256
#define ROTATE_BYTES (256 * 1024)

static FILE *lf;
static u32 written;
static char ring[RING_SZ];
static volatile u32 r_head, r_tail;
static volatile u32 lost_lines;
static mutex_t log_mu;
static int mu_ready;

void log_open(void) {
  r_head = r_tail = 0; lost_lines = 0; written = 0;
  LWP_MutexInit(&log_mu, false);
  mu_ready = 1;
  lf = fopen(LOG_PATH, "a");
  if (lf) { fseek(lf, 0, SEEK_END); written = (u32)ftell(lf); }
  log_printf("=== Sendspin Wii start ===");
}

void log_close(void) {
  log_pump();
  log_printf("=== Sendspin Wii exit ===");
  if (lf) { fflush(lf); fclose(lf); lf = NULL; }
  if (mu_ready) { LWP_MutexDestroy(log_mu); mu_ready = 0; }
}

static void rotate(void) {
  if (!lf) return;
  fclose(lf); lf = NULL;
  remove(LOG_PATH1);
  rename(LOG_PATH, LOG_PATH1);
  lf = fopen(LOG_PATH, "w");
  written = 0;
}

/* must be called with log_mu held (or from main only) */
static void write_line(const char *s, u32 n) {
  if (!lf) return;
  if (written > ROTATE_BYTES) rotate();
  if (!lf) return;
  fwrite(s, 1, n, lf);
  written += n;
}

static u32 stamp(char *buf, u32 cap) {
  s64 us = now_us();
  return (u32)snprintf(buf, cap, "[%5lld.%03lld] ",
                       (long long)(us / 1000000), (long long)((us / 1000) % 1000));
}

void log_printf(const char *fmt, ...) {
  char line[LINE_MAX];
  u32 n = stamp(line, sizeof line);
  va_list ap; va_start(ap, fmt);
  n += (u32)vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
  va_end(ap);
  if (n > sizeof line - 1) n = sizeof line - 1;
  line[n++] = '\n';
  if (!mu_ready) return;
  LWP_MutexLock(log_mu);
  write_line(line, n);
  LWP_MutexUnlock(log_mu);
}

void log_irq(const char *fmt, ...) {
  char line[LINE_MAX];
  u32 n = stamp(line, sizeof line);
  va_list ap; va_start(ap, fmt);
  n += (u32)vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
  va_end(ap);
  if (n > sizeof line - 1) n = sizeof line - 1;
  line[n++] = '\n';

  u32 lvl = IRQ_Disable();
  u32 next = (r_head + 1) % RING_SZ;
  if (next == r_tail) { lost_lines++; IRQ_Restore(lvl); return; }
  for (u32 i = 0; i < n; i++) {
    ring[r_head] = line[i];
    r_head = (r_head + 1) % RING_SZ;
    if (r_head == r_tail) { r_head = next; lost_lines++; break; }
  }
  IRQ_Restore(lvl);
}

void log_pump(void) {
  char out[LINE_MAX];
  u32 n = 0;
  for (;;) {
    u32 lvl = IRQ_Disable();
    if (r_tail == r_head) { IRQ_Restore(lvl); break; }
    char c = ring[r_tail];
    r_tail = (r_tail + 1) % RING_SZ;
    IRQ_Restore(lvl);
    if (c == '\n' || n >= sizeof out - 1) {
      out[n++] = '\n';
      if (mu_ready) { LWP_MutexLock(log_mu); write_line(out, n); LWP_MutexUnlock(log_mu); }
      n = 0;
      if (c != '\n') { /* overlong line: drop remainder */ }
    } else out[n++] = c;
  }
  u32 lost = lost_lines;
  if (lost) { lost_lines = 0; log_printf("log: %lu IRQ lines lost (ring full)", (unsigned long)lost); }
  if (lf) fflush(lf);
}

void log_flush(void) { log_pump(); }