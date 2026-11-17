#include "common.h"
#include "sendspin.h"
#include "audio.h"
#include "crypto.h"
#include "identity.h"
#include <console.h>
#include <fat.h>
#include <ogc/if_config.h>
#include <wiiuse/wpad.h>
#include <unistd.h>
#include <stdarg.h>

static void *xfb;
static GXRModeObj *rmode;
static sendspin_t ss;                 /* big static structs, not stack */
static identity_t id;
static lwp_t net_tid;
static u8 net_stack[65536] ATTRIBUTE_ALIGN(32);
static char ip_str[16];

typedef struct { char url[256]; char name[64]; int allow_unpaired; int auto_reconnect; } config_t;
static config_t cfg = { "ws://10.0.0.100:8927/sendspin", "Wii Player", 1, 1 };
#define CFG_PATH "sd:/apps/sendspin-wii/config.txt"

static void load_config(void) {
  FILE *f = fopen(CFG_PATH, "r");
  if (!f) {
    f = fopen(CFG_PATH, "w");
    if (f) {
      fprintf(f, "# Sendspin Wii player configuration\n"
                 "server_url=%s\nplayer_name=%s\nallow_unpaired=%d\nauto_reconnect=%d\n",
                 cfg.url, cfg.name, cfg.allow_unpaired, cfg.auto_reconnect);
      fclose(f);
    }
    return;
  }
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
  }
  fclose(f);
}

static void row(int r, const char *fmt, ...) {
  char buf[160];
  va_list ap; va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  printf("\x1b[%d;0H%-79.79s", r, buf);
}

static void start_session(void) {
  snprintf(ss.url, sizeof ss.url, "%s", cfg.url);
  snprintf(ss.name, sizeof ss.name, "%s", cfg.name);
  ss.allow_unpaired = cfg.allow_unpaired;
  ss.id = &id;
  ss.volume = id.volume; ss.muted = id.muted; ss.output_delay_ms = id.output_delay_ms;
  ss.stop_req = 0; ss.thread_done = 0;
  snprintf(ss.status, sizeof ss.status, "Connecting...");
  audio_set_gain(ss.volume, ss.muted);
  LWP_CreateThread(&net_tid, sendspin_thread, &ss, net_stack, sizeof net_stack, 65);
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
  row(1, "Sendspin Wii Player 1.0  (Noise KKpsk2 / PCM 48kHz)");
  row(2, "Initializing...");

  if (!fatInitDefault()) {
    row(2, "FAT init failed - insert SD card. HOME to exit.");
    for (;;) { VIDEO_WaitVSync(); WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) return 0; }
  }
  load_config();
  rand_init();                                   /* ~1s of timing-jitter entropy */
  if (identity_load(&id) < 0) {
    row(2, "Identity storage error on SD card. HOME to exit.");
    for (;;) { VIDEO_WaitVSync(); WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) return 0; }
  }
  audio_init();

  char token[112];
  identity_token(&id, token);
  row(11, "Pairing token (enter in Music Assistant to pair):");
  row(12, "%.79s", token);
  row(13, "%s", token + 79);
  row(15, "Wiimote: +/- volume   1 mute   A reconnect   HOME exit");

  row(2, "Initializing network (DHCP)...");
  char mask[16], gw[16];
  for (;;) {
    int rc = if_config(ip_str, mask, gw, true, 10);
    if (rc >= 0 && ip_str[0] && strcmp(ip_str, "0.0.0.0")) break;
    row(2, "Network init failed. A = retry, HOME = exit.");
    for (;;) {
      VIDEO_WaitVSync(); WPAD_ScanPads();
      u32 b = WPAD_ButtonsDown(0);
      if (b & WPAD_BUTTON_HOME) return 0;
      if (b & WPAD_BUTTON_A) break;
    }
    row(2, "Initializing network (DHCP)...");
  }

  start_session();
  int attempts = 0, manual = 0, was_ready = 0, user_exit = 0;
  s64 next_try = 0;
  u32 frame = 0;

  for (;;) {
    WPAD_ScanPads();
    u32 b = WPAD_ButtonsDown(0);
    if (b & WPAD_BUTTON_HOME) { user_exit = 1; ss.stop_req = 1; }
    if (b & (WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS)) {
      int v = ss.volume + ((b & WPAD_BUTTON_PLUS) ? 5 : -5);
      if (v < 0) v = 0; if (v > 100) v = 100;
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
    if (b & WPAD_BUTTON_A) {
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
          start_session();
        }
      } else {
        row(4, "Disconnected. Press A to reconnect.");
      }
    }

    if ((frame++ % 15) == 0) {
      audio_stats_t as; audio_get_stats(&as);
      row(3, "IP %s   ->   %s", ip_str, cfg.url);
      row(4, "%s", ss.status);
      row(5, "Server: %s   credential: %s   roles: %s", ss.server_name, ss.category, ss.roles);
      if (ss.clock_synced)
        row(6, "Clock: offset %lld us  drift %lld ppm  err %lld us",
            (long long)ss.clock_offset_us, (long long)ss.clock_drift_ppm,
            (long long)ss.clock_error_us);
      else row(6, "Clock: syncing...");
      row(7, "Audio: %lu chunks  drops L%lu A%lu O%lu C%lu",
          (unsigned long)ss.rx_chunks, (unsigned long)ss.drop_late,
          (unsigned long)ss.drop_ahead, (unsigned long)ss.drop_order,
          (unsigned long)ss.drop_cap);
      row(8, "Queue: %lu/%d B  late %lu  gaps %lu  underrun %lu",
          (unsigned long)as.queued_bytes, AUDIO_BUF_CAPACITY,
          (unsigned long)as.late_frames, (unsigned long)as.gap_frames,
          (unsigned long)as.underrun_frames);
      row(9, "Volume: %d%% %s", ss.volume, ss.muted ? "[MUTED]" : "");
      row(10, "Client ID: %.43s", id.client_id);
      if (ss.thread_done && !user_exit && (cfg.auto_reconnect || manual))
        row(16, "Reconnecting in %lld s (attempt %d)",
            (long long)((next_try - now_us() + 999999) / 1000000), attempts);
      else row(16, "%s", "");
    }
    VIDEO_WaitVSync();
  }

  audio_shutdown();
  return 0;   /* back to Homebrew Channel */
}