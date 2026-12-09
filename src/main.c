#include <console.h>
#include <errno.h>
#include <fat.h>
#include <limits.h>
#include <ogc/conf.h>
#include <ogc/if_config.h>
#include <ogc/system.h>
#include <ogc/wiilaunch.h>
#include <unistd.h>
#include <wiiuse/wpad.h>

#include "artwork_decode.h"
#include "audio.h"
#include "common.h"
#include "crypto.h"
#include "disc_led.h"
#include "display.h"
#include "identity.h"
#include "log.h"
#include "sendspin.h"
#include "settings.h"
#include "ui.h"
#include "ui_gx.h"
#include "version.h"
#include "viz.h"

#define NET_STACK_SZ (128 * 1024)
#define DHCP_STACK_SZ (32 * 1024)
#define DHCP_TIMEOUT_US 20000000LL
#define STACK_FILL 0x5A
#define SAVE_DEBOUNCE_US 2000000

static void* xfb;
static GXRModeObj rmode_obj;
static GXRModeObj* rmode;
static sendspin_t ss;
static identity_t id;
static lwp_t net_tid;
static int net_thread_started;
static u8 net_stack[NET_STACK_SZ] ATTRIBUTE_ALIGN(32);
static lwp_t dhcp_tid;
static u8 dhcp_stack[DHCP_STACK_SZ] ATTRIBUTE_ALIGN(32);
static volatile int dhcp_done;
static int dhcp_started, dhcp_result;
static char dhcp_ip[16], dhcp_mask[16], dhcp_gateway[16];
static char ip_str[16] = "0.0.0.0";
static char netmask_str[16] = "255.255.255.0";

static u32 ui_art_current[ARTWORK_PREVIEW_PIXELS];
static u32 ui_art_pending[ARTWORK_PREVIEW_PIXELS];
static int ui_art_current_valid, ui_art_pending_valid, ui_art_clear_pending;
static int ui_art_role_seen;
static s64 ui_art_current_ts, ui_art_pending_ts, ui_art_clear_ts;
static u32 ui_art_cancel_seq, ui_art_clear_seq;
static u32 color_seen;

/* Main-thread identity saves are deferred until the network thread is down.
 * The network thread owns identity mutations while connected. config is
 * main-only. */
static s64 id_save_due, cfg_save_due;
static int quick_menu_muted;

/* buffer_capacity is only advertised in client/hello, so a depth change needs
 * a reconnect to take effect. Debounced with the same window as the config
 * save, so sweeping the stepper causes ONE reconnect, not one per press.
 * Main thread only. */
static s64 buffer_reconnect_due;

/* Transient control OSD (volume / mute / delay). The chip is drawn by ui.c;
 * main.c only stores what happened and when it expires. The Retro console
 * keeps its text-line feedback via msg; Modern suppresses that footer line
 * while the chip is up. */
static int osd_kind = UI_OSD_NONE;
static int osd_value;
static s64 osd_until;
static s64 osd_hold_us =
    2000000; /* set from osd_seconds by apply_ui_settings */

static void osd_show(int kind, int value) {
  osd_kind = kind;
  osd_value = value;
  osd_until = now_us() + osd_hold_us;
}

static void save_config(void);

static void id_save_defer(void) { id_save_due = now_us() + SAVE_DEBOUNCE_US; }
static void cfg_save_defer(void) { cfg_save_due = now_us() + SAVE_DEBOUNCE_US; }

static void flush_deferred_saves(void) {
  if (id_save_due) {
    id_save_due = 0;
    if (identity_save(&id) < 0) log_printf("identity: deferred save failed");
  }
  if (cfg_save_due) {
    cfg_save_due = 0;
    save_config();
  }
}

static void* dhcp_thread(void* arg) {
  (void)arg;
  dhcp_result = if_config(dhcp_ip, dhcp_mask, dhcp_gateway, true, 10);
  dhcp_done = 1;
  return NULL;
}

static int dhcp_start(void) {
  if (dhcp_started) return -1;
  snprintf(dhcp_ip, sizeof dhcp_ip, "0.0.0.0");
  snprintf(dhcp_mask, sizeof dhcp_mask, "0.0.0.0");
  snprintf(dhcp_gateway, sizeof dhcp_gateway, "0.0.0.0");
  dhcp_result = -1;
  dhcp_done = 0;
  memset(dhcp_stack, STACK_FILL, sizeof dhcp_stack);
  if (LWP_CreateThread(&dhcp_tid, dhcp_thread, NULL, dhcp_stack,
                       sizeof dhcp_stack, 80) != 0) {
    log_printf("network: could not start DHCP worker");
    return -1;
  }
  dhcp_started = 1;
  return 0;
}

static int dhcp_join(void) {
  if (!dhcp_started) return 0;
  if (LWP_JoinThread(dhcp_tid, NULL) != 0) {
    log_printf("network: could not join DHCP worker");
    return -1;
  }
  dhcp_started = 0;
  u32 free_bytes = 0;
  while (free_bytes < sizeof dhcp_stack && dhcp_stack[free_bytes] == STACK_FILL)
    free_bytes++;
  log_printf("network: DHCP worker stack free %lu B",
             (unsigned long)free_bytes);
  return 0;
}

/* Deterministic return to the Homebrew Channel. exit(0)/return-from-main
 * only works when a loader stub is present; a forwarder launch has none.
 * Launching the HBC title directly works in both cases. */
static void return_to_loader(void) {
  log_flush();
  WII_Initialize();
  if (WII_LaunchTitle(0x000100014F484243ULL) < 0 && /* OHBC */
      WII_LaunchTitle(0x000100014C554C5AULL) < 0 && /* LULZ */
      WII_LaunchTitle(0x000100014A4F4449ULL) < 0 && /* JODI */
      WII_LaunchTitle(0x0001000148415858ULL) < 0)   /* HAXX */
    exit(0);
  for (;;) VIDEO_WaitVSync();
}

static void return_to_menu(void) {
  log_printf("startup: abandoning stalled worker; returning to loader");
  log_flush();
  /* force_menu = 0: honour the loader's return stub (Homebrew Channel).
   * force_menu = TRUE is what forced the Wii system menu. */
  return_to_loader();
  for (;;) VIDEO_WaitVSync();
}

static void exit_during_network_init(void) {
  if (dhcp_started && !dhcp_done) return_to_menu();
  if (dhcp_join() < 0) return_to_menu();
  disc_led_shutdown();
  audio_shutdown();
  log_close();
}

static char ui_art_album[128];
static int track_changed_pending;
static s64 art_grace_deadline_us;
static s64 last_art_current_ts;
static s64 last_meta_ts_us;

static void ui_art_update_album(void) {
  if (ss.meta_cur.valid && ss.meta_cur.album[0])
    snprintf(ui_art_album, sizeof ui_art_album, "%s", ss.meta_cur.album);
  else
    ui_art_album[0] = 0;
}

/* Drop the resident cover and the GX texture. ts becomes the new residency
 * stamp so the album-rebind edge detector does not fire on a cleared slot. */
static void ui_art_clear_current(s64 ts) {
  ui_art_current_valid = 0;
  ui_art_current_ts = ts;
  ui_gx_clear_art();
}

static void process_artwork(void) {
  if (!ss.artwork_role) {
    if (ui_art_role_seen) {
      /* artwork@v1: ending the artwork role discards the resident cover
       * and anything still in flight, immediately. */
      ui_art_clear_current(0);
      last_art_current_ts = ui_art_current_ts;
      track_changed_pending = 0;
      art_grace_deadline_us = 0;
      ui_art_album[0] = 0;
    }
    ui_art_pending_valid = 0;
    ui_art_clear_pending = 0;
    ui_art_role_seen = 0;
    ui_art_cancel_seq = ss.artwork_cancel_seq;
    ui_art_clear_seq = ss.artwork_clear_seq;
    return;
  }
  ui_art_role_seen = 1;
  if (ui_art_cancel_seq != ss.artwork_cancel_seq) {
    ui_art_cancel_seq = ss.artwork_cancel_seq;
    ui_art_pending_valid = 0;
    ui_art_clear_pending = 0;
  }
  if (ui_art_clear_seq != ss.artwork_clear_seq) {
    ui_art_clear_seq = ss.artwork_clear_seq;
    ui_art_clear_ts = ss.artwork_clear_at_us;
    ui_art_clear_pending = 1;
  }
  for (;;) {
    int slot, channel;
    const u8* data;
    u32 len;
    s64 timestamp;
    if (!sendspin_art_take(&ss, &slot, &data, &len, &channel, &timestamp))
      break;
    if (channel == 0 &&
        artwork_decode_preview(data, len, ui_art_pending,
                               ARRAY_SIZE(ui_art_pending)) == 0) {
      ui_art_pending_ts = timestamp;
      ui_art_pending_valid = 1;
    } else if (channel == 0) {
      log_printf("artwork: decode failed: %s", artwork_decode_error());
    }
    sendspin_art_release(&ss, slot);
  }
  /* A server clear (empty announce, or stream/end which stamps at=0) takes
   * effect at its timestamp. A decode for an OLDER moment goes with it; a
   * newer pending image survives and promotes below. */
  if (ui_art_clear_pending && now_us() >= ui_art_clear_ts) {
    ui_art_clear_pending = 0;
    if (ui_art_pending_valid && ui_art_pending_ts <= ui_art_clear_ts)
      ui_art_pending_valid = 0;
    if (ui_art_current_valid) {
      log_printf("artwork: cover cleared by server");
      ui_art_clear_current(now_us());
      last_art_current_ts = ui_art_current_ts;
    }
    track_changed_pending = 0;
    art_grace_deadline_us = 0;
    ui_art_album[0] = 0;
  }
  /* Promote a completed transfer once its announce timestamp is reached
   * (usually already past: the decode finishes after the stamp). This is
   * the ONLY place ui_gx_set_art is called, so the blurred background and
   * the crisp thumbnail always come from the same decode. */
  if (ui_art_pending_valid && now_us() >= ui_art_pending_ts) {
    memcpy(ui_art_current, ui_art_pending, sizeof ui_art_current);
    ui_art_current_ts = ui_art_pending_ts;
    ui_art_current_valid = 1;
    ui_art_pending_valid = 0;
    if (ui_art_clear_pending && ui_art_clear_ts <= ui_art_current_ts)
      ui_art_clear_pending = 0; /* superseded by the newer image */
    ui_gx_set_art(ui_art_current, ARTWORK_PREVIEW_WIDTH,
                  ARTWORK_PREVIEW_HEIGHT);
    log_printf("artwork: cover resident (ts=%lld us)",
               (long long)ui_art_current_ts);
  }
  /* Artwork lifetime per artwork@v1: the resident image stays until an empty
   * announce takes effect, stream/end closes the artwork stream, or the
   * metadata moves to media the image cannot belong to. Music Assistant
   * delivers the announce a few ms BEFORE the metadata update (log: transfer
   * complete 8 ms ahead of metadata), so "album differs" alone evicts correct
   * covers. The image's own timestamp settles ownership: stamped within 2 s
   * of the new media's start, it belongs to that media. */
  if (ui_art_current_ts != last_art_current_ts && ui_art_current_valid) {
    last_art_current_ts = ui_art_current_ts;
    ui_art_update_album();
    track_changed_pending = 0;
    art_grace_deadline_us = 0;
  }
  if (track_changed_pending && now_us() >= art_grace_deadline_us) {
    if (ui_art_current_valid) {
      log_printf(
          "artwork: cleared stale cover (album changed, no new art in 3 s)");
      ui_art_clear_current(now_us());
      last_art_current_ts = ui_art_current_ts;
    }
    track_changed_pending = 0;
    art_grace_deadline_us = 0;
    ui_art_album[0] = 0;
  }
  if (ss.meta_cur.valid && ss.meta_cur.local_ts_us > last_meta_ts_us) {
    s64 meta_ts = ss.meta_cur.local_ts_us;
    last_meta_ts_us = meta_ts;
    if (ui_art_current_valid && !track_changed_pending) {
      int same_album = ui_art_album[0] && ss.meta_cur.album[0] &&
                       strcmp(ss.meta_cur.album, ui_art_album) == 0;
      int art_predates = ui_art_current_ts < meta_ts - 2000000;
      if (same_album || !art_predates) {
        ui_art_update_album(); /* cover belongs to this media: (re)bind */
      } else {
        track_changed_pending = 1;
        art_grace_deadline_us = now_us() + 3000000;
      }
    }
  }
}

/* Edge detector only - no on-screen beat counter. */
static u32 beat_seen;
static u32 peak_seen;

/* Out-channel hold: while a pairing window is open the spec requires
 * suspending server-driven output. Main thread only. */
static int pair_hold;

typedef struct {
  char url[256];
  char name[64];
  int allow_unpaired, auto_reconnect, latency_us, viz_color, disc_light;
  int buffer_ms;
  int ui_theme;
  int ui_mode;
  int screen_sleep_min;
  int disp_width, disp_shift_x, disp_shift_y;
  ui_settings_t ui; /* Track A appearance settings (settings.h) */
} config_t;

static config_t cfg = {
    "",
    "Wii Player",
    1,
    1,
    AUDIO_LATENCY_DEFAULT_US,
    1,
    1,
    AUDIO_BUF_DEFAULT_MS,
    UI_THEME_GREEN,
    UI_MODE_MODERN,
    5,
    0,
    0,
    0 /* disp_width, disp_shift_x, disp_shift_y */
};

#define CFG_PATH "sd:/apps/WiiSpin/config.txt"
#define CFG_TMP_PATH CFG_PATH ".tmp"
#define CFG_BAK_PATH CFG_PATH ".bak"

static void save_config(void) {
  FILE* f = fopen(CFG_TMP_PATH, "w");
  if (!f) {
    log_printf("config: could not write %s", CFG_TMP_PATH);
    return;
  }
  int ok =
      fprintf(
          f,
          "# WiiSpin configuration\n"
          "# Set server_url to your Sendspin WebSocket URL "
          "(ws://host:8927/sendspin).\n"
          "# latency_us      -> Wii DAC/DMA compensation (0 = MA delay is "
          "total)\n"
          "# ui_theme        -> green | amber | blue | mono | cyan | purple | "
          "rose\n"
          "# ui_mode         -> modern | retro\n"
          "# screen_sleep_min -> 0 = never, otherwise 1-60 minutes\n"
          "# viz_color       -> 1 colour spectrum bars, 0 plain ASCII\n"
          "# disc_light      -> 1 fade the disc-slot LED in time with the "
          "beat.\n"
          "#                    Theme, spectrum colour and LED are in the B "
          "menu.\n"
          "server_url=%s\nplayer_name=%s\n"
          "allow_unpaired=%d\nauto_reconnect=%d\nlatency_us=%d\nbuffer_ms=%d\n"
          "ui_theme=%s\nui_mode=%s\nviz_color=%d\ndisc_light=%d\nscreen_sleep_"
          "min=%d\n"
          "disp_width=%d\ndisp_shift_x=%d\ndisp_shift_y=%d\n",
          cfg.url, cfg.name, cfg.allow_unpaired, cfg.auto_reconnect,
          cfg.latency_us, cfg.buffer_ms, ui_theme_name(cfg.ui_theme),
          ui_mode_name(cfg.ui_mode), cfg.viz_color, cfg.disc_light,
          cfg.screen_sleep_min, cfg.disp_width, cfg.disp_shift_x,
          cfg.disp_shift_y) >= 0;
  if (settings_save(&cfg.ui, f) < 0) ok = 0;
  if (fflush(f) != 0) ok = 0;
  if (fclose(f) != 0) ok = 0;
  if (!ok) {
    remove(CFG_TMP_PATH);
    log_printf("config: failed while writing %s", CFG_TMP_PATH);
    return;
  }
  /* Same sequence as identity_save(): libfat rename is not assumed to
   * replace an existing destination, so move the old file aside first. */
  remove(CFG_BAK_PATH);
  rename(CFG_PATH, CFG_BAK_PATH);
  if (rename(CFG_TMP_PATH, CFG_PATH) != 0) {
    rename(CFG_BAK_PATH, CFG_PATH);
    remove(CFG_TMP_PATH);
    log_printf("config: rename to %s failed", CFG_PATH);
    return;
  }
  remove(CFG_BAK_PATH);
}

static int parse_config_int(const char* v, int* out) {
  char* end;
  errno = 0;
  long n = strtol(v, &end, 10);
  int parsed = end != v;
  while (*end == ' ' || *end == '\t') end++;
  if (!parsed || *end || errno == ERANGE || n < INT_MIN || n > INT_MAX)
    return 0;
  *out = (int)n;
  return 1;
}

static void config_string(char* dst, size_t cap, const char* v,
                          const char* key) {
  size_t n = strlen(v);
  if (n >= cap) {
    log_printf("config: %s is too long; keeping the previous value", key);
    return;
  }
  memcpy(dst, v, n + 1);
}

static int config_int(const char* v, int* dst, const char* key) {
  int parsed;
  if (!parse_config_int(v, &parsed)) {
    log_printf("config: invalid integer for %s; keeping the previous value",
               key);
    return 0;
  }
  *dst = parsed;
  return 1;
}

static void config_bool(const char* v, int* dst, const char* key) {
  int parsed;
  if (!parse_config_int(v, &parsed) || (parsed != 0 && parsed != 1)) {
    log_printf("config: expected 0 or 1 for %s; keeping the previous value",
               key);
    return;
  }
  *dst = parsed;
}

/* Parse one config file into cfg. Returns the number of recognised keys, or
 * -1 when the file cannot be opened. Unknown keys are ignored, not counted,
 * so a file of pure garbage reports 0 and can be told apart from a good one. */
static int config_read(const char* path) {
  FILE* f = fopen(path, "r");
  if (!f) return -1;
  int keys = 0;
  char line[512];
  while (fgets(line, sizeof line, f)) {
    char* eq = strchr(line, '=');
    if (!eq || line[0] == '#') continue;
    *eq = 0;
    char *k = line, *v = eq + 1;
    v[strcspn(v, "\r\n")] = 0;
    if (!strcmp(k, "server_url")) {
      if (!strcmp(v, "auto")) {
        cfg.url[0] = 0;
        log_printf(
            "config: automatic discovery removed; enter server_url in Setup");
      } else {
        config_string(cfg.url, sizeof cfg.url, v, k);
      }
    } else if (!strcmp(k, "player_name"))
      config_string(cfg.name, sizeof cfg.name, v, k);
    else if (!strcmp(k, "allow_unpaired"))
      config_bool(v, &cfg.allow_unpaired, k);
    else if (!strcmp(k, "auto_reconnect"))
      config_bool(v, &cfg.auto_reconnect, k);
    else if (!strcmp(k, "latency_us"))
      config_int(v, &cfg.latency_us, k);
    else if (!strcmp(k, "buffer_ms"))
      config_int(v, &cfg.buffer_ms, k);
    else if (!strcmp(k, "ui_theme"))
      cfg.ui_theme = ui_theme_parse(v);
    else if (!strcmp(k, "ui_mode")) {
      int mode = ui_mode_parse(v);
      if (mode < 0)
        log_printf("config: invalid ui_mode; keeping the previous value");
      else
        cfg.ui_mode = mode;
    } else if (!strcmp(k, "viz_color"))
      config_bool(v, &cfg.viz_color, k);
    else if (!strcmp(k, "disc_light"))
      config_bool(v, &cfg.disc_light, k);
    else if (!strcmp(k, "screen_sleep_min"))
      config_int(v, &cfg.screen_sleep_min, k);
    else if (!strcmp(k, "disp_width"))
      config_int(v, &cfg.disp_width, k);
    else if (!strcmp(k, "disp_shift_x"))
      config_int(v, &cfg.disp_shift_x, k);
    else if (!strcmp(k, "disp_shift_y"))
      config_int(v, &cfg.disp_shift_y, k);
    else if (settings_try_parse(k, v, &cfg.ui)) {
      /* Track A appearance key, handled by the settings registry */
    } else
      continue; /* unknown key: do not count it */
    keys++;
  }
  fclose(f);
  return keys;
}

/* Load config.txt, falling back to config.txt.bak when the primary is missing
 * or holds no recognised keys - the shape an interrupted write leaves behind.
 * A primary with at least one good key is kept, because a hand-written minimal
 * config is valid and must not be overwritten by a stale backup. Mirrors
 * identity_load(): the recovered file is promoted, then rewritten cleanly. */
static void load_config(void) {
  settings_defaults(&cfg.ui);
  int keys = config_read(CFG_PATH);
  int recovered = 0;
  if (keys <= 0) {
    int bak = config_read(CFG_BAK_PATH);
    if (bak > 0) {
      keys = bak;
      recovered = 1;
      log_printf("config: primary unusable, recovered %d keys from %s", bak,
                 CFG_BAK_PATH);
    }
  }
  settings_finalize_load(&cfg.ui, cfg.ui_theme, cfg.viz_color);
  if (cfg.latency_us < 0) cfg.latency_us = 0;
  if (cfg.latency_us > AUDIO_LATENCY_MAX_US)
    cfg.latency_us = AUDIO_LATENCY_MAX_US;
  if (cfg.buffer_ms < AUDIO_BUF_MIN_MS) cfg.buffer_ms = AUDIO_BUF_MIN_MS;
  if (cfg.buffer_ms > AUDIO_BUF_MAX_MS) cfg.buffer_ms = AUDIO_BUF_MAX_MS;
  if (cfg.screen_sleep_min < 0) cfg.screen_sleep_min = 0;
  if (cfg.screen_sleep_min > 60) cfg.screen_sleep_min = 60;
  /* Operator-intent bounds only - the same limits display_clamp() applies.
   * The 720-sample raster limit stays in display_apply(); never fold it back
   * into the stored setting. This must run BEFORE the recovery early-return
   * below: a promoted config.txt.bak otherwise keeps unclamped values and
   * save_config() writes them straight back. */
  if (cfg.disp_width < DISPLAY_WIDTH_MIN) cfg.disp_width = DISPLAY_WIDTH_MIN;
  if (cfg.disp_width > DISPLAY_WIDTH_MAX) cfg.disp_width = DISPLAY_WIDTH_MAX;
  if (cfg.disp_shift_x < DISPLAY_SHIFT_MIN)
    cfg.disp_shift_x = DISPLAY_SHIFT_MIN;
  if (cfg.disp_shift_x > DISPLAY_SHIFT_MAX)
    cfg.disp_shift_x = DISPLAY_SHIFT_MAX;
  if (cfg.disp_shift_y < DISPLAY_Y_MIN) cfg.disp_shift_y = DISPLAY_Y_MIN;
  if (cfg.disp_shift_y > DISPLAY_Y_MAX) cfg.disp_shift_y = DISPLAY_Y_MAX;
  if (recovered) {
    remove(CFG_PATH);
    if (rename(CFG_BAK_PATH, CFG_PATH) != 0)
      log_printf("config: could not promote %s; rewriting", CFG_BAK_PATH);
    save_config();
    return;
  }
  /* -1 = no file yet (first boot), 0 = empty/garbage with no backup. */
  if (keys <= 0) save_config();
}

static u32 stack_free_bytes(void) {
  u32 i = 0;
  while (i < NET_STACK_SZ && net_stack[i] == STACK_FILL) i++;
  return i;
}

/* Returns 0 = started, 2 = URL not configured, -1 = startup error. */
static int start_session(void) {
  if (net_thread_started) {
    if (!ss.thread_done) {
      log_printf("reconnect: previous network thread is still running");
      return -1;
    }
    if (LWP_JoinThread(net_tid, NULL) != 0) {
      log_printf("reconnect: could not join previous network thread");
      return -1;
    }
    net_thread_started = 0;
  }
  if (!cfg.url[0]) {
    ss.state = SS_FAILED;
    ss.thread_done = 1;
    snprintf(ss.status, sizeof ss.status, "Set server URL in Setup");
    return 2;
  }
  flush_deferred_saves();
  snprintf(ss.url, sizeof ss.url, "%s", cfg.url);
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
  ss.cmd_state_refresh = 0;
  pair_hold = 0;
  snprintf(ss.status, sizeof ss.status, "Connecting...");
  audio_set_gain(ss.volume, ss.muted);
  memset(net_stack, STACK_FILL, NET_STACK_SZ);
  log_printf("net thread start, stack %d KB, url %s", NET_STACK_SZ / 1024,
             ss.url);
  if (LWP_CreateThread(&net_tid, sendspin_thread, &ss, net_stack, NET_STACK_SZ,
                       65) != 0) {
    ss.state = SS_FAILED;
    ss.thread_done = 1;
    snprintf(ss.status, sizeof ss.status, "Could not start network thread");
    log_printf("FATAL: could not create network thread");
    return -1;
  }
  net_thread_started = 1;
  return 0;
}

static s64 backoff_us(int attempts) {
  int e = attempts > 6 ? 6 : attempts;
  s64 ms = 1000LL << e;
  if (ms > 60000) ms = 60000;
  return (ms + (gettick() % 500)) * 1000;
}

static void apply_ui_settings(void) {
  disc_led_set_brightness(settings_led_percent(cfg.ui.led_brightness));
  disc_led_set_decay(settings_decay_percent(cfg.ui.led_decay));
  osd_hold_us = (s64)settings_osd_seconds(cfg.ui.osd_seconds) * 1000000;
  ui_set_retro_opts(cfg.ui.r_show_level, cfg.ui.r_show_beat,
                    cfg.ui.r_show_album);
  ui_set_retro_spectrum(cfg.ui.r_spectrum);
  /* Legacy mirror: r_spectrum now owns the style, but cfg.viz_color stays
   * meaningful as the colour axis for anything still reading it. */
  cfg.viz_color =
      (cfg.ui.r_spectrum == RSPEC_COLOUR || cfg.ui.r_spectrum == RSPEC_BLOCKS);
  ui_set_viz_color(cfg.viz_color);
  s64 fall_us = (cfg.ui.m_peak_fall == FALL_SLOW)   ? 1200000
                : (cfg.ui.m_peak_fall == FALL_FAST) ? 350000
                                                    : 700000;
  viz_set_peak_fall_us(fall_us);
}
/* One handler for every Track A appearance knob: cycle or toggle the value,
 * persist it, push it to the renderers, and name it in the OSD chip. Presets
 * are handled up front: they apply a bundle of knobs at once, so they don't
 * fit the single-target cycle/toggle path below. */
static void apply_appearance_setting(int id, int dir, char* msg, size_t cap,
                                     s64* until) {
  if (id == SET_M_PRESET || id == SET_R_PRESET) {
    static const char* names[PRESET_COUNT] = {"Showcase", "Calm", "Minimal"};
    int p = (id == SET_M_PRESET) ? settings_detect_modern_preset(&cfg.ui)
                                 : settings_detect_retro_preset(&cfg.ui);
    if (p < 0)
      p = (dir > 0) ? PRESET_SHOWCASE : PRESET_MINIMAL;
    else
      p = (p + dir + PRESET_COUNT) % PRESET_COUNT;
    if (id == SET_M_PRESET)
      settings_apply_modern_preset(&cfg.ui, p);
    else
      settings_apply_retro_preset(&cfg.ui, p);
    apply_ui_settings();
    cfg_save_defer();
    snprintf(msg, cap, "%s preset: %s", id == SET_M_PRESET ? "Modern" : "Retro",
             names[p]);
    *until = now_us() + osd_hold_us;
    return;
  }
  const char* label = "Appearance";
  int* target = 0;
  int count = 0;
  int is_toggle = 0;
  switch (id) {
    case SET_M_SPECTRUM:
      target = &cfg.ui.m_spectrum;
      count = MSPEC_COUNT;
      label = "Modern spectrum";
      break;
    case SET_R_SPECTRUM:
      target = &cfg.ui.r_spectrum;
      count = RSPEC_COUNT;
      label = "Retro spectrum";
      break;
    case SET_LED_SOURCE:
      target = &cfg.ui.led_source;
      count = LEDS_COUNT;
      label = "LED source";
      break;
    case SET_SAVER_STYLE:
      target = &cfg.ui.saver_style;
      count = SAVER_COUNT;
      label = "Screen saver";
      break;
    case SET_M_BACKGROUND:
      target = &cfg.ui.m_background;
      count = BG_COUNT;
      label = "Background";
      break;
    case SET_M_PANEL:
      target = &cfg.ui.m_panel;
      count = PANEL_COUNT;
      label = "Panel opacity";
      break;
    case SET_M_PEAK_FALL:
      target = &cfg.ui.m_peak_fall;
      count = FALL_COUNT;
      label = "Peak fall";
      break;
    case SET_M_PEAK_CAPS:
      target = &cfg.ui.m_peak_caps;
      is_toggle = 1;
      label = "Peak caps";
      break;
    case SET_M_SHOW_INFO:
      target = &cfg.ui.m_show_info;
      is_toggle = 1;
      label = "Artist row";
      break;
    case SET_M_SHOW_ALBUM:
      target = &cfg.ui.m_show_album;
      is_toggle = 1;
      label = "Album row";
      break;
    case SET_R_SHOW_LEVEL:
      target = &cfg.ui.r_show_level;
      is_toggle = 1;
      label = "Retro level row";
      break;
    case SET_R_SHOW_BEAT:
      target = &cfg.ui.r_show_beat;
      is_toggle = 1;
      label = "Retro beat";
      break;
    case SET_R_SHOW_ALBUM:
      target = &cfg.ui.r_show_album;
      is_toggle = 1;
      label = "Retro album row";
      break;
    default:
      return;
  }
  if (is_toggle)
    *target = !*target;
  else
    *target = (*target + dir + count) % count;
  apply_ui_settings();
  cfg_save_defer();
  char val[32];
  settings_format_value(id, *target, val, sizeof val);
  snprintf(msg, cap, "%s %s", label, val);
  *until = now_us() + osd_hold_us;
}

static void do_volume(int delta, char* msg, size_t cap, s64* until) {
  int v = ss.volume + delta;
  if (v < 0) v = 0;
  if (v > 100) v = 100;
  if (v == ss.volume) return;
  ss.volume = v;
  if (!pair_hold) audio_set_gain(v, ss.muted);
  if (!ss.thread_done)
    ss.cmd_volume = v;
  else {
    id.volume = v;
    id_save_defer();
  }
  snprintf(msg, cap, "Volume %d%%", v);
  *until = now_us() + osd_hold_us;
  osd_show(UI_OSD_VOLUME, v);
}

static void do_mute(char* msg, size_t cap, s64* until) {
  int m = !ss.muted;
  ss.muted = m;
  if (!pair_hold) audio_set_gain(ss.volume, m);
  if (!ss.thread_done)
    ss.cmd_mute = m;
  else {
    id.muted = m;
    id_save_defer();
  }
  snprintf(msg, cap, "%s", m ? "Muted" : "Unmuted");
  *until = now_us() + osd_hold_us;
  osd_show(UI_OSD_MUTE, m);
}

static void do_delay(int delta, char* msg, size_t cap, s64* until) {
  int d = ss.output_delay_ms + delta;
  if (d < 0) d = 0;
  if (d > 5000) d = 5000;
  if (d == ss.output_delay_ms) return;
  int old = ss.output_delay_ms;
  ss.output_delay_ms = d;
  audio_shift_targets((s64)(old - d) * 1000);
  log_printf("menu output delay %d -> %d ms", old, d);
  if (!ss.thread_done)
    ss.cmd_delay = d;
  else {
    id.output_delay_ms = d;
    id_save_defer();
  }
  snprintf(msg, cap, "Output delay %d ms", d);
  *until = now_us() + osd_hold_us;
  osd_show(UI_OSD_DELAY, d);
}

static void do_latency(int delta, char* msg, size_t cap, s64* until) {
  int us = cfg.latency_us + delta;
  if (us < 0) us = 0;
  if (us > AUDIO_LATENCY_MAX_US) us = AUDIO_LATENCY_MAX_US;
  if (us == cfg.latency_us) return;
  cfg.latency_us = us;
  audio_set_latency_us(us);
  cfg_save_defer();
  snprintf(msg, cap, "Wii latency %d.%03d ms", us / 1000, us % 1000);
  *until = now_us() + osd_hold_us;
}

static void do_buffer(int delta, char* msg, size_t cap, s64* until) {
  int ms = cfg.buffer_ms + delta;
  if (ms < AUDIO_BUF_MIN_MS) ms = AUDIO_BUF_MIN_MS;
  if (ms > AUDIO_BUF_MAX_MS) ms = AUDIO_BUF_MAX_MS;
  if (ms == cfg.buffer_ms) return;
  cfg.buffer_ms = ms;
  audio_set_buffer_ms(ms);
  cfg_save_defer();
  /* min_buffer_ms goes out now; buffer_capacity only on the next hello,
   * so arm a debounced reconnect to re-advertise the new depth. Without
   * this, shrinking below the server's in-flight send-ahead drops chunks
   * (CAPACITY) until the operator reconnects by hand. */
  if (!ss.thread_done) ss.cmd_state_refresh = 1;
  buffer_reconnect_due = now_us() + SAVE_DEBOUNCE_US;
  log_printf("menu buffer %d ms (%lu B)", ms,
             (unsigned long)audio_bytes_for_ms(ms));
  snprintf(msg, cap, "Buffer %d ms - reconnecting to apply", ms);
  *until = now_us() + 3000000;
}

static void do_screen_sleep(int delta, char* msg, size_t cap, s64* until) {
  int minutes = cfg.screen_sleep_min + delta;
  if (minutes < 0) minutes = 0;
  if (minutes > 60) minutes = 60;
  if (minutes == cfg.screen_sleep_min) return;
  cfg.screen_sleep_min = minutes;
  cfg_save_defer();
  if (minutes)
    snprintf(msg, cap, "Screen sleep after %d minute%s", minutes,
             minutes == 1 ? "" : "s");
  else
    snprintf(msg, cap, "Screen sleep disabled");
  *until = now_us() + osd_hold_us;
}

static int edit_config_string(const char* title, char* value, size_t cap,
                              int required, char* msg, size_t msg_cap,
                              s64* until) {
  char old[256];
  if (cap > sizeof old) return 0;
  snprintf(old, sizeof old, "%s", value);
  int rc = ui_edit_text(title, value, cap, cfg.screen_sleep_min);
  if (rc <= 0) return 0;
  int url_prefix_only =
      title && !strcmp(title, "SERVER URL") && !strcmp(value, "ws://");
  int url_placeholder =
      title && !strcmp(title, "SERVER URL") && strchr(value, '*') != NULL;
  if (required && (!value[0] || url_prefix_only || url_placeholder)) {
    int empty = !value[0];
    snprintf(value, cap, "%s", old);
    if (empty)
      snprintf(msg, msg_cap, "%s cannot be empty", title);
    else if (url_placeholder)
      snprintf(msg, msg_cap, "Replace * with the Music Assistant server IP");
    else
      snprintf(msg, msg_cap, "Enter a host after ws://");
    *until = now_us() + 3000000;
    return 0;
  }
  if (!strcmp(old, value)) return 0;
  cfg_save_defer();
  return 1;
}

static void request_reconnect(int* manual, s64* next_try) {
  /* Any reconnect re-advertises capacity, so a pending buffer reconnect is
   * now redundant. Clearing it here covers every caller. */
  buffer_reconnect_due = 0;
  *manual = 1;
  if (!ss.thread_done) {
    ss.stop_req = 1;
    *next_try = 0;
  } else {
    *next_try = now_us();
  }
}

static void do_ui_mode(int dir, char* msg, size_t cap, s64* until) {
  int mode = (ui_mode_get() + dir + UI_MODE_COUNT) % UI_MODE_COUNT;
  if (ui_set_mode(mode) < 0) {
    log_printf(
        "ui: modern mode requested but GX initialization is unavailable");
    snprintf(msg, cap, "Modern UI unavailable; staying in Retro mode");
    *until = now_us() + 3000000;
    return;
  }
  cfg.ui_mode = mode;
  cfg_save_defer();
  ui_clear();
  /* Sync the global theme to the newly-active mode's stored theme so the
   * screen doesn't keep the previous mode's accent colour. */
  ui_set_theme(mode == UI_MODE_MODERN ? cfg.ui.m_theme : cfg.ui.r_theme);
  ui_retheme_menu();
  log_printf("ui mode -> %s", ui_mode_name(mode));
  snprintf(msg, cap, "UI mode: %s", ui_mode_name(mode));
  *until = now_us() + osd_hold_us;
}

static void do_pair_toggle(char* msg, size_t cap, s64* until) {
  if (ss.thread_done) {
    snprintf(msg, cap, "Connect to the server before pairing");
  } else if (ss.pair.ui_window) {
    ss.cmd_pair_cancel = 1;
    snprintf(msg, cap, "Closing the pairing window");
  } else {
    ss.cmd_pair_open = 1;
    snprintf(msg, cap, "Opening the pairing window");
  }
  log_printf("pairing gesture: %s", msg);
  *until = now_us() + 4000000;
}

static void do_stats(const viz_view_t* vv, char* msg, size_t cap, s64* until) {
  audio_stats_t a;
  audio_get_stats(&a);
  log_printf(
      "USER STATS: dma=%lu q=%lu/%lu played=%lu lateF=%lu gap=%lu und=%lu",
      (unsigned long)a.dma_calls, (unsigned long)a.queued_bytes,
      (unsigned long)a.queued_chunks, (unsigned long)a.played_chunks,
      (unsigned long)a.late_frames, (unsigned long)a.gap_frames,
      (unsigned long)a.underrun_frames);
  log_printf(
      "USER STATS: drops L=%lu A=%lu O=%lu C=%lu | viz rx=%lu drop=%lu "
      "late=%lu",
      (unsigned long)ss.drop_late, (unsigned long)ss.drop_ahead,
      (unsigned long)ss.drop_order, (unsigned long)ss.drop_cap,
      (unsigned long)vv->rx, (unsigned long)vv->dropped,
      (unsigned long)vv->late);
  log_printf(
      "USER STATS: led_built=%d led_ready=%d led_on=%d url=%s dly=%d lat=%d",
      disc_led_available(), disc_led_ready(), disc_led_enabled(), cfg.url,
      ss.output_delay_ms, audio_get_latency_us());
  log_printf(
      "USER STATS: pair_window=%d pair_state=%d hold=%d staged=%d theme=%s "
      "mode=%s art=%d",
      ss.pair.ui_window, ss.pair.ui_state, pair_hold, ss.psk_staged,
      ui_theme_name(ui_theme_get()), ui_mode_name(ui_mode_get()),
      ss.artwork_role);
  log_printf("USER STATS: art_ready=%d art_role=%d art_valid=%d art_ts=%lld",
             ui_gx_art_ready(), ss.artwork_role, ui_art_current_valid,
             (long long)ui_art_current_ts);
  log_printf(
      "USER STATS: stk=%lu heap=%lu", (unsigned long)stack_free_bytes(),
      (unsigned long)((char*)SYS_GetArena1Hi() - (char*)SYS_GetArena1Lo()));
  log_flush();
  snprintf(msg, cap, "Stats written to log.txt");
  *until = now_us() + 3000000;
}

int main(void) {
  VIDEO_Init();
  WPAD_Init();
  WPAD_SetDataFormat(WPAD_CHAN_0, WPAD_FMT_BTNS_ACC_IR);
  WPAD_SetVRes(WPAD_CHAN_0, 640, 480);
  rmode_obj = *VIDEO_GetPreferredMode(NULL);
  rmode = &rmode_obj;
  CONF_Init();
  xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
  display_init(rmode, xfb);
  CON_Init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight,
           rmode->fbWidth * VI_DISPLAY_PIX_SZ);
  VIDEO_Configure(rmode);
  VIDEO_SetNextFramebuffer(xfb);
  VIDEO_SetBlack(FALSE);
  VIDEO_Flush();
  VIDEO_WaitVSync();
  if (rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();
  ui_init(UI_THEME_GREEN, 1);
  ui_clear();
  ui_boot(1, "WiiSpin %s", WIISPIN_VERSION);
  ui_boot(4, "Starting up...");
  if (!fatInitDefault()) {
    ui_boot(4, "SD card / FAT init failed. Insert the card, HOME to exit.");
    for (;;) {
      VIDEO_WaitVSync();
      WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) return 0;
    }
  }
  log_open();
  log_printf("video: fb %dx%d, vi %dx%d origin %d,%d, console aspect %s",
             rmode->fbWidth, rmode->efbHeight, rmode->viWidth, rmode->viHeight,
             rmode->viXOrigin, rmode->viYOrigin,
             CONF_GetAspectRatio() == CONF_ASPECT_16_9 ? "16:9" : "4:3");
  load_config();
  apply_ui_settings();
  {
    display_cfg_t d;
    d.width = cfg.disp_width;
    d.shift_x = cfg.disp_shift_x;
    d.shift_y = cfg.disp_shift_y;
    display_set(&d);
    display_apply();
    char geo[96];
    display_geometry(geo, sizeof geo);
    log_printf("display: %s", geo);
  }
  viz_init();
  ui_init(cfg.ui_theme, cfg.viz_color);
  if (ui_gx_init(rmode, xfb) < 0) {
    log_printf("ui: GX initialization failed; using Retro mode");
    cfg.ui_mode = UI_MODE_RETRO;
  }
  if (ui_set_mode(cfg.ui_mode) < 0) {
    log_printf("ui: requested mode unavailable; using Retro mode");
    cfg.ui_mode = UI_MODE_RETRO;
    ui_set_mode(UI_MODE_RETRO);
  }
  /* ui_init() seeded the theme from the legacy ui_theme key; re-apply the
   * active mode's own theme so per-mode themes (including Auto) take effect
   * on first load instead of waiting for a manual toggle. */
  ui_set_theme(ui_mode_is_modern() ? cfg.ui.m_theme : cfg.ui.r_theme);
  log_printf("build %s: modern/retro UI, artwork, controller, pairing",
             WIISPIN_VERSION);
  log_printf(
      "config: url=%s latency_us=%d ui_theme=%s ui_mode=%s viz_color=%d "
      "disc_light=%d",
      cfg.url, cfg.latency_us, ui_theme_name(cfg.ui_theme),
      ui_mode_name(cfg.ui_mode), cfg.viz_color, cfg.disc_light);
  if (cfg.disc_light && disc_led_available()) disc_led_init();
  disc_led_set_enabled(cfg.disc_light);
  if (!disc_led_available())
    log_printf("disc led: unavailable on this platform");
  else if (!cfg.disc_light)
    log_printf("disc led: off; enable it from the B menu");
  ui_boot(4, "Collecting entropy for the device key...");
  rand_init();
  if (identity_load(&id) < 0) {
    log_printf("FATAL: identity storage error");
    log_flush();
    ui_boot(4, "Identity storage error on SD card. HOME to exit.");
    for (;;) {
      VIDEO_WaitVSync();
      WPAD_ScanPads();
      if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) {
        disc_led_shutdown();
        log_close();
        return 0;
      }
    }
  }
  log_printf("identity: client_id=%s pairings=%d vol=%d muted=%d delay=%d",
             id.client_id, id.npairings, id.volume, id.muted,
             id.output_delay_ms);
  audio_init();
  audio_set_latency_us(cfg.latency_us);
  audio_set_buffer_ms(cfg.buffer_ms);
  for (;;) {
    ui_boot(4, "Initializing network (DHCP)...");
    if (dhcp_start() == 0) {
      s64 deadline = now_us() + DHCP_TIMEOUT_US;
      int timed_out = 0;
      for (;;) {
        VIDEO_WaitVSync();
        WPAD_ScanPads();
        if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) {
          exit_during_network_init();
          return 0;
        }
        if (dhcp_done) break;
        if (!timed_out && now_us() >= deadline) {
          timed_out = 1;
          ui_boot(4, "Network init stuck.   HOME returns to menu.");
          log_printf("network: DHCP worker exceeded %lu second deadline",
                     (unsigned long)(DHCP_TIMEOUT_US / 1000000));
          log_flush();
        }
        disc_led_tick();
        log_pump();
      }
      if (dhcp_join() < 0) return_to_menu();
      log_printf("if_config rc=%d ip=%s mask=%s gw=%s", dhcp_result, dhcp_ip,
                 dhcp_mask, dhcp_gateway);
      if (dhcp_result >= 0 && dhcp_ip[0] && strcmp(dhcp_ip, "0.0.0.0") != 0) {
        snprintf(ip_str, sizeof ip_str, "%s", dhcp_ip);
        if (dhcp_mask[0] && strcmp(dhcp_mask, "0.0.0.0") != 0)
          snprintf(netmask_str, sizeof netmask_str, "%s", dhcp_mask);
        break;
      }
    }
    ui_boot(4, "Network init failed.   A = retry,   HOME = exit.");
    for (;;) {
      VIDEO_WaitVSync();
      WPAD_ScanPads();
      u32 buttons = WPAD_ButtonsDown(0);
      if (buttons & WPAD_BUTTON_HOME) {
        exit_during_network_init();
        return 0;
      }
      if (buttons & WPAD_BUTTON_A) break;
      disc_led_tick();
      log_pump();
    }
  }
  ui_clear();
  int initial_start = start_session();
  if (initial_start == 2) ui_open_server_setup();
  int attempts = initial_start < 0 ? 1 : 0;
  int manual = 0, was_ready = 0, user_exit = 0;
  int waiting_for_server = initial_start == 2;
  s64 next_try = initial_start < 0 ? now_us() + backoff_us(attempts) : 0;
  u32 frame = 0, last_dma = 0, stack_low = NET_STACK_SZ, heap_low = 0xFFFFFFFFu;
  u32 heap_free = 0, stk = NET_STACK_SZ;
  char msg[120] = "";
  s64 msg_until = 0;
  s64 last_activity_us = now_us();
  int screen_sleeping = 0;
  viz_view_t vv;
  memset(&vv, 0, sizeof vv);
  for (;;) {
    WPAD_ScanPads();
    u32 down = WPAD_ButtonsDown(0);
    int dirty = 0;
    if (down) {
      last_activity_us = now_us();
      if (screen_sleeping) {
        VIDEO_SetBlack(FALSE);
        VIDEO_Flush();
        screen_sleeping = 0;
        ui_clear();
        dirty = 1;
        down = 0; /* the press that wakes the screen only wakes it */
      }
    }
    WPADData* wpad = WPAD_Data(0);
    int pointer_x = wpad ? wpad->ir.x : 0;
    int pointer_y = wpad ? wpad->ir.y : 0;
    int pointer_valid = wpad && wpad->ir.valid && pointer_x >= 0 &&
                        pointer_x < 640 && pointer_y >= 0 && pointer_y < 480;
    /* Redraw at full rate while pointing: the 20 Hz idle cadence is what made
     * the cursor look jumpy next to the 60 Hz calibration screen. */
    if (ui_mode_is_modern() && pointer_valid) dirty = 1;
    u32 held = WPAD_ButtonsHeld(0);
    u32 act = ui_input(down, held, ss.pair.code_packed, &ss, pointer_valid,
                       pointer_x, pointer_y);
    if (act & UI_DIRTY) dirty = 1;
    if (act & UI_HOME_OPEN) {
      quick_menu_muted = 1;
      audio_set_gain(0, 1);
      dirty = 1;
      log_printf("quick menu opened");
    }
    if (act & UI_HOME_CANCEL) {
      quick_menu_muted = 0;
      audio_set_gain(pair_hold ? 0 : ss.volume, pair_hold || ss.muted);
      dirty = 1;
    }
    if (act & UI_EXIT) {
      user_exit = 1;
      ss.stop_req = 1;
      log_printf("exit to Wii menu confirmed");
    }
    if (act & UI_VOL_UP) {
      do_volume(5, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_VOL_DOWN) {
      do_volume(-5, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_MUTE) {
      do_mute(msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_DELAY_UP) {
      do_delay(10, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_DELAY_DOWN) {
      do_delay(-10, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_LAT_UP) {
      do_latency(250, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_LAT_DOWN) {
      do_latency(-250, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_BUF_UP) {
      do_buffer(AUDIO_BUF_STEP_MS, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_BUF_DOWN) {
      do_buffer(-AUDIO_BUF_STEP_MS, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_SLEEP_UP) {
      do_screen_sleep(1, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_SLEEP_DOWN) {
      do_screen_sleep(-1, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_TOGGLE_UNPAIRED) {
      cfg.allow_unpaired = !cfg.allow_unpaired;
      cfg_save_defer();
      snprintf(msg, sizeof msg, "Unpaired playback %s",
               cfg.allow_unpaired ? "allowed" : "disabled");
      msg_until = now_us() + 2500000;
      request_reconnect(&manual, &next_try);
      dirty = 1;
    }
    if (act & UI_TOGGLE_RECONNECT) {
      cfg.auto_reconnect = !cfg.auto_reconnect;
      cfg_save_defer();
      snprintf(msg, sizeof msg, "Automatic reconnect %s",
               cfg.auto_reconnect ? "enabled" : "disabled");
      msg_until = now_us() + 2500000;
      dirty = 1;
    }
    if (act & UI_EDIT_URL) {
      dirty = 1;
      int changed = edit_config_string("SERVER URL", cfg.url, sizeof cfg.url, 1,
                                       msg, sizeof msg, &msg_until);
      last_activity_us = now_us();
      if (changed) {
        snprintf(msg, sizeof msg, "Server URL saved; reconnecting");
        msg_until = now_us() + 3000000;
        request_reconnect(&manual, &next_try);
      }
    }
    if (act & UI_EDIT_NAME) {
      dirty = 1;
      int changed = edit_config_string("PLAYER NAME", cfg.name, sizeof cfg.name,
                                       1, msg, sizeof msg, &msg_until);
      last_activity_us = now_us();
      if (changed) {
        snprintf(msg, sizeof msg, "Player name saved; reconnecting");
        msg_until = now_us() + 3000000;
        request_reconnect(&manual, &next_try);
      }
    }
    if (act & UI_MODE_NEXT) {
      do_ui_mode(1, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_MODE_PREV) {
      do_ui_mode(-1, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_SETTING_ADJUST) {
      int id, dir;
      if (ui_setting_take(&id, &dir)) {
        switch (id) {
          case SET_M_THEME:
          case SET_R_THEME: {
            int* t = (id == SET_M_THEME) ? &cfg.ui.m_theme : &cfg.ui.r_theme;
            *t = (*t + dir + UI_THEME_COUNT) % UI_THEME_COUNT;
            if ((ui_mode_is_modern() && id == SET_M_THEME) ||
                (!ui_mode_is_modern() && id == SET_R_THEME)) {
              ui_set_theme(*t);
              ui_clear();
            }
            cfg_save_defer();
            char val[32];
            settings_format_value(id, *t, val, sizeof val);
            snprintf(msg, sizeof msg, "%s theme: %s",
                     id == SET_M_THEME ? "Modern" : "Retro", val);
            msg_until = now_us() + osd_hold_us;
            break;
          }
          case SET_VIZ_COLOR:
            cfg.viz_color = !cfg.viz_color;
            ui_set_viz_color(cfg.viz_color);
            cfg_save_defer();
            char val_v[32];
            settings_format_value(id, cfg.viz_color, val_v, sizeof val_v);
            snprintf(msg, sizeof msg, "Spectrum %s", val_v);
            msg_until = now_us() + osd_hold_us;
            break;
          case SET_DISC_LIGHT:
            cfg.disc_light = !cfg.disc_light;
            if (cfg.disc_light) disc_led_init();
            disc_led_set_enabled(cfg.disc_light);
            cfg_save_defer();
            char val_d[32];
            settings_format_value(id, cfg.disc_light, val_d, sizeof val_d);
            snprintf(msg, sizeof msg, "Disc-slot LED %s", val_d);
            msg_until = now_us() + osd_hold_us;
            break;
          case SET_M_PRESET:
          case SET_R_PRESET:
          case SET_SAVER_STYLE:
          case SET_LED_SOURCE:
          case SET_R_SPECTRUM:
          case SET_M_SPECTRUM:
          case SET_M_BACKGROUND:
          case SET_M_PANEL:
          case SET_M_PEAK_FALL:
          case SET_M_PEAK_CAPS:
          case SET_M_SHOW_INFO:
          case SET_M_SHOW_ALBUM:
          case SET_R_SHOW_LEVEL:
          case SET_R_SHOW_BEAT:
          case SET_R_SHOW_ALBUM:
            apply_appearance_setting(id, dir, msg, sizeof msg, &msg_until);
            break;
          case SET_LED_BRIGHTNESS:
          case SET_LED_DECAY:
          case SET_OSD_SECONDS: {
            int* v = (id == SET_LED_BRIGHTNESS) ? &cfg.ui.led_brightness
                     : (id == SET_LED_DECAY)    ? &cfg.ui.led_decay
                                                : &cfg.ui.osd_seconds;
            int max = (id == SET_LED_BRIGHTNESS) ? LEDB_COUNT
                      : (id == SET_LED_DECAY)    ? LEDD_COUNT
                                                 : OSD_COUNT;
            *v = (*v + dir + max) % max;
            apply_ui_settings();
            cfg_save_defer();
            char val_s[32];
            settings_format_value(id, *v, val_s, sizeof val_s);
            const char* name = (id == SET_LED_BRIGHTNESS) ? "LED brightness"
                               : (id == SET_LED_DECAY)    ? "LED decay"
                                                          : "OSD duration";
            snprintf(msg, sizeof msg, "%s %s", name, val_s);
            msg_until = now_us() + osd_hold_us;
            break;
          }
        }
      }
      dirty = 1;
    }
    if (act & UI_LED_TEST) {
      disc_led_test();
      snprintf(msg, sizeof msg, "LED test: %s",
               disc_led_ready() ? "1 s pulse" : "unavailable");
      msg_until = now_us() + 3000000;
      dirty = 1;
    }
    if (act & UI_CALIBRATE) {
      if (!ui_mode_is_modern()) {
        snprintf(msg, sizeof msg, "Calibration needs the Modern UI");
      } else {
        int saved = display_calibrate(cfg.screen_sleep_min);
        display_cfg_t d;
        display_get(&d);
        last_activity_us = now_us();
        if (saved) {
          cfg.disp_width = d.width;
          cfg.disp_shift_x = d.shift_x;
          cfg.disp_shift_y = d.shift_y;
          cfg_save_defer();
          snprintf(msg, sizeof msg, "Screen calibration saved");
        } else {
          snprintf(msg, sizeof msg, "Screen calibration cancelled");
        }
        char geo[96];
        display_geometry(geo, sizeof geo);
        log_printf("display: %s", geo);
        ui_clear();
      }
      msg_until = now_us() + 3000000;
      dirty = 1;
    }
    if (act & UI_PAIR_TOGGLE) {
      do_pair_toggle(msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_STATS) {
      do_stats(&vv, msg, sizeof msg, &msg_until);
      dirty = 1;
    }
    if (act & UI_UNAVAILABLE) {
      const char* what = ui_unavailable_take();
      snprintf(msg, sizeof msg, "%s is not available on this server",
               what ? what : "That control");
      /* A refusal outranks a transient volume/mute/delay chip. Both Modern
       * footers hide v->msg while osd_kind != UI_OSD_NONE, so a chip left up
       * by a recent +/- press would swallow this message and the greyed-out
       * control would feel dead again - the exact thing this message exists
       * to prevent. */
      osd_kind = UI_OSD_NONE;
      osd_until = 0;
      msg_until = now_us() + 2500000;
      dirty = 1;
    }
    if (act & UI_CONTROLLER) {
      int command, argument;
      if (ui_controller_take(&command, &argument)) {
        ss.cmd_controller_arg = argument;
        ss.cmd_controller = command;
      }
      dirty = 1;
    }
    if (act & UI_RECONNECT) {
      log_printf("manual reconnect requested");
      ui_close_menu();
      request_reconnect(&manual, &next_try);
      dirty = 1;
    }
    /* Out-channel hold. The stream and its timeline keep running; we only
     * silence the output and darken the LED, then restore on release. */
    int hold = ss.pair.ui_window && !ss.thread_done;
    if (hold != pair_hold) {
      pair_hold = hold;
      if (hold)
        audio_set_gain(0, 1);
      else if (quick_menu_muted)
        audio_set_gain(0, 1);
      else
        audio_set_gain(ss.volume, ss.muted);
      log_printf("pairing output hold %s", hold ? "on" : "off");
      dirty = 1;
    }
    if (ss.state == SS_READY && !was_ready) {
      attempts = 0;
      was_ready = 1;
    }
    if (ss.state != SS_READY) was_ready = 0;
    if (user_exit && ss.thread_done) break;
    /* A settled buffer change reconnects once to re-advertise capacity.
     * Skipped while exiting, while a pairing window holds output, or while
     * there is no server URL to reconnect to. */
    if (buffer_reconnect_due && now_us() >= buffer_reconnect_due) {
      buffer_reconnect_due = 0;
      if (!user_exit && !pair_hold && !waiting_for_server) {
        log_printf(
            "buffer: depth changed, reconnecting to re-advertise capacity");
        request_reconnect(&manual, &next_try);
        dirty = 1;
      }
    }
    int reconnecting = 0;
    if (ss.thread_done && !user_exit &&
        (manual || (cfg.auto_reconnect && !waiting_for_server))) {
      reconnecting = 1;
      if (now_us() >= next_try) {
        attempts++;
        next_try = now_us() + backoff_us(attempts);
        manual = 0;
        reconnecting = 0;
        log_printf("reconnect attempt %d", attempts);
        int rc = start_session();
        waiting_for_server = rc == 2;
        dirty = 1;
      }
    }
    if (id_save_due && now_us() >= id_save_due) {
      id_save_due = 0;
      if (identity_save(&id) < 0) log_printf("identity: deferred save failed");
    }
    if (cfg_save_due && now_us() >= cfg_save_due) {
      cfg_save_due = 0;
      save_config();
    }
    if (!screen_sleeping && cfg.screen_sleep_min > 0 &&
        now_us() - last_activity_us >= (s64)cfg.screen_sleep_min * 60000000) {
      screen_sleeping = 1;
      if (!ui_mode_is_modern() || cfg.ui.saver_style == SAVER_BLACK) {
        /* Retro has no art saver, and Modern can be forced to pure black for
         * OLED; blank the output outright in both cases. */
        VIDEO_SetBlack(TRUE);
        VIDEO_Flush();
      }
      log_printf("display: sleeping after %d minutes of inactivity",
                 cfg.screen_sleep_min);
    }
    sendspin_color_tick(&ss);
    if (ss.color_seq != color_seen) {
      color_seen = ss.color_seq;
      ui_set_palette(ss.color_cur.valid ? &ss.color_cur : NULL);
    }
    process_artwork();
    log_pump();
    /* Consume viz every frame: beat edges reach the LED within one field
     * (~17-20 ms) instead of the old ~50 ms tick, and the bars are sampled
     * as late as possible before the draw below. */
    viz_tick(&vv);
    if (cfg.ui.led_source == LEDS_PEAK) {
      if (vv.peak_count != peak_seen) {
        peak_seen = vv.peak_count;
        disc_led_peak();
      }
    } else if (vv.beat_count != beat_seen) {
      beat_seen = vv.beat_count;
      if (!pair_hold) disc_led_beat(vv.downbeat, vv.beat_ts_us);
    }
    /* stream ended / visualizer closed / pairing hold -> LED dark */
    if (!vv.active || pair_hold) disc_led_off();
    if ((frame % 3) == 0) {
      /* Retro paints only the bars, at ~17-20 Hz. No-ops while the menu or
       * the pairing-code screen is showing. */
      if (!pair_hold) ui_draw_live(&vv, ss.pair.code_packed);
    }

    if (dirty || (ui_mode_is_modern() && (frame % 2) == 0) ||
        (frame % 15) == 0) {
      audio_stats_t as;
      audio_get_stats(&as);
      heap_free = (u32)((char*)SYS_GetArena1Hi() - (char*)SYS_GetArena1Lo());
      if (heap_free < heap_low) heap_low = heap_free;
      stk = ss.thread_done ? stack_low : stack_free_bytes();
      if (stk < stack_low) stack_low = stk;
      static s64 next_dma_check_us, next_heartbeat_us;
      if (!next_dma_check_us || now_us() >= next_dma_check_us) {
        if (as.dma_calls == last_dma && ss.state == SS_READY)
          log_printf("WARN: audio DMA stalled at %lu",
                     (unsigned long)as.dma_calls);
        next_dma_check_us = now_us() + 1000000;
      }
      last_dma = as.dma_calls;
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
        snprintf(line, sizeof line, "Disconnected - B menu, Server, Reconnect");
      } else {
        line[0] = 0;
      }
      ui_view_t view;
      memset(&view, 0, sizeof view);
      if (osd_until && now_us() >= osd_until) osd_kind = UI_OSD_NONE;
      view.osd_kind = osd_kind;
      view.osd_value = osd_value;
      view.ss = &ss;
      view.id = &id;
      view.vv = &vv;
      view.as = &as;
      view.url = cfg.url;
      view.player_name = cfg.name;
      view.ip = ip_str;
      view.msg = line;
      view.heap_free = heap_free;
      view.heap_low = heap_low;
      view.stack_free = stk;
      view.latency_us = cfg.latency_us;
      view.buffer_ms = cfg.buffer_ms;
      view.viz_color = cfg.viz_color;
      view.disc_light = cfg.disc_light;
      view.screen_sleep_min = cfg.screen_sleep_min;
      view.disp_width = cfg.disp_width;
      view.disp_shift_x = cfg.disp_shift_x;
      view.disp_shift_y = cfg.disp_shift_y;
      view.ui = &cfg.ui;
      view.allow_unpaired = cfg.allow_unpaired;
      view.auto_reconnect = cfg.auto_reconnect;
      view.pair_hold = pair_hold;
      view.pointer_valid = pointer_valid;
      view.pointer_x = pointer_x;
      view.pointer_y = pointer_y;
      view.reconnecting = reconnecting;
      view.attempts = attempts;
      view.disconnected = ss.thread_done && !user_exit;
      view.reconnect_secs =
          reconnecting ? (next_try - now_us() + 999999) / 1000000 : 0;
      if (screen_sleeping) {
        if (ui_mode_is_modern() && cfg.ui.saver_style != SAVER_BLACK)
          ui_draw_screensaver(&view);
      } else {
        ui_draw(&view);
      }
      if (!next_heartbeat_us || now_us() >= next_heartbeat_us) {
        next_heartbeat_us = now_us() + 1000000;
        log_printf(
            "HB st=%d rx=%lu L=%lu A=%lu O=%lu C=%lu q=%lu late=%lu gap=%lu "
            "und=%lu dma=%lu heap=%lu stk=%lu dly=%d viz=%lu vizlate=%lu "
            "led=%d/%d pair=%d/%d art=%d/%d beat=%lu/%lu/%lu col=%d/%d",
            ss.state, (unsigned long)ss.rx_chunks, (unsigned long)ss.drop_late,
            (unsigned long)ss.drop_ahead, (unsigned long)ss.drop_order,
            (unsigned long)ss.drop_cap, (unsigned long)as.queued_bytes,
            (unsigned long)as.late_frames, (unsigned long)as.gap_frames,
            (unsigned long)as.underrun_frames, (unsigned long)as.dma_calls,
            (unsigned long)heap_free, (unsigned long)stk, ss.output_delay_ms,
            (unsigned long)vv.rx, (unsigned long)vv.late, disc_led_available(),
            disc_led_enabled(), ss.pair.ui_window, ss.pair.ui_state,
            ui_gx_art_ready(), ss.artwork_role, (unsigned long)vv.beat_rx,
            (unsigned long)vv.beat_count, (unsigned long)vv.beat_lost,
            ss.color_seq, color_seen);
      }
      if (stk < 8192 && !ss.thread_done)
        log_printf("WARN: net thread stack low: %lu bytes free",
                   (unsigned long)stk);
    }
    disc_led_tick();
    frame++;
    VIDEO_WaitVSync();
  }
  if (net_thread_started) {
    if (ss.thread_done && LWP_JoinThread(net_tid, NULL) == 0)
      net_thread_started = 0;
    else
      log_printf("shutdown: network thread did not join cleanly");
  }
  flush_deferred_saves();
  disc_led_shutdown();
  audio_shutdown();
  log_close();
  /* force_menu = 0: honour the loader's return stub (Homebrew Channel).
   * force_menu = TRUE is what forced the Wii system menu. */
  return_to_loader();
  return 0;
}