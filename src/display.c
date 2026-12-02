#include "display.h"
#include "ui.h"
#include "ui_gx.h"
#include "disc_led.h"
#include "log.h"
#include <wiiuse/wpad.h>

#define PANEL_X 136
#define PANEL_Y 286
#define PANEL_W 368
#define PANEL_H 150
#define ROW_Y0  316
#define ROW_PITCH 28
#define STEP_W  30
#define STEP_H  24
#define STEP_MX 400
#define STEP_PX 436
#define BTN_Y   398
#define BTN_W   100
#define BTN_H   30
#define BTN_SAVE 152
#define BTN_CANC 264
#define BTN_RST  376

/* HARD RASTER LIMITS. The VI drives 720 active samples per line. If
 * viXOrigin + viWidth exceeds that, or viYOrigin + viHeight runs past the
 * field, the VI stops producing a valid retrace and VIDEO_WaitVSync()
 * hangs forever - which locked the calibration loop with no way out.
 * x is therefore bounded by (720 - w), never by a fixed constant.
 * 20 lines of vertical travel is inside the blanking on NTSC and PAL. */
#define VI_LINE_SAMPLES 720
#define VI_Y_MARGIN     20

static GXRModeObj *vi_mode;
static void *vi_xfb;
static int base_w, base_x, base_y;
static display_cfg_t cur;
static int ready;

static int clampi(int v, int lo, int hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

void display_init(GXRModeObj *mode, void *xfb) {
  if (!mode) return;
  vi_mode = mode;
  vi_xfb = xfb;
  base_w = mode->viWidth;
  base_x = mode->viXOrigin;
  base_y = mode->viYOrigin;
  ready = 1;
  log_printf("display: base vi %dx%d origin %d,%d",
             base_w, mode->viHeight, base_x, base_y);
}

void display_get(display_cfg_t *out) { if (out) *out = cur; }

/* Normalise the operator's intent ONLY. Never fold the raster limits back
 * into cur: that made the width stepper rewrite shift_x, and pinned
 * horizontal at the clamp so + became a no-op while - still moved.
 * The hardware limit is applied in display_apply(), not here. */
static void display_clamp(void) {
  cur.width   = clampi(cur.width,   DISPLAY_WIDTH_MIN, DISPLAY_WIDTH_MAX);
  cur.shift_x = clampi(cur.shift_x, DISPLAY_SHIFT_MIN, DISPLAY_SHIFT_MAX);
  cur.shift_y = clampi(cur.shift_y, DISPLAY_Y_MIN,     DISPLAY_Y_MAX);
}

void display_set(const display_cfg_t *cfg) {
  if (!cfg) return;
  cur = *cfg;
  display_clamp();
}

void display_reset(void) {
  cur.width = cur.shift_x = cur.shift_y = 0;
  display_clamp();
  display_apply();
}

void display_apply(void) {
  if (!ready) return;
  /* Recomputed defensively: cur is already normalised, but this function is
   * also reachable from boot and from the cancel path. */
  int w = clampi(base_w + cur.width, 560, VI_LINE_SAMPLES) & ~1;
  int x = clampi(base_x - (w - base_w) / 2 + cur.shift_x,
                 0, VI_LINE_SAMPLES - w) & ~1;
  int y = clampi(base_y + cur.shift_y, 0, base_y + VI_Y_MARGIN);
  vi_mode->viWidth   = (u16)w;
  vi_mode->viXOrigin = (u16)x;
  vi_mode->viYOrigin = (u16)y;
  VIDEO_Configure(vi_mode);
  if (vi_xfb) VIDEO_SetNextFramebuffer(vi_xfb);
  VIDEO_Flush();
}

void display_geometry(char *out, size_t cap) {
  if (!out || !cap) return;
  if (!ready) { snprintf(out, cap, "video geometry unavailable"); return; }
  snprintf(out, cap, "VI %ux%u @ %u,%u  (w%+d x%+d y%+d)",
           (unsigned)vi_mode->viWidth, (unsigned)vi_mode->viHeight,
           (unsigned)vi_mode->viXOrigin, (unsigned)vi_mode->viYOrigin,
           cur.width, cur.shift_x, cur.shift_y);
}

/* ---- local widgets: same language as the Modern setup screens ---- */
static void dpanel(int x, int y, int w, int h, int r) {
  ui_gx_round_rect(x, y, w, h, r, 0xFFFFFF18);
  ui_gx_round_gradient(x + 2, y + 2, w - 4, h - 4, r - 2,
                       0x000000C8, 0x000000E0);
  ui_gx_round_rect(x + 20, y + 3, w - 40, 1, 0, 0xFFFFFF20);
}

static void dbtn(int x, int y, int w, int h, int hover, u32 accent,
                 int primary) {
  ui_gx_round_rect(x, y, w, h, 10, hover ? 0xC8DCECAA : 0x93AABC58);
  ui_gx_round_rect(x + 2, y + 2, w - 4, h - 4, 8, 0x0B131BC8);
  if (primary)
    ui_gx_round_rect(x + 2, y + 2, w - 4, h - 4, 8,
                     (accent & 0xFFFFFF00u) | (hover ? 0x5C : 0x34));
  else if (hover)
    ui_gx_round_rect(x + 2, y + 2, w - 4, h - 4, 8, 0xFFFFFF22);
}

static void dtextc(int cx, int y, int size, u32 c, const char *s) {
  ui_gx_text(cx - ui_gx_text_width(size, s) / 2, y, size, c, s);
}

static int in_rect(int px, int py, int x, int y, int w, int h) {
  return px >= x && px < x + w && py >= y && py < y + h;
}

/* Edge test pattern: everything here sits at the extreme raster edge, so
 * whatever the TV cuts off is immediately obvious. */
static void draw_pattern(u32 accent) {
  ui_gx_fill(0, 0, 640, 480, 0x000000FF);
  ui_gx_fill(0, 0, 640, 1, 0xFFFFFFFF);
  ui_gx_fill(0, 479, 640, 1, 0xFFFFFFFF);
  ui_gx_fill(0, 0, 1, 480, 0xFFFFFFFF);
  ui_gx_fill(639, 0, 1, 480, 0xFFFFFFFF);

  for (int i = 0; i < 4; i++) {
    int x = i & 1 ? 600 : 0;
    int y = i & 2 ? 440 : 0;
    ui_gx_fill(x, y, 40, 3, accent);
    ui_gx_fill(i & 1 ? 637 : 0, y, 3, 40, accent);
  }
  for (int x = 40; x < 640; x += 40) {
    ui_gx_fill(x, 1, 1, 7, 0x8FA3B4FF);
    ui_gx_fill(x, 472, 1, 7, 0x8FA3B4FF);
  }
  for (int y = 40; y < 480; y += 40) {
    ui_gx_fill(1, y, 7, 1, 0x8FA3B4FF);
    ui_gx_fill(632, y, 7, 1, 0x8FA3B4FF);
  }
  ui_gx_fill(300, 240, 40, 1, 0xFFFFFFAA);
  ui_gx_fill(320, 220, 1, 40, 0xFFFFFFAA);

  ui_gx_fill(80, 0, 1, 480, 0x6E8296AA);
  ui_gx_fill(559, 0, 1, 480, 0x6E8296AA);
  ui_gx_fill(64, 48, 512, 1, 0x6E829688);
  ui_gx_fill(64, 431, 512, 1, 0x6E829688);
  ui_gx_fill(64, 48, 1, 384, 0x6E829688);
  ui_gx_fill(575, 48, 1, 384, 0x6E829688);
  ui_gx_text(88, 8, 12, 0x8FA3B4FF, "4:3");
  ui_gx_text(70, 54, 12, 0x8FA3B4FF, "TITLE SAFE");
}

static void draw_cal(int px, int py, int pv) {
  u32 accent = ui_accent_rgba();
  char line[96];
  static const char *labels[3] = { "Width", "Horizontal", "Vertical" };
  int values[3] = { cur.width, cur.shift_x, cur.shift_y };

  draw_pattern(accent);
  dpanel(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, 20);
  ui_gx_text(PANEL_X + 16, PANEL_Y + 10, 16, accent, "SCREEN CALIBRATION");
  if (ready) {
    char geo[48];
    snprintf(geo, sizeof geo, "VI %ux%u @%u,%u",
             (unsigned)vi_mode->viWidth, (unsigned)vi_mode->viHeight,
             (unsigned)vi_mode->viXOrigin, (unsigned)vi_mode->viYOrigin);
    ui_gx_text(PANEL_X + PANEL_W - 16 - ui_gx_text_width(11, geo),
               PANEL_Y + 12, 11, 0x8FA3B4FF, geo);
  }

  for (int i = 0; i < 3; i++) {
    int y = ROW_Y0 + i * ROW_PITCH;
    ui_gx_text(PANEL_X + 16, y + 4, 15, 0xD2DEE8FF, labels[i]);
    snprintf(line, sizeof line, "%+d", values[i]);
    ui_gx_text(330, y + 4, 15, 0xFFFFFFFF, line);
    dbtn(STEP_MX, y, STEP_W, STEP_H,
         pv && in_rect(px, py, STEP_MX, y, STEP_W, STEP_H), accent, 0);
    dbtn(STEP_PX, y, STEP_W, STEP_H,
         pv && in_rect(px, py, STEP_PX, y, STEP_W, STEP_H), accent, 0);
    dtextc(STEP_MX + STEP_W / 2, y + 4, 17, 0xFFFFFFFF, "-");
    dtextc(STEP_PX + STEP_W / 2, y + 4, 17, 0xFFFFFFFF, "+");
  }

  dbtn(BTN_SAVE, BTN_Y, BTN_W, BTN_H,
       pv && in_rect(px, py, BTN_SAVE, BTN_Y, BTN_W, BTN_H), accent, 1);
  dbtn(BTN_CANC, BTN_Y, BTN_W, BTN_H,
       pv && in_rect(px, py, BTN_CANC, BTN_Y, BTN_W, BTN_H), accent, 0);
  dbtn(BTN_RST, BTN_Y, BTN_W, BTN_H,
       pv && in_rect(px, py, BTN_RST, BTN_Y, BTN_W, BTN_H), accent, 0);
  dtextc(BTN_SAVE + BTN_W / 2, BTN_Y + 8, 15, 0xFFFFFFFF, "SAVE");
  dtextc(BTN_CANC + BTN_W / 2, BTN_Y + 8, 15, 0xFFFFFFFF, "CANCEL");
  dtextc(BTN_RST + BTN_W / 2, BTN_Y + 8, 15, 0xFFFFFFFF, "RESET");

  ui_gx_text(PANEL_X, 452, 13, 0xD1D8DFFF,
             "D-PAD ADJUST   A SAVE   B/HOME CANCEL   1 RESET");
  if (pv) ui_draw_pointer(px, py, 0);
  ui_gx_end();
}

int display_calibrate(int sleep_minutes) {
  display_cfg_t orig = cur;
  int redraw = 1, sleeping = 0;
  int px = 0, py = 0, pv = 0;
  s64 last_activity = now_us();

  if (!ready || !ui_gx_ready()) {
    log_printf("display: calibration needs GX; ignoring request");
    return 0;
  }
  log_printf("display: calibration opened (w%+d x%+d y%+d)",
             cur.width, cur.shift_x, cur.shift_y);

  for (;;) {
    if (redraw) { draw_cal(px, py, pv); redraw = 0; }
    VIDEO_WaitVSync();
    WPAD_ScanPads();
    u32 down = WPAD_ButtonsDown(0);
    WPADData *w = WPAD_Data(0);
    int nx = w ? w->ir.x : 0, ny = w ? w->ir.y : 0;
    int nv = w && w->ir.valid && nx >= 0 && nx < 640 && ny >= 0 && ny < 480;
    if (nv != pv || (nv && (nx != px || ny != py))) redraw = 1;
    px = nx; py = ny; pv = nv;

    if (down) {
      last_activity = now_us();
      if (sleeping) {
        VIDEO_SetBlack(FALSE);
        VIDEO_Flush();
        sleeping = 0;
        redraw = 1;
      }
    } else if (!sleeping && sleep_minutes > 0 &&
               now_us() - last_activity >= (s64)sleep_minutes * 60000000) {
      VIDEO_SetBlack(TRUE);
      VIDEO_Flush();
      sleeping = 1;
    }

    disc_led_tick();
    log_pump();
    if (!down) continue;

    int a_press = (down & WPAD_BUTTON_A) != 0;
    int hit_save = pv && in_rect(px, py, BTN_SAVE, BTN_Y, BTN_W, BTN_H);
    int hit_canc = pv && in_rect(px, py, BTN_CANC, BTN_Y, BTN_W, BTN_H);
    int hit_rst  = pv && in_rect(px, py, BTN_RST,  BTN_Y, BTN_W, BTN_H);
    int step_row = -1, step_dir = 0;
    if (pv) {
      for (int i = 0; i < 3; i++) {
        int y = ROW_Y0 + i * ROW_PITCH;
        if (in_rect(px, py, STEP_MX, y, STEP_W, STEP_H)) {
          step_row = i; step_dir = -1;
        } else if (in_rect(px, py, STEP_PX, y, STEP_W, STEP_H)) {
          step_row = i; step_dir = 1;
        }
      }
    }

    /* 1. ESCAPE FIRST. B / HOME / on-screen CANCEL leave immediately, before
     *    any geometry work, so nothing below can trap the operator. */
    if ((down & (WPAD_BUTTON_B | WPAD_BUTTON_HOME)) || (a_press && hit_canc)) {
      cur = orig;
      VIDEO_WaitVSync();
      display_apply();
      if (sleeping) { VIDEO_SetBlack(FALSE); VIDEO_Flush(); }
      log_printf("display: calibration cancelled, geometry restored");
      return 0;
    }

    /* 2. SAVE. With no pointer, A is the save key. With a pointer, A only
     *    saves when it actually landed on SAVE. */
    if (a_press && (hit_save || !pv)) {
      if (sleeping) { VIDEO_SetBlack(FALSE); VIDEO_Flush(); }
      log_printf("display: calibration saved (w%+d x%+d y%+d)",
                 cur.width, cur.shift_x, cur.shift_y);
      return 1;
    }

    /* 3. Adjustments. A on a stepper / RESET / empty space adjusts or does
     *    nothing - it can never fall through to SAVE. */
    int changed = 0;
    if (down & WPAD_BUTTON_LEFT)  { cur.width   -= 2; changed = 1; }
    if (down & WPAD_BUTTON_RIGHT) { cur.width   += 2; changed = 1; }
    if (down & WPAD_BUTTON_UP)    { cur.shift_y -= 1; changed = 1; }
    if (down & WPAD_BUTTON_DOWN)  { cur.shift_y += 1; changed = 1; }
    if (down & WPAD_BUTTON_PLUS)  { cur.shift_x += 1; changed = 1; }
    if (down & WPAD_BUTTON_MINUS) { cur.shift_x -= 1; changed = 1; }
    if (a_press && step_row >= 0) {
      if (step_row == 0) cur.width   += step_dir * 2;
      if (step_row == 1) cur.shift_x += step_dir;
      if (step_row == 2) cur.shift_y += step_dir;
      changed = 1;
    }
    if ((a_press && hit_rst) || (down & WPAD_BUTTON_1)) {
      cur.width = cur.shift_x = cur.shift_y = 0;
      changed = 1;
    }

    if (changed) {
      display_clamp();
      VIDEO_WaitVSync();          /* reprogram on a field boundary */
      display_apply();
      char geo[96];
      display_geometry(geo, sizeof geo);
      log_printf("display: %s", geo);
      redraw = 1;
    }
  }
}