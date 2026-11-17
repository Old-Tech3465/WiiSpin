#include "common.h"
#include "sendspin.h"
#include "audio.h"
#include "crypto.h"
#include "identity.h"
#include "log.h"
#include <console.h>
#include <fat.h>
#include <ogc/if_config.h>
#include <wiiuse/wpad.h>
#include <unistd.h>
#include <stdarg.h>

#define NET_STACK_SZ (128 * 1024)
#define STACK_FILL   0x5A

static void *xfb;
static GXRModeObj *rmode;
static sendspin_t ss;
static identity_t id;
static lwp_t net_tid;
static u8 net_stack[NET_STACK_SZ] ATTRIBUTE_ALIGN(32);
static char ip_str[16];

typedef struct {
  char url[256]; char name[64];
  int allow_unpaired, auto_reconnect;
  int latency_us;
} config_t;
static config_t cfg = { "ws://10.0.0.100:8927/sendspin", "Wii Player", 1, 1,
                        AUDIO_LATENCY_DEFAULT_US };
#define CFG_PATH "sd:/apps/sendspin-wii/config.txt"

static void save_config(void) {
  FILE *f = fopen(CFG_PATH, "w");
  if (!f) { log_printf("config: could not write %s", CFG_PATH); return; }
  fprintf(f, "# Sendspin Wii player configuration\n"
             "# latency_us = Wii DAC/DMA compensation (0 = let MA's delay be the total)\n"
             "server_url=%s\nplayer_name=%s\nallow_unpaired=%d\nauto_reconnect=%d\nlatency_us=%d\n",
             cfg.url, cfg.name, cfg.allow_unpaired, cfg.auto_reconnect, cfg.latency_us);
  fclose(f);
}

static void load_config(void) {
  FILE *f = fopen(CFG_PATH, "r");
  if (!f) { save_config(); return; }
  char line[512];
  while (fgets(line, sizeof line, f)) {
    char *eq = strchr(line, '=');
    if (!eq || line[0] == '#') continue;
    *eq = 0;
    char *k = line, *v = eq + 1;
    v[strcspn(v, "\r\n")] = 0;
    if (!strcmp(k, "server_url")) snprintf(cfg.url, sizeof cfg.url, "%s", v);
    else if (!strcmp(k, "player_name")) snprintf(cfg.name, sizeof cfg.name, "%s", v);
    else if (!strcmp(k, "allow_unpaired")) cfg.allow_unpaired = atoi(v);
    else if (!strcmp(k, "auto_reconnect")) cfg.auto_reconnect = atoi(v);
    else if (!strcmp(k, "latency_us")) cfg.latency_us = atoi(v);
  }
  fclose(f);
  if (cfg.latency_us < 0) cfg.latency_us = 0;
  if (cfg.latency_us > AUDIO_LATENCY_MAX_US) cfg.latency_us = AUDIO_LATENCY_MAX_US;
}

static void row(int r, const char *fmt, ...) {
  char buf[160];
  va_list ap; va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  printf("\x1b[%d;0H%-79.79s", r, buf);
}

static u32 stack_free_bytes(void) {
  u32 i = 0;
  while (i < NET_STACK_SZ && net_stack[i] == STACK_FILL) i++;
  return i;
}

static void start_session(void) {
  snprintf(ss.url, sizeof ss.url, "%s", cfg.url);
  snprintf(ss.name, sizeof ss.name, "%s", cfg.name);
  ss.allow_unpaired = cfg.allow_unpaired;
  ss.id = &id;
  ss.volume = id.volume; ss.muted = id.muted; ss.output_delay_ms = id.output_delay_ms;
  ss.stop_req = 0; ss.thread_done = 0;
  ss.cmd_volume = ss.cmd_mute = ss.cmd_delay = -1;
  snprintf(ss.status, sizeof ss.status, "Connecting...");
  audio_set_gain(ss.volume, ss.muted);
  memset(net_stack, STACK_FILL, NET_STACK_SZ);
  log_printf("net thread start, stack %d KB", NET_STACK_SZ / 1024);
  LWP_CreateThread(&net_tid, sendspin_thread, &ss, net_stack, NET_STACK_SZ, 65);
}

static s64 backoff_us(int attempts) {
  int e = attempts > 6 ? 6 : attempts;
  s64 ms = 1000LL << e;
  if (ms > 60000) ms = 60000;
  return (ms + (gettick() % 500)) * 1000;
}

int main(void) {
  VIDEO_Init();
  WPAD_Init();
  rmode = VIDEO_GetPreferredMode(NULL);
  xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
  CON_Init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
  VIDEO_Configure(rmode);
  VIDEO_SetNextFramebuffer(xfb);
  VIDEO_SetBlack(FALSE);
  VIDEO_Flush();
  VIDEO_WaitVSync();
  if (rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();

  printf("\x1b[2J");
  row(1, "Sendspin Wii Player 1.3  (live delay control)");
  row(2, "Initializing...");

  if (!fatInitDefault()) {
    row(2, "FAT init failed - insert SD card. HOME to exit.");
    for (;;) { VIDEO_WaitVSync(); WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) return 0; }
  }
  load_config();
  log_open();
  log_printf("build 1.3: configurable DAC latency + live output-delay retiming");
  log_printf("config: url=%s name=%s unpaired=%d autoreconnect=%d latency_us=%d",
             cfg.url, cfg.name, cfg.allow_unpaired, cfg.auto_reconnect, cfg.latency_us);

  rand_init();
  if (identity_load(&id) < 0) {
    log_printf("FATAL: identity storage error");
    log_flush();
    row(2, "Identity storage error on SD card. HOME to exit.");
    for (;;) { VIDEO_WaitVSync(); WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) { log_close(); return 0; } }
  }
  log_printf("identity: client_id=%s pairings=%d vol=%d muted=%d delay=%d",
             id.client_id, id.npairings, id.volume, id.muted, id.output_delay_ms);
  audio_init();
  audio_set_latency_us(cfg.latency_us);

  char token[112];
  identity_token(&id, token);
  row(11, "Pairing token (enter in Music Assistant to pair):");
  row(12, "%.79s", token);
  row(13, "%s", token + 79);
  row(15, "+/- vol   1 mute   2 log stats   A reconnect   HOME exit");
  row(18, "D-pad L/R: MA delay -/+10ms    U/D: Wii latency -/+250us");

  row(2, "Initializing network (DHCP)...");
  char mask[16], gw[16];
  for (;;) {
    int rc = if_config(ip_str, mask, gw, true, 10);
    log_printf("if_config rc=%d ip=%s mask=%s gw=%s", rc, ip_str, mask, gw);
    if (rc >= 0 && ip_str[0] && strcmp(ip_str, "0.0.0.0")) break;
    row(2, "Network init failed. A = retry, HOME = exit.");
    for (;;) {
      VIDEO_WaitVSync(); WPAD_ScanPads();
      u32 b = WPAD_ButtonsDown(0);
      if (b & WPAD_BUTTON_HOME) { log_close(); return 0; }
      if (b & WPAD_BUTTON_A) break;
    }
    row(2, "Initializing network (DHCP)...");
  }

  start_session();
  int attempts = 0, manual = 0, was_ready = 0, user_exit = 0;
  s64 next_try = 0;
  u32 frame = 0, last_dma = 0, stack_low = NET_STACK_SZ;
  u32 heap_low = 0xFFFFFFFFu;

  for (;;) {
    WPAD_ScanPads();
    u32 b = WPAD_ButtonsDown(0);
    if (b & WPAD_BUTTON_HOME) { user_exit = 1; ss.stop_req = 1; log_printf("HOME pressed"); }

    if (b & (WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS)) {
      int v = ss.volume + ((b & WPAD_BUTTON_PLUS) ? 5 : -5);
      if (v < 0) v = 0;
      if (v > 100) v = 100;
      ss.volume = v; audio_set_gain(v, ss.muted);
      if (!ss.thread_done) ss.cmd_volume = v;
      else { id.volume = v; identity_save(&id); }
    }
    if (b & WPAD_BUTTON_1) {
      int m = !ss.muted;
      ss.muted = m; audio_set_gain(ss.volume, m);
      if (!ss.thread_done) ss.cmd_mute = m;
      else { id.muted = m; identity_save(&id); }
    }

    /* D-pad LEFT/RIGHT: the same delay MA controls. Reported back via client/state
       so MA's slider follows the Wii. */
    if (b & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) {
      int d = ss.output_delay_ms + ((b & WPAD_BUTTON_RIGHT) ? 10 : -10);
      if (d < 0) d = 0;
      if (d > 5000) d = 5000;
      if (d != ss.output_delay_ms) {
        int old = ss.output_delay_ms;
        ss.output_delay_ms = d;
        audio_shift_targets((s64)(old - d) * 1000);
        log_printf("Wiimote output delay %d -> %d ms", old, d);
        if (!ss.thread_done) ss.cmd_delay = d;
        else { id.output_delay_ms = d; identity_save(&id); }
      }
    }
    /* D-pad UP/DOWN: the Wii's own DAC/DMA compensation, saved to config.txt. */
    if (b & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) {
      int us = cfg.latency_us + ((b & WPAD_BUTTON_UP) ? 250 : -250);
      if (us < 0) us = 0;
      if (us > AUDIO_LATENCY_MAX_US) us = AUDIO_LATENCY_MAX_US;
      if (us != cfg.latency_us) {
        cfg.latency_us = us;
        audio_set_latency_us(us);
        save_config();
        row(17, "Wii latency saved to config.txt");
      }
    }

    if (b & WPAD_BUTTON_2) {
      audio_stats_t a2; audio_get_stats(&a2);
      log_printf("USER STATS: dma=%lu anchor=%lu timeline=%lld head=%lld q=%lu/%u",
                 (unsigned long)a2.dma_calls, (unsigned long)a2.snap_events,
                 (long long)a2.timeline_us, (long long)a2.head_start_us,
                 (unsigned long)a2.queued_bytes, (unsigned)a2.queued_chunks);
      log_printf("USER STATS: played=%lu lateC=%lu lateF=%lu gap=%lu underrun=%lu cap=%lu",
                 (unsigned long)a2.played_chunks, (unsigned long)a2.late_chunks,
                 (unsigned long)a2.late_frames, (unsigned long)a2.gap_frames,
                 (unsigned long)a2.underrun_frames, (unsigned long)a2.cap_drops);
      log_printf("USER STATS: ma_delay=%d ms hw_latency=%d us stackfree=%lu heap=%lu",
                 ss.output_delay_ms, audio_get_latency_us(),
                 (unsigned long)stack_free_bytes(),
                 (unsigned long)((char*)SYS_GetArena1Hi() - (char*)SYS_GetArena1Lo()));
      log_flush();
      row(17, "Stats written to log.txt");
    }
    if (b & WPAD_BUTTON_A) {
      log_printf("manual reconnect requested");
      manual = 1;
      if (!ss.thread_done) { ss.stop_req = 1; next_try = now_us() + 700000; }
      else next_try = now_us();
    }

    if (ss.state == SS_READY && !was_ready) { attempts = 0; was_ready = 1; }
    if (ss.state != SS_READY) was_ready = 0;

    if (user_exit && ss.thread_done) break;

    if (ss.thread_done && !user_exit) {
      if (cfg.auto_reconnect || manual) {
        if (now_us() >= next_try) {
          attempts++;
          next_try = now_us() + backoff_us(attempts);
          manual = 0;
          log_printf("reconnect attempt %d", attempts);
          start_session();
        }
      } else {
        row(4, "Disconnected. Press A to reconnect.");
      }
    }

    log_pump();

    if ((frame++ % 15) == 0) {
      audio_stats_t as; audio_get_stats(&as);
      u32 heap_free = (u32)((char*)SYS_GetArena1Hi() - (char*)SYS_GetArena1Lo());
      if (heap_free < heap_low) heap_low = heap_free;
      u32 sfree = ss.thread_done ? stack_low : stack_free_bytes();
      if (sfree < stack_low) stack_low = sfree;

      if (as.dma_calls == last_dma && ss.state == SS_READY)
        log_printf("WARN: audio DMA stalled at %lu", (unsigned long)as.dma_calls);
      last_dma = as.dma_calls;

      row(3, "IP %s   ->   %s", ip_str, cfg.url);
      row(4, "%s", ss.status);
      row(5, "Srv %s  cred %s  roles %s", ss.server_name, ss.category, ss.roles);
      if (ss.clock_synced)
        row(6, "Clk off %lld us drift %lld ppm err %lld us",
            (long long)ss.clock_offset_us, (long long)ss.clock_drift_ppm,
            (long long)ss.clock_error_us);
      else row(6, "Clk syncing...");
      row(7, "RX %lu  drop L%lu A%lu O%lu C%lu",
          (unsigned long)ss.rx_chunks, (unsigned long)ss.drop_late,
          (unsigned long)ss.drop_ahead, (unsigned long)ss.drop_order,
          (unsigned long)ss.drop_cap);
      row(8, "Q %lu B/%lu ck  late %lu gap %lu und %lu",
          (unsigned long)as.queued_bytes, (unsigned long)as.queued_chunks,
          (unsigned long)as.late_frames, (unsigned long)as.gap_frames,
          (unsigned long)as.underrun_frames);
      row(9, "Vol %d%%%s   MA delay %d ms   Wii latency %d.%03d ms",
          ss.volume, ss.muted ? " [MUTE]" : "", ss.output_delay_ms,
          as.latency_us / 1000, as.latency_us % 1000);
      row(10, "DMA %lu   stk %luK   heap %luK",
          (unsigned long)as.dma_calls, (unsigned long)(stack_low / 1024),
          (unsigned long)(heap_free / 1024));
      row(14, "ID %.43s", id.client_id);
      if (ss.thread_done && !user_exit && (cfg.auto_reconnect || manual))
        row(16, "Reconnecting in %lld s (attempt %d)",
            (long long)((next_try - now_us() + 999999) / 1000000), attempts);
      else row(16, "%s", "");

      static u32 hb;
      if ((hb++ % 4) == 0)
        log_printf("HB st=%d rx=%lu L=%lu A=%lu O=%lu C=%lu q=%lu late=%lu gap=%lu und=%lu dma=%lu heap=%lu stk=%lu dly=%d lat=%d",
                   ss.state, (unsigned long)ss.rx_chunks, (unsigned long)ss.drop_late,
                   (unsigned long)ss.drop_ahead, (unsigned long)ss.drop_order,
                   (unsigned long)ss.drop_cap, (unsigned long)as.queued_bytes,
                   (unsigned long)as.late_frames, (unsigned long)as.gap_frames,
                   (unsigned long)as.underrun_frames, (unsigned long)as.dma_calls,
                   (unsigned long)heap_free, (unsigned long)sfree,
                   ss.output_delay_ms, as.latency_us);
      if (sfree < 8192 && !ss.thread_done)
        log_printf("WARN: net thread stack low: %lu bytes free", (unsigned long)sfree);
    }
    VIDEO_WaitVSync();
  }

  audio_shutdown();
  log_close();
  return 0;
}