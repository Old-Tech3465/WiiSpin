#include "common.h"
#include "sendspin.h"
#include "audio.h"
#include "viz.h"
#include "mdns.h"
#include "disc_led.h"
#include "crypto.h"
#include "identity.h"
#include "log.h"
#include <console.h>
#include <fat.h>
#include <ogc/if_config.h>
#include <wiiuse/wpad.h>
#include <unistd.h>
#include <stdarg.h>
#include <strings.h>

#define NET_STACK_SZ (128 * 1024)
#define STACK_FILL   0x5A
#define SPEC_ROWS 7
#define SPEC_TOP  16
#define SPEC_BINS VIZ_DEF_BINS
#define SAVE_DEBOUNCE_US 2000000

static void *xfb;
static GXRModeObj *rmode;
static sendspin_t ss;
static identity_t id;
static lwp_t net_tid;
static u8 net_stack[NET_STACK_SZ] ATTRIBUTE_ALIGN(32);
static char ip_str[16] = "0.0.0.0";
static char resolved_url[256] = "";
static char discovery_info[96] = "manual";

/* Deferred SD writes (main thread). id is only edited here while the net
 * thread is down; config.txt is main-only, so it is safe any time. */
static s64 id_save_due, cfg_save_due;
static void save_config(void);   /* forward decl: defined below */
static void id_save_defer(void)  { id_save_due  = now_us() + SAVE_DEBOUNCE_US; }
static void cfg_save_defer(void) { cfg_save_due = now_us() + SAVE_DEBOUNCE_US; }
static void flush_deferred_saves(void) {
  if (id_save_due)  { id_save_due = 0;  identity_save(&id); }
  if (cfg_save_due) { cfg_save_due = 0; save_config(); }
}

/* Edge detector only - no on-screen beat counter any more. */
static u32 beat_seen;

/* Pairing token is a credential: hidden by default, revealed for 60 s. */
static int show_token;
static s64 token_until;

/* Out-channel hold: while a pairing window is open the spec requires
 * suspending server-driven output. Main thread only. */
static int pair_hold;

typedef struct {
  char url[256]; char fallback[256]; char name[64];
  int allow_unpaired, auto_reconnect, latency_us, viz_color, disc_light;
} config_t;

static config_t cfg = {
  "auto", "ws://10.0.0.100:8927/sendspin", "Wii Player", 1, 1,
  AUDIO_LATENCY_DEFAULT_US, 1, 1
};

#define CFG_PATH "sd:/apps/sendspin-wii/config.txt"

static void save_config(void) {
  FILE *f = fopen(CFG_PATH, "w");
  if (!f) { log_printf("config: could not write %s", CFG_PATH); return; }
  fprintf(f, "# Sendspin Wii player configuration\n"
    "# server_url=auto -> mDNS, else TCP scan, else fallback_url\n"
    "# latency_us      -> Wii DAC/DMA compensation (0 = MA delay is total)\n"
    "# viz_color       -> 1 ANSI colour bars, 0 plain ASCII\n"
    "# disc_light      -> 1 fade the disc-slot LED in time with the beat.\n"
    "#                    Hold B + tap 2 toggles it, hold + tap - tests it.\n"
    "server_url=%s\nfallback_url=%s\nplayer_name=%s\n"
    "allow_unpaired=%d\nauto_reconnect=%d\nlatency_us=%d\n"
    "viz_color=%d\ndisc_light=%d\n",
    cfg.url, cfg.fallback, cfg.name, cfg.allow_unpaired,
    cfg.auto_reconnect, cfg.latency_us, cfg.viz_color, cfg.disc_light);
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
    else if (!strcmp(k, "fallback_url")) snprintf(cfg.fallback, sizeof cfg.fallback, "%s", v);
    else if (!strcmp(k, "player_name")) snprintf(cfg.name, sizeof cfg.name, "%s", v);
    else if (!strcmp(k, "allow_unpaired")) cfg.allow_unpaired = atoi(v);
    else if (!strcmp(k, "auto_reconnect")) cfg.auto_reconnect = atoi(v);
    else if (!strcmp(k, "latency_us")) cfg.latency_us = atoi(v);
    else if (!strcmp(k, "viz_color")) cfg.viz_color = atoi(v);
    else if (!strcmp(k, "disc_light")) cfg.disc_light = atoi(v);
  }
  fclose(f);
  if (cfg.latency_us < 0) cfg.latency_us = 0;
  if (cfg.latency_us > AUDIO_LATENCY_MAX_US) cfg.latency_us = AUDIO_LATENCY_MAX_US;
}

static void row(int r, const char *fmt, ...) {
  char buf[200];
  va_list ap; va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  printf("\x1b[%d;0H%-79.79s", r, buf);
}
static void blank(int r) { row(r, "%s", ""); }
static void rule(int r) {
  row(r, "  ------------------------------------------------------------------------");
}
static const char *dash(const char *s) { return (s && s[0]) ? s : "-"; }
static const char *led_state(void) {
  if (!disc_led_available()) return "n/a";
  return disc_led_enabled() ? "on" : "off";
}
static u32 stack_free_bytes(void) {
  u32 i = 0;
  while (i < NET_STACK_SZ && net_stack[i] == STACK_FILL) i++;
  return i;
}

/* Discovery runs on the main thread; this callback keeps the Wiimote alive
 * so HOME exits and A skips straight to the fallback. */
static s64 disc_start_us;
static int discovery_poll(void) {
  WPAD_ScanPads();
  u32 b = WPAD_ButtonsDown(0);
  if (b & WPAD_BUTTON_HOME) return 1;
  if (b & WPAD_BUTTON_A) return 2;
  static u32 spin;
  s64 el = (now_us() - disc_start_us) / 1000000;
  row(4, "  Searching for a Sendspin server %c  (%lld s)",
      "|/-\\"[spin++ & 3], (long long)el);
  return 0;
}

/* Returns 0 = resolved (found or fallback), 1 = user pressed HOME. */
static int resolve_server(void) {
  if (strcasecmp(cfg.url, "auto") != 0) {
    snprintf(resolved_url, sizeof resolved_url, "%s", cfg.url);
    snprintf(discovery_info, sizeof discovery_info, "manual URL");
    return 0;
  }
  char hint[64] = "";
  const char *h = strstr(cfg.fallback, "://");
  h = h ? h + 3 : cfg.fallback;
  const char *e = h;
  while (*e && *e != ':' && *e != '/') e++;
  int n = (int)(e - h);
  if (n > 0 && n < (int)sizeof hint) { memcpy(hint, h, n); hint[n] = 0; }

  disc_start_us = now_us();
  row(4, "  Searching for a Sendspin server...");
  row(5, "  A = skip to fallback    HOME = exit");
  mdns_result_t m;
  int rc = mdns_find_sendspin(&m, 12000, hint, ip_str, discovery_poll);
  if (rc == MDNS_CANCEL) { log_printf("discovery: cancelled (HOME)"); return 1; }
  if (rc == MDNS_OK) {
    snprintf(resolved_url, sizeof resolved_url, "ws://%s:%d%s", m.host, m.port, m.path);
    snprintf(discovery_info, sizeof discovery_info, "%s: %s",
             m.via_mdns ? "mDNS" : "TCP scan", m.name);
  } else {
    snprintf(resolved_url, sizeof resolved_url, "%s", cfg.fallback);
    snprintf(discovery_info, sizeof discovery_info, "%s",
             rc == MDNS_SKIP ? "skipped -> fallback" : "discovery failed -> fallback");
    log_printf("discovery: %s",
               rc == MDNS_SKIP ? "skipped to fallback" : "no server found, using fallback");
  }
  return 0;
}

/* Returns 0 = thread started, 1 = user pressed HOME during discovery. */
static int start_session(void) {
  if (resolve_server()) return 1;
  /* Flush deferred main-thread saves before the net thread takes over id. */
  flush_deferred_saves();
  snprintf(ss.url, sizeof ss.url, "%s", resolved_url);
  snprintf(ss.name, sizeof ss.name, "%s", cfg.name);
  ss.allow_unpaired = cfg.allow_unpaired;
  ss.id = &id;
  ss.volume = id.volume;
  ss.muted = id.muted;
  ss.output_delay_ms = id.output_delay_ms;
  ss.stop_req = 0;
  ss.thread_done = 0;
  ss.cmd_volume = ss.cmd_mute = ss.cmd_delay = -1;
  ss.cmd_pair_open = ss.cmd_pair_cancel = 0;
  pair_hold = 0;
  snprintf(ss.status, sizeof ss.status, "Connecting...");
  audio_set_gain(ss.volume, ss.muted);
  memset(net_stack, STACK_FILL, NET_STACK_SZ);
  log_printf("net thread start, stack %d KB, url %s", NET_STACK_SZ / 1024, ss.url);
  LWP_CreateThread(&net_tid, sendspin_thread, &ss, net_stack, NET_STACK_SZ, 65);
  return 0;
}

static s64 backoff_us(int attempts) {
  int e = attempts > 6 ? 6 : attempts;
  s64 ms = 1000LL << e;
  if (ms > 60000) ms = 60000;
  return (ms + (gettick() % 500)) * 1000;
}

static void fmt_time(s64 ms, char *out, size_t cap) {
  if (ms < 0) { snprintf(out, cap, "--:--"); return; }
  s64 total_s = ms / 1000;
  int mins = (int)(total_s / 60);
  int secs = (int)(total_s % 60);
  if (mins > 999) mins = 999;
  snprintf(out, cap, "%d:%02d", mins, secs);
}

static void position_line(char *out, size_t cap) {
  s64 pos = sendspin_position_ms(&ss);
  if (pos < 0) { snprintf(out, cap, "live / no timeline"); return; }
  s64 dur = ss.meta_cur.duration_ms;
  char a[16], b[16], bar[20];
  fmt_time(pos, a, sizeof a);
  fmt_time(dur > 0 ? dur : -1, b, sizeof b);
  const int n = 16;
  int filled = (dur > 0) ? (int)((pos * n) / dur) : 0;
  if (filled < 0) filled = 0;
  if (filled > n) filled = n;
  for (int i = 0; i < n; i++) bar[i] = (i < filled) ? '#' : '-';
  bar[n] = 0;
  snprintf(out, cap, "%.7s / %.7s [%.16s]", a, b, bar);
}

static void draw_spectrum(const viz_view_t *v) {
  for (int r = 0; r < SPEC_ROWS; r++) {
    int from_bottom = SPEC_ROWS - r;
    printf("\x1b[%d;1H", SPEC_TOP + r);
    for (int i = 0; i < SPEC_BINS; i++) {
      int val = (i < v->n_bins) ? v->bins[i] : 0;
      int pk  = (i < v->n_bins) ? v->peak[i] : 0;
      int h  = (val * SPEC_ROWS + 32767) / 65535;
      int ph = (pk  * SPEC_ROWS + 32767) / 65535;
      if (h >= from_bottom) {
        if (cfg.viz_color) {
          const char *c = (from_bottom >= SPEC_ROWS) ? "\x1b[92m" : "\x1b[32m";
          printf("%s## ", c);
        } else printf("## ");
      } else if (ph == from_bottom && ph > 0) {
        if (cfg.viz_color) printf("\x1b[97m-- ");
        else printf("-- ");
      } else printf("   ");
    }
    if (cfg.viz_color) printf("\x1b[0m ");
    else printf(" ");
  }
}

static void draw_level(const viz_view_t *v) {
  char bar[24], pk[8];
  const int n = 20, pn = 5;
  int f = (v->loudness * n + 32767) / 65535;
  if (f > n) f = n;
  for (int i = 0; i < n; i++) bar[i] = (i < f) ? '#' : '-';
  bar[n] = 0;
  int pf = (v->peak_flash * pn + 127) / 255;
  if (pf > pn) pf = pn;
  for (int i = 0; i < pn; i++) pk[i] = (i < pf) ? '*' : ' ';
  pk[pn] = 0;
  row(23, " LOUD [%s]  BEAT %c%c  PEAK [%s]  %5u Hz",
      bar, v->beat ? '*' : ' ', (v->beat && v->downbeat) ? 'B' : ' ',
      pk, (unsigned)v->f_hz);
}

static void draw_player(const char *msg, const viz_view_t *v) {
  audio_stats_t as; audio_get_stats(&as);
  char pos[80], code[8];
  int hm = ss.meta_cur.valid;
  position_line(pos, sizeof pos);
  pairing_format_code(ss.pair.code_packed, code);
  row(1, "  SENDSPIN  Wii Player 1.5.1                            [B] Setup");
  rule(2);
  row(3, "  NOW PLAYING");
  row(4, "    Title     %s", hm ? dash(ss.meta_cur.title) : "(nothing playing)");
  row(5, "    Artist    %s", hm ? dash(ss.meta_cur.artist) : "");
  row(6, "    Album     %s", hm ? dash(ss.meta_cur.album) : "");
  row(7, "    Position  %s", hm ? pos : "");
  blank(8);
  row(9,  "    Server    %-24s  State  %s", ss.server_name, ss.playback_state);
  row(10, "    Group     %s", dash(ss.group_name));
  row(11, "    Vol %3d%%%s   Delay %d ms   Buf %lu kB   Clk %s",
      ss.volume, ss.muted ? " MUTE" : "     ", ss.output_delay_ms,
      (unsigned long)(as.queued_bytes / 1024), ss.clock_synced ? "ok" : "..");
  row(12, "    %s", ss.status);
  if (code[0]) row(13, "  PAIRING CODE  %s   enter it in Music Assistant", code);
  else if (pair_hold) row(13, "  Pairing window open - B+A closes it");
  else row(13, "  %s", msg);
  blank(14);
  if (v->active && !pair_hold) {
    row(15, "  SPECTRUM  %d bins / %d Hz   disc LED %s",
        v->n_bins, v->rate_max, led_state());
    draw_spectrum(v);
    draw_level(v);
  } else {
    row(15, "  SPECTRUM  %s   disc LED %s",
        pair_hold ? "paused for pairing" : (ss.viz_role ? "waiting..." : "role off"),
        led_state());
    for (int r = SPEC_TOP; r < SPEC_TOP + SPEC_ROWS; r++) blank(r);
    blank(23);
  }
  row(24, "  +/- vol  1 mute  2 stats  B+A pair  B+2 LED  A recon  HOME");
}

static void draw_setup(u32 heap_free, u32 heap_low, u32 stk,
                       const char *msg, const viz_view_t *v) {
  audio_stats_t as; audio_get_stats(&as);
  char token[112], code[8];
  identity_token(&id, token);
  pairing_format_code(ss.pair.code_packed, code);
  s64 err = ss.clock_error_us;
  if (err < 0) err = 0;
  row(1,  "  SETUP & DIAGNOSTICS                                  [B] Player");
  rule(2);
  row(3,  "  SERVER");
  row(4,  "    URL        %s", resolved_url);
  row(5,  "    Discovery  %-22s Cred %-4s", discovery_info, ss.category);
  row(6,  "    Roles      %s", ss.roles);
  blank(7);
  row(8,  "  CLOCK");
  row(9,  "    Offset %lld s   Drift %lld ppm   Error %lld.%02lld ms",
      (long long)(ss.clock_offset_us / 1000000), (long long)ss.clock_drift_ppm,
      (long long)(err / 1000), (long long)((err % 1000) / 10));
  row(10, "    Synced %-4s   IP %s   Paired %d",
      ss.clock_synced ? "yes" : "no", ip_str, id.npairings);
  blank(11);
  row(12, "  AUDIO / VISUALIZER / DISC LED");
  row(13, "    Played %lu   Late %lu   Gaps %lu   Underrun %lu",
      (unsigned long)as.played_chunks, (unsigned long)as.late_frames,
      (unsigned long)as.gap_frames, (unsigned long)as.underrun_frames);
  row(14, "    Viz rx %lu drop %lu late %lu   LED %s",
      (unsigned long)v->rx, (unsigned long)v->dropped,
      (unsigned long)v->late, led_state());
  row(15, "    Heap %lu K (low %lu K)   Stack free %lu K   DMA %lu",
      (unsigned long)(heap_free / 1024), (unsigned long)(heap_low / 1024),
      (unsigned long)(stk / 1024), (unsigned long)as.dma_calls);
  if (code[0]) {
    row(16, "  PAIRING  -  enter this code in Music Assistant");
    row(17, "                  %s", code);
    row(18, "    Output is paused while the code is shown.");
    row(19, "    B+A cancels pairing");
  } else if (ss.pair.ui_window) {
    row(16, "  PAIRING  -  window open");
    row(17, "    Client ID  %s", id.client_id);
    row(18, "    In Music Assistant choose Pair device, then pairing code.");
    row(19, "    B+A closes the window");
  } else if (show_token && now_us() < token_until) {
    s64 secs = (token_until - now_us() + 999999) / 1000000;
    row(16, "  PAIRING  -  enter this token in Music Assistant (%lld s)",
        (long long)secs);
    row(17, "    Client ID  %s", id.client_id);
    row(18, "    %.74s", token);
    row(19, "    %s", token + 74);
  } else {
    row(16, "  PAIRING");
    row(17, "    Client ID  %s", id.client_id);
    row(18, "    B+A pairs with a 6-digit code.  B+1 shows the long token.");
    row(19, "    Unpaired access: %s",
        cfg.allow_unpaired ? "enabled" : "disabled - pairing required");
  }
  blank(20);
  row(21, "    B+A pair   B+1 token   B+2 LED on/off   +&- LED test");
  if (msg[0]) row(22, "  %s", msg);
  else row(22, "  D-pad L/R delay +/-10 ms    U/D Wii latency +/-250 us");
  row(23, "  +/- vol  1 mute  2 stats  A reconnect  B player  HOME exit");
  row(24, "  Log sd:/apps/sendspin-wii/log.txt");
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
  row(1, "  SENDSPIN  Wii Player 1.5.1");
  rule(2);
  row(4, "  Starting up...");

  if (!fatInitDefault()) {
    row(4, "  SD card / FAT init failed. Insert the card, HOME to exit.");
    for (;;) { VIDEO_WaitVSync(); WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) return 0; }
  }

  load_config();
  log_open();
  viz_init();
  log_printf("build 1.5.1: six-digit pairing code, cancellable discovery");
  log_printf("config: url=%s latency_us=%d viz_color=%d disc_light=%d",
             cfg.url, cfg.latency_us, cfg.viz_color, cfg.disc_light);

  if (cfg.disc_light && disc_led_available()) disc_led_init();
  disc_led_set_enabled(cfg.disc_light);
  if (!disc_led_available())
    log_printf("disc led: unavailable on this platform");
  else if (!cfg.disc_light)
    log_printf("disc led: off; hold B + tap 2 to enable");

  row(4, "  Collecting entropy for the device key...");
  rand_init();
  if (identity_load(&id) < 0) {
    log_printf("FATAL: identity storage error");
    log_flush();
    row(4, "  Identity storage error on SD card. HOME to exit.");
    for (;;) { VIDEO_WaitVSync(); WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) {
        disc_led_shutdown(); log_close(); return 0;
      }
    }
  }
  log_printf("identity: client_id=%s pairings=%d vol=%d muted=%d delay=%d",
             id.client_id, id.npairings, id.volume, id.muted, id.output_delay_ms);

  audio_init();
  audio_set_latency_us(cfg.latency_us);

  row(4, "  Initializing network (DHCP)...");
  char mask[16], gw[16];
  for (;;) {
    int rc = if_config(ip_str, mask, gw, true, 10);
    log_printf("if_config rc=%d ip=%s mask=%s gw=%s", rc, ip_str, mask, gw);
    if (rc >= 0 && ip_str[0] && strcmp(ip_str, "0.0.0.0")) break;
    row(4, "  Network init failed.   A = retry,   HOME = exit.");
    for (;;) {
      VIDEO_WaitVSync(); WPAD_ScanPads();
      u32 b = WPAD_ButtonsDown(0);
      if (b & WPAD_BUTTON_HOME) { disc_led_shutdown(); log_close(); return 0; }
      if (b & WPAD_BUTTON_A) break;
    }
    row(4, "  Initializing network (DHCP)...");
  }

  printf("\x1b[2J");
  if (start_session()) {
    log_printf("HOME during discovery - exiting");
    disc_led_shutdown(); audio_shutdown(); log_close();
    return 0;
  }

  int attempts = 0, manual = 0, was_ready = 0, user_exit = 0, page = 0;
  s64 next_try = 0;
  u32 frame = 0, last_dma = 0, stack_low = NET_STACK_SZ, heap_low = 0xFFFFFFFFu;
  u32 heap_free = 0, stk = NET_STACK_SZ;
  char msg[120] = "";
  s64 msg_until = 0;
  viz_view_t vv; memset(&vv, 0, sizeof vv);

  for (;;) {
    WPAD_ScanPads();
    u32 b = WPAD_ButtonsDown(0);
    u32 held = WPAD_ButtonsHeld(0);
    int dirty = 0;

    /* Hold B + tap 2: toggle disc-LED beat pulsing. Swallow the 2 bit. */
    if ((held & WPAD_BUTTON_B) && (b & WPAD_BUTTON_2)) {
      cfg.disc_light = !cfg.disc_light;
      if (cfg.disc_light) disc_led_init();
      disc_led_set_enabled(cfg.disc_light);
      cfg_save_defer();
      snprintf(msg, sizeof msg, "Disc LED %s%s",
               cfg.disc_light ? "ON" : "OFF",
               disc_led_available() ? "" : " (no slot LED here)");
      msg_until = now_us() + 4000000;
      log_printf("disc LED toggled: %s", msg);
      b &= ~WPAD_BUTTON_2;
      dirty = 1;
    }

    /* Hold B + tap 1: reveal the pairing token for 60 s. Swallow the 1 bit
     * so it doesn't also toggle mute. */
    if ((held & WPAD_BUTTON_B) && (b & WPAD_BUTTON_1)) {
      show_token = 1;
      token_until = now_us() + 60000000;
      log_printf("pairing token revealed for 60 s");
      b &= ~WPAD_BUTTON_1;
      dirty = 1;
    }

    /* Hold B + tap A: open or close the six-digit pairing window. The
     * gesture is what the spec's forged-emission rule requires; the server
     * cannot fake it. Swallow the A bit so it doesn't also reconnect. */
    if ((held & WPAD_BUTTON_B) && (b & WPAD_BUTTON_A)) {
      if (ss.thread_done) {
        snprintf(msg, sizeof msg, "Connect to the server before pairing");
      } else if (ss.pair.ui_window) {
        ss.cmd_pair_cancel = 1;
        snprintf(msg, sizeof msg, "Closing the pairing window");
      } else {
        ss.cmd_pair_open = 1;
        snprintf(msg, sizeof msg, "Opening the pairing window");
      }
      msg_until = now_us() + 4000000;
      log_printf("pairing gesture: %s", msg);
      b &= ~WPAD_BUTTON_A;
      dirty = 1;
    }

    /* Hold + and tap - (or reverse): 1 s full-brightness hardware probe. */
    if (((held & WPAD_BUTTON_PLUS) && (b & WPAD_BUTTON_MINUS)) ||
        ((held & WPAD_BUTTON_MINUS) && (b & WPAD_BUTTON_PLUS))) {
      disc_led_test();
      snprintf(msg, sizeof msg, "LED test: %s",
               disc_led_ready() ? "1 s pulse" : "unavailable");
      msg_until = now_us() + 3000000;
      b &= ~(WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS);
      dirty = 1;
    }

    if (b & WPAD_BUTTON_HOME) { user_exit = 1; ss.stop_req = 1; log_printf("HOME pressed"); }
    if (b & WPAD_BUTTON_B) { page ^= 1; printf("\x1b[2J"); frame = 0; dirty = 1; }

    if (b & (WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS)) {
      int v = ss.volume + ((b & WPAD_BUTTON_PLUS) ? 5 : -5);
      if (v < 0) v = 0;
      if (v > 100) v = 100;
      ss.volume = v;
      if (!pair_hold) audio_set_gain(v, ss.muted);
      if (!ss.thread_done) ss.cmd_volume = v;
      else { id.volume = v; id_save_defer(); }
      dirty = 1;
    }
    if (b & WPAD_BUTTON_1) {
      int m = !ss.muted;
      ss.muted = m;
      if (!pair_hold) audio_set_gain(ss.volume, m);
      if (!ss.thread_done) ss.cmd_mute = m;
      else { id.muted = m; id_save_defer(); }
      dirty = 1;
    }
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
        else { id.output_delay_ms = d; id_save_defer(); }
        snprintf(msg, sizeof msg, "Output delay %d ms", d);
        msg_until = now_us() + 3000000;
      }
      dirty = 1;
    }
    if (b & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) {
      int us = cfg.latency_us + ((b & WPAD_BUTTON_UP) ? 250 : -250);
      if (us < 0) us = 0;
      if (us > AUDIO_LATENCY_MAX_US) us = AUDIO_LATENCY_MAX_US;
      if (us != cfg.latency_us) {
        cfg.latency_us = us;
        audio_set_latency_us(us);
        cfg_save_defer();
        snprintf(msg, sizeof msg, "Wii latency %d.%03d ms saved", us / 1000, us % 1000);
        msg_until = now_us() + 3000000;
      }
      dirty = 1;
    }
    if (b & WPAD_BUTTON_2) {
      audio_stats_t a2; audio_get_stats(&a2);
      log_printf("USER STATS: dma=%lu q=%lu/%lu played=%lu lateF=%lu gap=%lu und=%lu",
        (unsigned long)a2.dma_calls, (unsigned long)a2.queued_bytes,
        (unsigned long)a2.queued_chunks, (unsigned long)a2.played_chunks,
        (unsigned long)a2.late_frames, (unsigned long)a2.gap_frames,
        (unsigned long)a2.underrun_frames);
      log_printf("USER STATS: drops L=%lu A=%lu O=%lu C=%lu | viz rx=%lu drop=%lu late=%lu",
        (unsigned long)ss.drop_late, (unsigned long)ss.drop_ahead,
        (unsigned long)ss.drop_order, (unsigned long)ss.drop_cap,
        (unsigned long)vv.rx, (unsigned long)vv.dropped, (unsigned long)vv.late);
      log_printf("USER STATS: led_built=%d led_ready=%d led_on=%d url=%s dly=%d lat=%d",
        disc_led_available(), disc_led_ready(), disc_led_enabled(),
        resolved_url, ss.output_delay_ms, audio_get_latency_us());
      log_printf("USER STATS: pair_window=%d pair_state=%d hold=%d staged=%d",
        ss.pair.ui_window, ss.pair.ui_state, pair_hold, ss.psk_staged);
      log_printf("USER STATS: stk=%lu heap=%lu",
        (unsigned long)stack_free_bytes(),
        (unsigned long)((char*)SYS_GetArena1Hi() - (char*)SYS_GetArena1Lo()));
      log_flush();
      snprintf(msg, sizeof msg, "Stats written to log.txt");
      msg_until = now_us() + 3000000;
      dirty = 1;
    }
    if (b & WPAD_BUTTON_A) {
      log_printf("manual reconnect requested");
      manual = 1;
      if (!ss.thread_done) { ss.stop_req = 1; next_try = now_us() + 700000; }
      else next_try = now_us();
      dirty = 1;
    }

    /* Out-channel hold. The stream and its timeline keep running; we only
     * silence the output and darken the LED, then restore on release. */
    int hold = ss.pair.ui_window && !ss.thread_done;
    if (hold != pair_hold) {
      pair_hold = hold;
      if (hold) audio_set_gain(0, 1);
      else audio_set_gain(ss.volume, ss.muted);
      log_printf("pairing output hold %s", hold ? "on" : "off");
      dirty = 1;
    }

    if (ss.state == SS_READY && !was_ready) { attempts = 0; was_ready = 1; }
    if (ss.state != SS_READY) was_ready = 0;
    if (user_exit && ss.thread_done) break;

    int reconnecting = 0;
    if (ss.thread_done && !user_exit && (cfg.auto_reconnect || manual)) {
      reconnecting = 1;
      if (now_us() >= next_try) {
        attempts++;
        next_try = now_us() + backoff_us(attempts);
        manual = 0;
        reconnecting = 0;
        log_printf("reconnect attempt %d", attempts);
        if (start_session()) { user_exit = 1; ss.stop_req = 1; }
        dirty = 1;
      }
    }

    /* Deferred SD writes (main thread). */
    if (id_save_due && now_us() >= id_save_due) { id_save_due = 0; identity_save(&id); }
    if (cfg_save_due && now_us() >= cfg_save_due) { cfg_save_due = 0; save_config(); }

    log_pump();

    if ((frame % 3) == 0) {
      viz_tick(&vv);
      if (vv.beat_count != beat_seen) {
        beat_seen = vv.beat_count;
        if (!pair_hold) disc_led_beat(vv.downbeat);
      }
      /* stream ended / visualizer closed / pairing hold -> LED dark */
      if (!vv.active || pair_hold) disc_led_off();
      if (page == 0 && vv.active && !pair_hold) { draw_spectrum(&vv); draw_level(&vv); }
    }

    if (dirty || (frame % 15) == 0) {
      audio_stats_t as; audio_get_stats(&as);
      heap_free = (u32)((char*)SYS_GetArena1Hi() - (char*)SYS_GetArena1Lo());
      if (heap_free < heap_low) heap_low = heap_free;
      stk = ss.thread_done ? stack_low : stack_free_bytes();
      if (stk < stack_low) stack_low = stk;
      if (as.dma_calls == last_dma && ss.state == SS_READY)
        log_printf("WARN: audio DMA stalled at %lu", (unsigned long)as.dma_calls);
      last_dma = as.dma_calls;
      /* A server volume command during the hold can lift the mute; re-assert. */
      if (pair_hold) audio_set_gain(0, 1);

      char line[120];
      if (msg_until > now_us() && msg[0]) {
        snprintf(line, sizeof line, "%s", msg);
      } else if (reconnecting) {
        s64 secs = (next_try - now_us() + 999999) / 1000000;
        if (secs < 0) secs = 0;
        snprintf(line, sizeof line, "Reconnecting in %lld s (attempt %d)",
                 (long long)secs, attempts);
      } else if (ss.thread_done && !user_exit) {
        snprintf(line, sizeof line, "Disconnected - press A to reconnect");
      } else {
        line[0] = 0;
      }
      if (page == 0) draw_player(line, &vv);
      else draw_setup(heap_free, heap_low, stk, line, &vv);

      static u32 hb;
      if ((hb++ % 4) == 0)
        log_printf("HB st=%d rx=%lu L=%lu A=%lu O=%lu C=%lu q=%lu late=%lu gap=%lu und=%lu dma=%lu heap=%lu stk=%lu dly=%d viz=%lu vizlate=%lu led=%d/%d pair=%d/%d",
          ss.state, (unsigned long)ss.rx_chunks, (unsigned long)ss.drop_late,
          (unsigned long)ss.drop_ahead, (unsigned long)ss.drop_order,
          (unsigned long)ss.drop_cap, (unsigned long)as.queued_bytes,
          (unsigned long)as.late_frames, (unsigned long)as.gap_frames,
          (unsigned long)as.underrun_frames, (unsigned long)as.dma_calls,
          (unsigned long)heap_free, (unsigned long)stk, ss.output_delay_ms,
          (unsigned long)vv.rx, (unsigned long)vv.late,
          disc_led_available(), disc_led_enabled(),
          ss.pair.ui_window, ss.pair.ui_state);
      if (stk < 8192 && !ss.thread_done)
        log_printf("WARN: net thread stack low: %lu bytes free", (unsigned long)stk);
    }

    disc_led_tick();
    frame++;
    VIDEO_WaitVSync();
  }

  flush_deferred_saves();
  disc_led_shutdown();
  audio_shutdown();
  log_close();
  return 0;
}