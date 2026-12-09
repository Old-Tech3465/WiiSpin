/* Modern GX and Retro console screens share one menu and input state.
 *
 * Main-thread only, paced by VIDEO_WaitVSync() in main.c. This file draws and
 * interprets buttons; it performs no protocol, SD or LED side effects. Those
 * belong to main.c, which acts on the bits ui_input() returns.
 *
 * MODERN LAYOUT RULE: every widget rect is a constant below, and the hit test
 * reads the SAME constant. Never hand-write a coordinate twice.
 *
 * v1.9.0 PLAYER SCREEN: album-art card (crisp thumbnail or Wii-disc
 * placeholder), 5-slot contextual transport (shuffle / previous / play /
 * next / repeat - a slot exists only when the server advertises it), a
 * group status chip that opens the group-volume popup, and no output delay
 * on the player screen (that lives in Setup > Audio & sync).
 *
 * MENU RULE: a menu row is DATA in the page's menu_item_t table - kind,
 * action bits, optional handler, optional formatter. Draw, hit test, d-pad
 * and pointer all read that one table. Pages longer than the visible row
 * count scroll; the scrollbar is drawn from the same geometry constants.
 *
 * FOCUS RULE: pointing highlights what is under the pointer and nothing else.
 * When the pointer leaves the screen there is no highlight at all until a
 * d-pad press reveals the navigation ring.
 *
 * The Retro renderer uses only ASCII and SGR colour codes: the libogc console
 * font has no box-drawing glyphs, so frames use '+', '-', and '|'.
 *
 * Grid: the console size is measured with CON_GetMetrics(), never assumed.
 * Writing to the LAST column makes the console wrap, and wrapping on the
 * last line makes it scroll. Everything stays one column and one row inside
 * the measured edge.
 *
 * Pairing is six-digit dynamic code only: the long pairing token is not
 * shown anywhere in this UI. */
#include "ui.h"

#include <console.h>
#include <math.h>
#include <stdarg.h>
#include <strings.h>
#include <wiiuse/wpad.h>

#include "disc_led.h"
#include "log.h"
#include "ui_gx.h"
#include "version.h"

#define SPEC_ROWS 7
#define SPEC_TOP 16
#define SPEC_BINS VIZ_DEF_BINS

/* ---- Modern player grid, v1.9.0. Draw and hit test both read these. ---- */
#define PL_PAD 32
#define PL_RIGHT 608
#define PL_PANEL_X 12
#define PL_PANEL_Y 12
#define PL_PANEL_W 616
#define PL_PANEL_H 456
#define PL_MENU_W 84
#define PL_MENU_H 34
#define PL_MENU_X (PL_RIGHT - PL_MENU_W) /* 524 */
#define PL_MENU_Y 26

/* Now Playing card: art thumbnail left, metadata right. */
#define PL_CARD_X 32
#define PL_CARD_Y 70
#define PL_CARD_W 576
#define PL_CARD_H 132
#define PL_CARD_R 18
#define PL_ART_X 44
#define PL_ART_Y 82
#define PL_ART_SIZE 108
#define PL_ART_R 12
#define PL_META_X (PL_ART_X + PL_ART_SIZE + 20) /* 172 */
#define PL_META_W (PL_RIGHT - PL_META_X - 16)   /* 420 */
#define PL_EYEBROW_Y 84
#define PL_TITLE_Y 102
#define PL_ARTIST_Y 140
#define PL_ALBUM_Y 166

/* Seek. */
#define PL_TIME_Y 214
#define PL_TRACK_Y 234
#define PL_TRACK_H 8
#define PL_TRACK_CY (PL_TRACK_Y + PL_TRACK_H / 2)
#define PL_TRACK_W (PL_RIGHT - PL_PAD)
#define PL_SEEK_Y0 224
#define PL_SEEK_Y1 256

/* Transport: 5 slots centred on x=320. Shuffle/repeat exist only when the
 * server advertises them; the row collapses to the classic trio otherwise. */
#define PL_CTRL_CY 292
#define PL_PLAY_W 84
#define PL_PLAY_H 68
#define PL_SIDE_W 62
#define PL_SIDE_H 54
#define PL_TOG_W 46
#define PL_TOG_H 40
#define PL_PITCH_SIDE 104
#define PL_PITCH_TOG 184

/* Status row: group chip left, playback state + local volume right. */
#define PL_STATUS_Y 342
#define PL_CHIP_X 32
#define PL_CHIP_W 300
#define PL_CHIP_H 30

/* Spectrum. */
#define PL_SPEC_LBL_Y 380
#define PL_SPEC_BASE 416
#define PL_SPEC_H 30
#define PL_SPEC_X 128
#define PL_SPEC_PITCH 18
#define PL_SPEC_BAR 12
#define PL_FOOT_Y 440

/* Group volume popup. */
#define VP_X 120
#define VP_Y 150
#define VP_W 400
#define VP_H 180
#define VP_SLIDER_X 144
#define VP_SLIDER_Y 232
#define VP_SLIDER_W 300
#define VP_MUTE_X 144
#define VP_MUTE_Y 268
#define VP_MUTE_W 130
#define VP_MUTE_H 36
#define VP_CLOSE_X 346
#define VP_CLOSE_Y 268
#define VP_CLOSE_W 130
#define VP_CLOSE_H 36

/* ---- Modern setup grid. ---- */
#define MENU_ROW_Y0 70
#define MENU_ROW_H 30
#define MENU_STEP_W 30
#define MENU_STEP_H 24
#define MENU_STEP_GAP 6
#define MENU_STEP_MX (PL_RIGHT - 2 * MENU_STEP_W - MENU_STEP_GAP) /* 542 */
#define MENU_STEP_PX (PL_RIGHT - MENU_STEP_W)                     /* 578 */
#define MENU_MSG_Y 414
#define MENU_HINT_Y 440
#define MENU_VIS_ROWS ((MENU_MSG_Y - 10 - (MENU_ROW_Y0 - 4)) / MENU_ROW_H)
#define MENU_ROW_X 18
#define MENU_ROW_W 592
#define MENU_SB_X 612
#define MENU_SB_W 5
#define MENU_SB_Y0 (MENU_ROW_Y0 - 4)
#define MENU_SB_H (MENU_VIS_ROWS * MENU_ROW_H)

enum {
  PAGE_ROOT = 0,
  PAGE_SERVER,
  PAGE_PLAYBACK,
  PAGE_PAIRING,
  PAGE_AUDIO,
  PAGE_APPEARANCE, /* routing sentinel: resolves to the active mode's page */
  PAGE_APP_MODERN,
  PAGE_APP_RETRO,
  PAGE_APP_BG,
  PAGE_APP_CARD,
  PAGE_APP_SPEC,
  PAGE_DIAG,
  PAGE_COUNT
};

/* Who owns the highlight right now. */
enum { NAV_NONE = 0, NAV_POINTER, NAV_DPAD };

/* Player-screen focus slots. Order is the d-pad travel order. */
enum {
  SLOT_SHUFFLE = 0,
  SLOT_PREV,
  SLOT_PLAY,
  SLOT_NEXT,
  SLOT_REPEAT,
  SLOT_GROUP,
  SLOT_MENU,
  SLOT_COUNT
};

static const char* ACC = "\x1b[92m";
static const char* DIM = "\x1b[32m";
static const char* TXT = "\x1b[97m";
static const char* MUT = "\x1b[37m";
static const char* RST = "\x1b[0m";

static int theme = UI_THEME_GREEN;
static int ui_mode = UI_MODE_RETRO;
static int viz_color = 1;
/* Track A Retro visibility toggles (set from main.c via ui_set_retro_opts). */
static int retro_show_level = 1, retro_show_beat = 1, retro_show_album = 1;
static int retro_spec = RSPEC_COLOUR;
static int menu_open, page, sel;
static int menu_top; /* first visible row (Modern scroll window) */
static int home_menu;
/* One-shot latch for the Retro exit dialog's console clear. Reset by
 * ui_draw() once the dialog closes, so the next opening clears again. */
static int home_retro_clean;
static int home_sel; /* 0 = RESUME, 1 = EXIT */
static int dash_focus = SLOT_PLAY;
static int nav_mode = NAV_NONE;
static int last_px = -1, last_py = -1;
static int seek_drag_active;
static s64 seek_preview_ms;
static int seek_step_ms = 10000; /* Playback controls: Seek step row */
static int pending_controller_command, pending_controller_arg;
/* Group volume popup (Modern player screen only). */
static int vol_popup_open, vol_popup_sel, vol_drag_active;

static const char* text_keys[7][8] = {
    {"q", "w", "e", "r", "t", "7", "8", "9"},
    {"y", "u", "i", "o", "p", "4", "5", "6"},
    {"a", "s", "d", "f", "g", "1", "2", "3"},
    {"h", "j", "k", "l", "z", "@", "0", "."},
    {"x", "c", "v", "b", "n", "/", ":", "_"},
    {"m", "-", "?", "!", "=", "&", "+", "space"},
    {"SHIFT", "CLEAR", "DEL", "SAVE", "[", "]", "#", "%"}};

static void gx_text_limited(int x, int y, int size, u32 color, const char* text,
                            int max_width);
static u32 gx_accent(void);
static u32 unavailable(const char* label);
/* Crisp album-art thumbnail. Implemented in ui_gx.c in batch 2; a temporary
 * stub at the bottom of this file keeps the link green and returns 0, which
 * makes the player screen fall back to the Wii-disc placeholder. */
int ui_gx_art_thumb(int x, int y, int size);

/* ---- Wii Remote pointer -------------------------------------------------
 * Pose is read LIVE here, never cached by a caller: ui_edit_text() and
 * display_calibrate() run their own loops and do not call ui_input(), so a
 * caller-set flag froze at whatever it was on entry (the stuck-grip bug).
 *   pointing = idle
 *   grip     = A held
 *   open     = hovering the draggable seek bar (NOT a text field)
 * Two passes per pose: black silhouette PTR_OUT larger, then the white
 * fill inset, so the outline follows the union with no internal seams. */
#define PTR_OUT 3
static int ptr_fx, ptr_fy;
static int ptr_sm_init, ptr_sm_x, ptr_sm_y;

/* Local coords around the hotspot; the GX matrix does translate+rotate. */
static void ptr_rect(int dx, int dy, int w, int h, int r, u32 c) {
  if (ptr_fx) dx = -dx - w;
  if (ptr_fy) dy = -dy - h;
  ui_gx_round_rect(dx, dy, w, h, r, c);
}
static void ptr_out(int dx, int dy, int w, int h, int r) {
  ptr_rect(dx - PTR_OUT, dy - PTR_OUT, w + 2 * PTR_OUT, h + 2 * PTR_OUT,
           r + PTR_OUT, 0x000000FF);
}

static u32 pal_accent;
static int pal_valid;
static u32 pal_bg;

/* Nearest of the seven fixed accents, for Retro's ANSI palette. */
static int nearest_theme(u32 rgba) {
  static const u32 t[7] = {0x71F2A5FF, 0xFFC36AFF, 0x78A9FFFF, 0xFFFFFFFF,
                           0x55E5FFFF, 0xC29BFFFF, 0xFF82A7FF};
  int best = 0;
  long bd = 1L << 30;
  for (int i = 0; i < 7; i++) {
    long dr = (long)((rgba >> 24) & 255) - (long)((t[i] >> 24) & 255);
    long dg = (long)((rgba >> 16) & 255) - (long)((t[i] >> 16) & 255);
    long db = (long)((rgba >> 8) & 255) - (long)((t[i] >> 8) & 255);
    long d = dr * dr + dg * dg + db * db;
    if (d < bd) {
      bd = d;
      best = i;
    }
  }
  return best;
}

/* Fallback only. accent/primary carry no contrast guarantee, so a dark album
 * can hand us a colour that vanishes into black glass. Normalise to full scale
 * and blend 40 % toward white: keeps the hue, guarantees a light foreground. */
static u32 lift_for_dark(u32 rgba) {
  u32 r = (rgba >> 24) & 0xFF, g = (rgba >> 16) & 0xFF, b = (rgba >> 8) & 0xFF;
  u32 mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
  if (mx == 0) return 0xD6DEE5FF; /* no hue at all: neutral light grey */
  r = r * 255 / mx;
  g = g * 255 / mx;
  b = b * 255 / mx;
  r += (255 - r) * 40 / 100;
  g += (255 - g) * 40 / 100;
  b += (255 - b) * 40 / 100;
  return (r << 24) | (g << 16) | (b << 8) | 0xFFu;
}

/* This UI is always dark glass over artwork, so the accent must be a LIGHT
 * foreground. on_dark is the spec's contrast-guaranteed field for exactly
 * that; accent and primary are explicitly not contrast-adjusted. */
void ui_set_palette(const color_t* c) {
  if (!c || !c->valid) {
    pal_valid = 0;
    pal_accent = 0;
    pal_bg = 0;
  } else {
    pal_bg = (c->have & SS_COL_BG_DARK) ? c->bg_dark : 0;
    if (c->have & SS_COL_ON_DARK) {
      pal_accent = c->on_dark; /* guaranteed >= 4.5:1 on black - use as-is */
      pal_valid = 1;
    } else {
      u32 raw = (c->have & SS_COL_ACCENT)    ? c->accent
                : (c->have & SS_COL_PRIMARY) ? c->primary
                                             : 0;
      pal_accent = raw ? lift_for_dark(raw) : 0;
      pal_valid = pal_accent != 0;
    }
  }
  if (theme == UI_THEME_AUTO) ui_set_theme(UI_THEME_AUTO);
}

void ui_draw_pointer(int x, int y, int open_hover) {
  const u32 SKIN = 0xFFFFFFFF;
  const u32 SHADE = 0xCDE8FBFF;
  const u32 BADGE = 0x2F9BF2FF;
  const u32 SHADOW = 0x00000055;
  int grip = (WPAD_ButtonsHeld(0) & WPAD_BUTTON_A) != 0;
  int pose = grip ? 1 : (open_hover ? 2 : 0);

  /* Light low-pass so IR jitter reads as smooth motion, not jumps. */
  if (!ptr_sm_init) {
    ptr_sm_x = x;
    ptr_sm_y = y;
    ptr_sm_init = 1;
  } else {
    ptr_sm_x = (ptr_sm_x + x) / 2;
    ptr_sm_y = (ptr_sm_y + y) / 2;
  }
  int sx = ptr_sm_x, sy = ptr_sm_y;
  ptr_fx = sx > 640 - 44;
  ptr_fy = sy > 480 - 48;

  f32 roll = 0.0f;
  WPADData* w = WPAD_Data(0);
  if (w) roll = w->orient.roll; /* twist about the pointing axis */
  ui_gx_pointer_transform(sx, sy, roll);

  if (pose == 0) {
    ptr_rect(-6, 20, 34, 24, 9, SHADOW);
    ptr_out(-4, 0, 9, 20, 4);
    ptr_out(4, 11, 8, 12, 4);
    ptr_out(11, 13, 8, 12, 4);
    ptr_out(17, 16, 7, 12, 3);
    ptr_out(-11, 22, 8, 12, 4);
    ptr_out(-9, 16, 34, 24, 9);
    ptr_rect(-4, 0, 9, 20, 4, SKIN);
    ptr_rect(4, 11, 8, 12, 4, SKIN);
    ptr_rect(11, 13, 8, 12, 4, SKIN);
    ptr_rect(17, 16, 7, 12, 3, SKIN);
    ptr_rect(-11, 22, 8, 12, 4, SKIN);
    ptr_rect(-9, 16, 34, 24, 9, SKIN);
    ptr_rect(-7, 30, 30, 8, 4, SHADE);
    ptr_rect(5, 22, 4, 12, 1, BADGE);
    ptr_rect(2, 22, 3, 4, 1, BADGE);
  } else if (pose == 1) {
    ptr_rect(-9, 12, 34, 26, 9, SHADOW);
    ptr_out(-10, 3, 9, 12, 4);
    ptr_out(-2, 1, 9, 14, 4);
    ptr_out(6, 2, 9, 13, 4);
    ptr_out(14, 5, 8, 12, 4);
    ptr_out(-14, 14, 9, 13, 4);
    ptr_out(-12, 8, 34, 26, 9);
    ptr_rect(-10, 3, 9, 12, 4, SKIN);
    ptr_rect(-2, 1, 9, 14, 4, SKIN);
    ptr_rect(6, 2, 9, 13, 4, SKIN);
    ptr_rect(14, 5, 8, 12, 4, SKIN);
    ptr_rect(-14, 14, 9, 13, 4, SKIN);
    ptr_rect(-12, 8, 34, 26, 9, SKIN);
    ptr_rect(-10, 24, 30, 8, 4, SHADE);
    ptr_rect(3, 16, 4, 12, 1, BADGE);
    ptr_rect(0, 16, 3, 4, 1, BADGE);
  } else {
    ptr_rect(-7, 20, 32, 24, 9, SHADOW);
    ptr_out(-8, 2, 8, 18, 4);
    ptr_out(0, 0, 8, 20, 4);
    ptr_out(8, 1, 8, 19, 4);
    ptr_out(16, 4, 7, 16, 3);
    ptr_out(-18, 18, 10, 10, 5);
    ptr_out(-10, 16, 32, 24, 9);
    ptr_rect(-8, 2, 8, 18, 4, SKIN);
    ptr_rect(0, 0, 8, 20, 4, SKIN);
    ptr_rect(8, 1, 8, 19, 4, SKIN);
    ptr_rect(16, 4, 7, 16, 3, SKIN);
    ptr_rect(-18, 18, 10, 10, 5, SKIN);
    ptr_rect(-10, 16, 32, 24, 9, SKIN);
    ptr_rect(-8, 30, 28, 8, 4, SHADE);
    ptr_rect(4, 24, 4, 12, 1, BADGE);
    ptr_rect(1, 24, 3, 4, 1, BADGE);
  }
  ui_gx_pointer_reset();
}

u32 ui_accent_rgba(void) { return gx_accent(); }

static void draw_pointer_gx(int x, int y, int open_hover) {
  ui_draw_pointer(x, y, open_hover);
}

/* Shared hit-test. Every Modern screen uses this; keep it above the first
 * caller so the implicit-declaration error (GCC 14+) cannot come back. */
static int in_rect(int px, int py, int x, int y, int w, int h) {
  return px >= x && px < x + w && py >= y && py < y + h;
}
static int in_menu_button(int px, int py) {
  return in_rect(px, py, PL_MENU_X, PL_MENU_Y, PL_MENU_W, PL_MENU_H);
}
/* Transport slot geometry. Only SLOT_SHUFFLE..SLOT_REPEAT have rects. */
static void slot_rect(int slot, int* x, int* y, int* w, int* h) {
  int cx = 320, cy = PL_CTRL_CY;
  switch (slot) {
    case SLOT_SHUFFLE:
      cx -= PL_PITCH_TOG;
      *w = PL_TOG_W;
      *h = PL_TOG_H;
      break;
    case SLOT_PREV:
      cx -= PL_PITCH_SIDE;
      *w = PL_SIDE_W;
      *h = PL_SIDE_H;
      break;
    case SLOT_PLAY:
      *w = PL_PLAY_W;
      *h = PL_PLAY_H;
      break;
    case SLOT_NEXT:
      cx += PL_PITCH_SIDE;
      *w = PL_SIDE_W;
      *h = PL_SIDE_H;
      break;
    case SLOT_REPEAT:
      cx += PL_PITCH_TOG;
      *w = PL_TOG_W;
      *h = PL_TOG_H;
      break;
    default:
      *x = *y = *w = *h = 0;
      return;
  }
  *x = cx - *w / 2;
  *y = cy - *h / 2;
}
static int in_slot(int px, int py, int slot) {
  int x, y, w, h;
  slot_rect(slot, &x, &y, &w, &h);
  return in_rect(px, py, x, y, w, h);
}
/* Returns the VISIBLE row index; the caller adds menu_top. The band is the
 * same MENU_ROW_H pitch the draw loop uses - one source of truth. */
static int menu_row_at(int px, int py, int n) {
  if (px < MENU_ROW_X || px >= MENU_ROW_X + MENU_ROW_W) return -1;
  if (py < MENU_ROW_Y0 - 4) return -1;
  int row = (py - (MENU_ROW_Y0 - 4)) / MENU_ROW_H;
  if (row < 0 || row >= n) return -1;
  return row;
}
static int in_menu_step(int px, int py, int sx, int row_y) {
  return in_rect(px, py, sx, row_y - 2, MENU_STEP_W, MENU_STEP_H);
}

/* ---- Retro console grid ---- */
static int con_cols = 80, con_rows = 25;
static int row_w = 79;
static int box_w = 78;
static int box_bot = 23;

static void measure(void) {
  int c = 0, r = 0;
  CON_GetMetrics(&c, &r);
  if (c >= 40 && c <= 160) con_cols = c;
  if (r >= 18 && r <= 60) con_rows = r;
  row_w = con_cols - 1;
  if (row_w > 79) row_w = 79;
  if (row_w < 40) row_w = 40;
  box_w = con_cols - 2;
  if (box_w > 78) box_w = 78;
  if (box_w < 40) box_w = 40;
  box_bot = con_rows - 2;
  if (box_bot > 24) box_bot = 24;
  if (box_bot < 16) box_bot = 16;
  log_printf("ui: console %dx%d -> text %d, box %d wide, bottom row %d",
             con_cols, con_rows, row_w, box_w, box_bot);
}

static void row(int r, const char* fmt, ...) {
  char buf[200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  printf("\x1b[%d;0H%-*.*s", r, row_w, row_w, buf);
}
static void rowc(int r, const char* col, const char* fmt, ...) {
  char buf[200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  printf("\x1b[%d;0H%s%-*.*s%s", r, col, row_w, row_w, buf, RST);
}
static void put(int r, int c, const char* col, const char* s) {
  printf("\x1b[%d;%dH%s%s%s", r, c, col, s, RST);
}
static void blank(int r) { row(r, "%s", ""); }

void ui_clear(void) {
  if (ui_mode == UI_MODE_MODERN && ui_gx_ready()) {
    ui_gx_begin(theme);
    ui_gx_end();
  } else {
    printf("\x1b[2J");
  }
}

/* Boot rows are cached so the Modern screen can repaint ALL of them. GX
 * redraws the whole panel on every ui_boot() call, so drawing only the newest
 * row wiped the earlier ones. The cache is filled in BOTH modes so the
 * banner written on the Retro console survives the handover to GX. */
#define BOOT_LINES 8
static char boot_line[BOOT_LINES][200];

void ui_boot(int r, const char* fmt, ...) {
  char buf[200];
  int slot = r < 0 ? 0 : (r >= BOOT_LINES ? BOOT_LINES - 1 : r);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  snprintf(boot_line[slot], sizeof boot_line[slot], "%s", buf);
  if (ui_mode_is_modern()) {
    ui_gx_begin(theme);
    ui_gx_fill(28, 48, 584, 370, 0x00000070);
    for (int i = 0; i < BOOT_LINES; i++) {
      if (!boot_line[i][0]) continue;
      int y = 52 + i * 25;
      if (y > 400) y = 400;
      gx_text_limited(52, y, 18, 0xE2E8EEFF, boot_line[i], 530);
    }
    ui_gx_end();
    return;
  }
  row(r, "  %s", buf);
}

static void box_rule(int r) {
  char b[136];
  b[0] = '+';
  memset(b + 1, '-', box_w - 2);
  b[box_w - 1] = '+';
  b[box_w] = 0;
  put(r, 0, DIM, b);
}
static void box_row(int r, const char* col, const char* fmt, ...) {
  char text[200], pad[128];
  int inner = box_w - 2;
  if (inner > 126) inner = 126;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  snprintf(pad, sizeof pad, "%-*.*s", inner, inner, text);
  printf("\x1b[%d;0H%s|%s%s%s|%s", r, DIM, (col && col[0]) ? col : DIM, pad,
         DIM, RST);
}

/* ---- themes ---- */

void ui_set_theme(int t) {
  if (t < 0 || t >= UI_THEME_COUNT) t = UI_THEME_GREEN;
  theme = t;
  /* Auto resolves to the nearest fixed theme for the ANSI palette only; the
   * GX accent uses the true RGB. */
  if (t == UI_THEME_AUTO)
    t = pal_valid ? nearest_theme(pal_accent) : UI_THEME_GREEN;
  switch (t) {
    case UI_THEME_AMBER:
      ACC = "\x1b[93m";
      DIM = "\x1b[33m";
      break;
    case UI_THEME_BLUE:
      ACC = "\x1b[94m";
      DIM = "\x1b[34m";
      break;
    case UI_THEME_MONO:
      ACC = "\x1b[97m";
      DIM = "\x1b[37m";
      break;
    case UI_THEME_CYAN:
      ACC = "\x1b[96m";
      DIM = "\x1b[36m";
      break;
    case UI_THEME_PURPLE:
      ACC = "\x1b[95m";
      DIM = "\x1b[35m";
      break;
    case UI_THEME_ROSE:
      ACC = "\x1b[91m";
      DIM = "\x1b[31m";
      break;
    default:
      ACC = "\x1b[92m";
      DIM = "\x1b[32m";
      break;
  }
  TXT = "\x1b[97m";
  MUT = "\x1b[37m";
}
int ui_theme_get(void) { return theme; }
const char* ui_theme_name(int t) {
  switch (t) {
    case UI_THEME_AMBER:
      return "amber";
    case UI_THEME_BLUE:
      return "blue";
    case UI_THEME_MONO:
      return "mono";
    case UI_THEME_CYAN:
      return "cyan";
    case UI_THEME_PURPLE:
      return "purple";
    case UI_THEME_AUTO:
      return "auto";
    case UI_THEME_ROSE:
      return "rose";
    default:
      return "green";
  }
}
int ui_theme_parse(const char* n) {
  if (!n) return UI_THEME_GREEN;
  if (!strcasecmp(n, "auto")) return UI_THEME_AUTO;
  if (!strcasecmp(n, "amber") || !strcasecmp(n, "orange"))
    return UI_THEME_AMBER;
  if (!strcasecmp(n, "blue")) return UI_THEME_BLUE;
  if (!strcasecmp(n, "mono") || !strcasecmp(n, "white")) return UI_THEME_MONO;
  if (!strcasecmp(n, "cyan")) return UI_THEME_CYAN;
  if (!strcasecmp(n, "purple")) return UI_THEME_PURPLE;
  if (!strcasecmp(n, "rose")) return UI_THEME_ROSE;
  return UI_THEME_GREEN;
}
void ui_set_viz_color(int on) { viz_color = on ? 1 : 0; }

void ui_set_retro_spectrum(int mode) {
  retro_spec = (mode >= 0 && mode < RSPEC_COUNT) ? mode : RSPEC_COLOUR;
}

void ui_set_retro_opts(int show_level, int show_beat, int show_album) {
  retro_show_level = show_level ? 1 : 0;
  retro_show_beat = show_beat ? 1 : 0;
  retro_show_album = show_album ? 1 : 0;
}

int ui_mode_get(void) { return ui_mode; }
int ui_mode_is_modern(void) {
  return ui_mode == UI_MODE_MODERN && ui_gx_ready();
}
const char* ui_mode_name(int mode) {
  return mode == UI_MODE_MODERN ? "modern" : "retro";
}
int ui_mode_parse(const char* name) {
  if (!name) return -1;
  if (!strcasecmp(name, "modern")) return UI_MODE_MODERN;
  if (!strcasecmp(name, "retro")) return UI_MODE_RETRO;
  return -1;
}
int ui_set_mode(int mode) {
  if (mode < 0 || mode >= UI_MODE_COUNT) return -1;
  if (mode == UI_MODE_MODERN && !ui_gx_ready()) return -1;
  if (ui_mode == UI_MODE_MODERN && mode == UI_MODE_RETRO && ui_gx_ready()) {
    ui_gx_begin(theme);
    ui_gx_fill(-2, -2, 644, 484, 0x000000FF);
    ui_gx_end();
    printf("\x1b[2J\x1b[H");
  }
  ui_mode = mode;
  return 0;
}

void ui_init(int t, int vc) {
  measure();
  ui_set_theme(t);
  viz_color = vc ? 1 : 0;
  menu_open = page = sel = 0;
  menu_top = 0;
  home_menu = 0;
  home_sel = 0;
  dash_focus = SLOT_PLAY;
  nav_mode = NAV_NONE;
  last_px = last_py = -1;
  seek_drag_active = 0;
  vol_popup_open = vol_popup_sel = vol_drag_active = 0;
}

static void open_menu(int via_button) {
  menu_open = 1;
  page = PAGE_ROOT;
  sel = 0;
  menu_top = 0;
  dash_focus = SLOT_MENU;
  seek_drag_active = 0;
  vol_popup_open = 0;
  if (via_button) nav_mode = NAV_DPAD;
}
void ui_close_menu(void) {
  menu_open = 0;
  page = PAGE_ROOT;
  sel = 0;
  menu_top = 0;
  dash_focus = SLOT_MENU;
  if (nav_mode == NAV_DPAD) nav_mode = NAV_NONE;
}
void ui_open_server_setup(void) {
  menu_open = 1;
  page = PAGE_SERVER;
  sel = 0;
  menu_top = 0;
  dash_focus = SLOT_MENU;
  nav_mode = NAV_DPAD;
}

/* ---- shared helpers ---- */
static const char* dash(const char* s) { return (s && s[0]) ? s : "-"; }
static const char* led_state(void) {
  if (!disc_led_available()) return "n/a";
  return disc_led_enabled() ? "on" : "off";
}
static void fmt_time(s64 ms, char* out, size_t cap) {
  if (ms < 0) {
    snprintf(out, cap, "--:--");
    return;
  }
  s64 t = ms / 1000;
  int m = (int)(t / 60), s = (int)(t % 60);
  if (m > 999) m = 999;
  snprintf(out, cap, "%d:%02d", m, s);
}
static void position_line(const sendspin_t* ss, char* out, size_t cap) {
  s64 pos = sendspin_position_ms(ss);
  if (pos < 0) {
    snprintf(out, cap, "live / no timeline");
    return;
  }
  s64 dur = ss->meta_cur.duration_ms;
  char a[16], b[16], bar[20];
  fmt_time(pos, a, sizeof a);
  fmt_time(dur > 0 ? dur : -1, b, sizeof b);
  const int n = 16;
  int f = (dur > 0) ? (int)((pos * n) / dur) : 0;
  if (f < 0) f = 0;
  if (f > n) f = n;
  for (int i = 0; i < n; i++) bar[i] = (i < f) ? '#' : '-';
  bar[n] = 0;
  snprintf(out, cap, "%.7s / %.7s [%.16s]", a, b, bar);
}

/* ---- menu model ----------------------------------------------------------
 * One table per page. A row is data: kind, UI_* action bits, an optional
 * handler for server-gated commands, an optional formatter for live value
 * text. Adding an option is ONE line in the page table (plus a formatter or
 * handler only when the row needs one). Draw, hit test, d-pad and pointer
 * read the same table, so a row can never be live in one path and dead in
 * another. Refusals name the row's own label - no parallel label array. */
enum { MI_INFO = 0, MI_ACTION, MI_VALUE, MI_PAGE };

typedef u32 (*menu_act_fn)(const sendspin_t* ss, int dir);
typedef void (*menu_fmt_fn)(char* out, size_t cap, const ui_view_t* v);

typedef struct {
  const char* label; /* static text, and the name used in refusals */
  u8 kind;           /* MI_INFO / MI_ACTION / MI_VALUE / MI_PAGE */
  u8 target;         /* MI_PAGE only: page id to open */
  int setting_id; /* MI_VALUE: registry id for UI_SETTING_ADJUST, or SET_NONE */
  u32 action;     /* MI_ACTION: UI_* bit raised on A */
  u32 minus, plus; /* MI_VALUE: UI_* bits for the - / + steppers (legacy) */
  menu_act_fn act; /* overrides action/minus/plus when set */
  menu_fmt_fn fmt; /* live value text; NULL prints label */
} menu_item_t;

typedef struct {
  const char* title;
  const menu_item_t* items;
  int count;
  u8 parent; /* B returns here; PAGE_ROOT's parent closes the menu */
} menu_page_t;

/* Send a controller command if the server allows it; otherwise refuse by
 * name. One gate for every controller-backed row and transport button. */
static u32 ctl_command(const sendspin_t* ss, int command, int argument,
                       const char* label) {
  if (ss->controller_supported & SS_CTL_MASK(command)) {
    pending_controller_command = command;
    pending_controller_arg = argument;
    return UI_CONTROLLER;
  }
  return unavailable(label);
}

/* ---- handlers for rows whose command depends on live server state ---- */
static u32 act_playback(const sendspin_t* ss, int dir) {
  (void)dir;
  int cmd = !strcmp(ss->playback_state, "playing") ? SS_CTL_PAUSE : SS_CTL_PLAY;
  return ctl_command(ss, cmd, 0, "Playback");
}
static u32 act_stop(const sendspin_t* ss, int dir) {
  (void)dir;
  return ctl_command(ss, SS_CTL_STOP, 0, "Stop");
}
static u32 act_previous(const sendspin_t* ss, int dir) {
  (void)dir;
  return ctl_command(ss, SS_CTL_PREVIOUS, 0, "Previous");
}
static u32 act_next(const sendspin_t* ss, int dir) {
  (void)dir;
  return ctl_command(ss, SS_CTL_NEXT, 0, "Next");
}
static u32 act_seek(const sendspin_t* ss, int dir) {
  if (!dir) return UI_DIRTY;
  if (!(ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE)))
    return unavailable("Seek");
  pending_controller_command = SS_CTL_SEEK_RELATIVE;
  pending_controller_arg = dir * seek_step_ms;
  return UI_CONTROLLER;
}
static u32 act_seek_step(const sendspin_t* ss, int dir) {
  (void)ss;
  static const int steps[4] = {5000, 10000, 30000, 60000};
  int i = 1;
  for (int k = 0; k < 4; k++)
    if (steps[k] == seek_step_ms) i = k;
  i = (i + (dir < 0 ? 3 : 1)) % 4;
  seek_step_ms = steps[i];
  return UI_DIRTY;
}
static u32 act_group_volume(const sendspin_t* ss, int dir) {
  if (!dir) return UI_DIRTY;
  if (!(ss->controller_supported & SS_CTL_MASK(SS_CTL_VOLUME)) ||
      ss->controller_volume < 0)
    return unavailable("Group volume");
  int v = ss->controller_volume + dir * 5;
  if (v < 0) v = 0;
  if (v > 100) v = 100;
  if (v == ss->controller_volume) return UI_DIRTY; /* at the limit */
  pending_controller_command = SS_CTL_VOLUME;
  pending_controller_arg = v;
  return UI_CONTROLLER;
}
static u32 act_group_mute(const sendspin_t* ss, int dir) {
  (void)dir;
  return ctl_command(ss, SS_CTL_MUTE, !ss->controller_muted, "Group mute");
}
static u32 act_repeat(const sendspin_t* ss, int dir) {
  (void)dir;
  const int states[3] = {SS_CTL_REPEAT_OFF, SS_CTL_REPEAT_ONE,
                         SS_CTL_REPEAT_ALL};
  for (int step = 1; step <= 3; step++) {
    int state = (ss->controller_repeat + step) % 3;
    if (ss->controller_supported & SS_CTL_MASK(states[state]))
      return ctl_command(ss, states[state], 0, "Repeat");
  }
  return unavailable("Repeat");
}
static u32 act_shuffle(const sendspin_t* ss, int dir) {
  (void)dir;
  int cmd = ss->controller_shuffle ? SS_CTL_UNSHUFFLE : SS_CTL_SHUFFLE;
  return ctl_command(ss, cmd, 0, "Shuffle");
}
static u32 act_switch(const sendspin_t* ss, int dir) {
  (void)dir;
  return ctl_command(ss, SS_CTL_SWITCH, 0, "Switch group");
}

/* ---- row formatters: live value text, one per dynamic row ---- */
static void fmt_srv_url(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Server URL   %.58s", dash(v->url));
}
static void fmt_srv_name(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Player name  %.58s", dash(v->player_name));
}
static void fmt_srv_unpaired(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Allow unpaired %s", v->allow_unpaired ? "on" : "off");
}
static void fmt_srv_reconnect(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Auto reconnect %s", v->auto_reconnect ? "on" : "off");
}
static void fmt_srv_cred(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Credential   %-8s  Paired %d", v->ss->category,
           v->id->npairings);
}
static void fmt_srv_roles(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Roles        %.58s", v->ss->roles);
}
static void fmt_srv_ip(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "IP address   %s", dash(v->ip));
}
static void fmt_pb_play(char* out, size_t cap, const ui_view_t* v) {
  const sendspin_t* ss = v->ss;
  int playing = !strcmp(ss->playback_state, "playing");
  snprintf(out, cap, "Playback     %s%s", playing ? "Pause" : "Play",
           (ss->controller_supported &
            SS_CTL_MASK(playing ? SS_CTL_PAUSE : SS_CTL_PLAY))
               ? ""
               : " (unavailable)");
}
static void fmt_pb_stop(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Stop         %s",
           (v->ss->controller_supported & SS_CTL_MASK(SS_CTL_STOP))
               ? ""
               : "(unavailable)");
}
static void fmt_pb_prev(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Previous     %s",
           (v->ss->controller_supported & SS_CTL_MASK(SS_CTL_PREVIOUS))
               ? ""
               : "(unavailable)");
}
static void fmt_pb_next(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Next         %s",
           (v->ss->controller_supported & SS_CTL_MASK(SS_CTL_NEXT))
               ? ""
               : "(unavailable)");
}
static void fmt_pb_seek(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Seek         %d s%s", seek_step_ms / 1000,
           (v->ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE))
               ? ""
               : " (unavailable)");
}
static void fmt_pb_seekstep(char* out, size_t cap, const ui_view_t* v) {
  (void)v;
  snprintf(out, cap, "Seek step    %d s", seek_step_ms / 1000);
}
static void fmt_pb_gvol(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Group volume %s",
           (v->ss->controller_supported & SS_CTL_MASK(SS_CTL_VOLUME)) &&
                   v->ss->controller_volume >= 0
               ? "5%"
               : "(unavailable)");
}
static void fmt_pb_gmute(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Group mute   %s",
           (v->ss->controller_supported & SS_CTL_MASK(SS_CTL_MUTE))
               ? (v->ss->controller_muted ? "on" : "off")
               : "(unavailable)");
}
static void fmt_pb_repeat(char* out, size_t cap, const ui_view_t* v) {
  const sendspin_t* ss = v->ss;
  if (ss->controller_supported &
      (SS_CTL_MASK(SS_CTL_REPEAT_OFF) | SS_CTL_MASK(SS_CTL_REPEAT_ONE) |
       SS_CTL_MASK(SS_CTL_REPEAT_ALL))) {
    static const char* repeat[] = {"off", "one", "all"};
    snprintf(out, cap, "Repeat       %s", repeat[ss->controller_repeat]);
  } else
    snprintf(out, cap, "Repeat       (unavailable)");
}
static void fmt_pb_shuffle(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Shuffle      %s",
           (v->ss->controller_supported &
            (SS_CTL_MASK(SS_CTL_SHUFFLE) | SS_CTL_MASK(SS_CTL_UNSHUFFLE)))
               ? (v->ss->controller_shuffle ? "on" : "off")
               : "(unavailable)");
}
static void fmt_pb_switch(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Switch group %s",
           (v->ss->controller_supported & SS_CTL_MASK(SS_CTL_SWITCH))
               ? ""
               : "(unavailable)");
}
static void fmt_pair_state(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "State        %s",
           v->ss->pair.ui_window ? "window open" : "closed");
}
static void fmt_pair_toggle(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "%s",
           v->ss->pair.ui_window ? "Close the pairing window"
                                 : "Open pairing window (6-digit code)");
}
static void fmt_pair_clientid(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Client ID    %s", v->id->client_id);
}
static void fmt_aud_vol(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Volume       %d%%%s", v->ss->volume,
           v->ss->muted ? "  (muted)" : "");
}
static void fmt_aud_mute(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Mute         %s", v->ss->muted ? "on" : "off");
}
static void fmt_aud_delay(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Output delay %d ms", v->ss->output_delay_ms);
}
static void fmt_aud_lat(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Wii latency  %d.%03d ms", v->latency_us / 1000,
           v->latency_us % 1000);
}
static void fmt_aud_buf(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Buffer       %d ms (%lu kB)", v->buffer_ms,
           (unsigned long)(audio_bytes_for_ms(v->buffer_ms) / 1024));
}
static void fmt_aud_clock(char* out, size_t cap, const ui_view_t* v) {
  s64 err = v->ss->clock_error_us;
  if (err < 0) err = 0;
  snprintf(out, cap, "Clock        %s  err %lld.%02lld ms  drift %lld ppm",
           v->ss->clock_synced ? "ok" : "..", (long long)(err / 1000),
           (long long)((err % 1000) / 10), (long long)v->ss->clock_drift_ppm);
}
static void fmt_app_mode(char* out, size_t cap, const ui_view_t* v) {
  (void)v;
  snprintf(out, cap, "UI mode      %s", ui_mode_name(ui_mode));
}
static void fmt_app_m_preset(char* out, size_t cap, const ui_view_t* v) {
  int p = settings_detect_modern_preset(v->ui);
  const char* name = (p == PRESET_SHOWCASE)  ? "Showcase"
                     : (p == PRESET_CALM)    ? "Calm"
                     : (p == PRESET_MINIMAL) ? "Minimal"
                                             : "Custom";
  snprintf(out, cap, "Preset %s", name);
}
static void fmt_app_r_preset(char* out, size_t cap, const ui_view_t* v) {
  int p = settings_detect_retro_preset(v->ui);
  const char* name = (p == PRESET_SHOWCASE)  ? "Showcase"
                     : (p == PRESET_CALM)    ? "Calm"
                     : (p == PRESET_MINIMAL) ? "Minimal"
                                             : "Custom";
  snprintf(out, cap, "Preset %s", name);
}
static void fmt_app_m_theme(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_THEME, v->ui->m_theme, val, sizeof val);
  snprintf(out, cap, "Colour theme %s", val);
}
static void fmt_app_r_theme(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_R_THEME, v->ui->r_theme, val, sizeof val);
  snprintf(out, cap, "Colour theme %s", val);
}
static void fmt_app_r_spec(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_R_SPECTRUM, v->ui->r_spectrum, val, sizeof val);
  snprintf(out, cap, "Retro spectrum %s", val);
}
static void fmt_app_led(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_DISC_LIGHT, v->disc_light, val, sizeof val);
  snprintf(out, cap, "Disc-slot LED %s", val);
}
static void fmt_app_led_bright(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_LED_BRIGHTNESS, v->ui->led_brightness, val,
                        sizeof val);
  snprintf(out, cap, "LED brightness %s", val);
}
static void fmt_app_led_source(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_LED_SOURCE, v->ui->led_source, val, sizeof val);
  snprintf(out, cap, "LED source %s", val);
}

static void fmt_app_led_decay(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_LED_DECAY, v->ui->led_decay, val, sizeof val);
  snprintf(out, cap, "LED decay %s", val);
}
static void fmt_app_osd(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_OSD_SECONDS, v->ui->osd_seconds, val, sizeof val);
  snprintf(out, cap, "OSD duration %s", val);
}
static void fmt_app_m_spec(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_SPECTRUM, v->ui->m_spectrum, val, sizeof val);
  snprintf(out, cap, "Modern spectrum %s", val);
}
static void fmt_app_m_bg(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_BACKGROUND, v->ui->m_background, val, sizeof val);
  snprintf(out, cap, "Background %s", val);
}
static void fmt_app_m_panel(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_PANEL, v->ui->m_panel, val, sizeof val);
  snprintf(out, cap, "Panel opacity %s", val);
}
static void fmt_app_m_peakkcaps(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_PEAK_CAPS, v->ui->m_peak_caps, val, sizeof val);
  snprintf(out, cap, "Peak caps %s", val);
}
static void fmt_app_m_peakfall(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_PEAK_FALL, v->ui->m_peak_fall, val, sizeof val);
  snprintf(out, cap, "Peak fall speed %s", val);
}
static void fmt_app_m_show_info(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_SHOW_INFO, v->ui->m_show_info, val, sizeof val);
  snprintf(out, cap, "Artist row %s", val);
}
static void fmt_app_m_show_album(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_M_SHOW_ALBUM, v->ui->m_show_album, val, sizeof val);
  snprintf(out, cap, "Album row %s", val);
}
static void fmt_app_r_show_level(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_R_SHOW_LEVEL, v->ui->r_show_level, val, sizeof val);
  snprintf(out, cap, "Retro level row %s", val);
}
static void fmt_app_r_show_beat(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_R_SHOW_BEAT, v->ui->r_show_beat, val, sizeof val);
  snprintf(out, cap, "Retro beat %s", val);
}
static void fmt_app_r_show_album(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_R_SHOW_ALBUM, v->ui->r_show_album, val, sizeof val);
  snprintf(out, cap, "Retro album row %s", val);
}
static void fmt_app_saver(char* out, size_t cap, const ui_view_t* v) {
  char val[32];
  settings_format_value(SET_SAVER_STYLE, v->ui->saver_style, val, sizeof val);
  snprintf(out, cap, "Screen saver %s", val);
}

static void fmt_app_sleep(char* out, size_t cap, const ui_view_t* v) {
  if (v->screen_sleep_min == 0)
    snprintf(out, cap, "Screen sleep Never");
  else
    snprintf(out, cap, "Screen sleep %d minute%s", v->screen_sleep_min,
             v->screen_sleep_min == 1 ? "" : "s");
}
static void fmt_app_cal(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Screen calibration  w%+d x%+d y%+d", v->disp_width,
           v->disp_shift_x, v->disp_shift_y);
}
static void fmt_diag_audio(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Audio  played %lu  late %lu",
           (unsigned long)v->as->played_chunks,
           (unsigned long)v->as->late_frames);
}
static void fmt_diag_gaps(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Gaps %lu  underrun %lu  DMA %lu",
           (unsigned long)v->as->gap_frames,
           (unsigned long)v->as->underrun_frames,
           (unsigned long)v->as->dma_calls);
}
static void fmt_diag_viz(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Viz    rx %lu  drop %lu  late %lu",
           (unsigned long)v->vv->rx, (unsigned long)v->vv->dropped,
           (unsigned long)v->vv->late);
}
static void fmt_diag_heap(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Heap   %lu K  (low %lu K)",
           (unsigned long)(v->heap_free / 1024),
           (unsigned long)(v->heap_low / 1024));
}
static void fmt_diag_stack(char* out, size_t cap, const ui_view_t* v) {
  snprintf(out, cap, "Net stack free %lu K",
           (unsigned long)(v->stack_free / 1024));
}

/* ---- page tables: adding an option is one line here ---- */
static const menu_item_t root_items[] = {
    {.label = "Server & connection", .kind = MI_PAGE, .target = PAGE_SERVER},
    {.label = "Playback controls", .kind = MI_PAGE, .target = PAGE_PLAYBACK},
    {.label = "Pairing", .kind = MI_PAGE, .target = PAGE_PAIRING},
    {.label = "Audio & sync", .kind = MI_PAGE, .target = PAGE_AUDIO},
    {.label = "Appearance", .kind = MI_PAGE, .target = PAGE_APPEARANCE},
    {.label = "Diagnostics", .kind = MI_PAGE, .target = PAGE_DIAG},
};
static const menu_item_t server_items[] = {
    {.label = "Server URL",
     .kind = MI_ACTION,
     .action = UI_EDIT_URL,
     .fmt = fmt_srv_url},
    {.label = "Player name",
     .kind = MI_ACTION,
     .action = UI_EDIT_NAME,
     .fmt = fmt_srv_name},
    {.label = "Allow unpaired",
     .kind = MI_ACTION,
     .action = UI_TOGGLE_UNPAIRED,
     .fmt = fmt_srv_unpaired},
    {.label = "Auto reconnect",
     .kind = MI_ACTION,
     .action = UI_TOGGLE_RECONNECT,
     .fmt = fmt_srv_reconnect},
    {.label = "Credential", .kind = MI_INFO, .fmt = fmt_srv_cred},
    {.label = "Roles", .kind = MI_INFO, .fmt = fmt_srv_roles},
    {.label = "IP address", .kind = MI_INFO, .fmt = fmt_srv_ip},
    {.label = "Reconnect now", .kind = MI_ACTION, .action = UI_RECONNECT},
};
static const menu_item_t playback_items[] = {
    {.label = "Playback",
     .kind = MI_ACTION,
     .act = act_playback,
     .fmt = fmt_pb_play},
    {.label = "Stop", .kind = MI_ACTION, .act = act_stop, .fmt = fmt_pb_stop},
    {.label = "Previous",
     .kind = MI_ACTION,
     .act = act_previous,
     .fmt = fmt_pb_prev},
    {.label = "Next", .kind = MI_ACTION, .act = act_next, .fmt = fmt_pb_next},
    {.label = "Seek", .kind = MI_VALUE, .act = act_seek, .fmt = fmt_pb_seek},
    {.label = "Seek step",
     .kind = MI_VALUE,
     .act = act_seek_step,
     .fmt = fmt_pb_seekstep},
    {.label = "Group volume",
     .kind = MI_VALUE,
     .act = act_group_volume,
     .fmt = fmt_pb_gvol},
    {.label = "Group mute",
     .kind = MI_ACTION,
     .act = act_group_mute,
     .fmt = fmt_pb_gmute},
    {.label = "Repeat",
     .kind = MI_ACTION,
     .act = act_repeat,
     .fmt = fmt_pb_repeat},
    {.label = "Shuffle",
     .kind = MI_ACTION,
     .act = act_shuffle,
     .fmt = fmt_pb_shuffle},
    {.label = "Switch group",
     .kind = MI_ACTION,
     .act = act_switch,
     .fmt = fmt_pb_switch},
};
static const menu_item_t pairing_items[] = {
    {.label = "State", .kind = MI_INFO, .fmt = fmt_pair_state},
    {.label = "Pairing window",
     .kind = MI_ACTION,
     .action = UI_PAIR_TOGGLE,
     .fmt = fmt_pair_toggle},
    {.label = "Client ID", .kind = MI_INFO, .fmt = fmt_pair_clientid},
};
static const menu_item_t audio_items[] = {
    {.label = "Volume",
     .kind = MI_VALUE,
     .minus = UI_VOL_DOWN,
     .plus = UI_VOL_UP,
     .fmt = fmt_aud_vol},
    {.label = "Mute",
     .kind = MI_ACTION,
     .action = UI_MUTE,
     .fmt = fmt_aud_mute},
    {.label = "Output delay",
     .kind = MI_VALUE,
     .minus = UI_DELAY_DOWN,
     .plus = UI_DELAY_UP,
     .fmt = fmt_aud_delay},
    {.label = "Wii latency",
     .kind = MI_VALUE,
     .minus = UI_LAT_DOWN,
     .plus = UI_LAT_UP,
     .fmt = fmt_aud_lat},
    {.label = "Buffer",
     .kind = MI_VALUE,
     .minus = UI_BUF_DOWN,
     .plus = UI_BUF_UP,
     .fmt = fmt_aud_buf},
    {.label = "Clock", .kind = MI_INFO, .fmt = fmt_aud_clock},
};

static const menu_item_t app_modern_items[] = {
    {.label = "UI mode",
     .kind = MI_ACTION,
     .action = UI_MODE_NEXT,
     .fmt = fmt_app_mode},
    {.label = "Colour theme",
     .kind = MI_VALUE,
     .setting_id = SET_M_THEME,
     .fmt = fmt_app_m_theme},
    {.label = "Background & panel", .kind = MI_PAGE, .target = PAGE_APP_BG},
    {.label = "Now Playing card", .kind = MI_PAGE, .target = PAGE_APP_CARD},
    {.label = "Spectrum", .kind = MI_PAGE, .target = PAGE_APP_SPEC},
    {.label = "Preset",
     .kind = MI_VALUE,
     .setting_id = SET_M_PRESET,
     .fmt = fmt_app_m_preset},
    {.label = "Disc-slot LED",
     .kind = MI_VALUE,
     .setting_id = SET_DISC_LIGHT,
     .fmt = fmt_app_led},
    {.label = "LED brightness",
     .kind = MI_VALUE,
     .setting_id = SET_LED_BRIGHTNESS,
     .fmt = fmt_app_led_bright},
    {.label = "LED decay",
     .kind = MI_VALUE,
     .setting_id = SET_LED_DECAY,
     .fmt = fmt_app_led_decay},
    {.label = "LED source",
     .kind = MI_VALUE,
     .setting_id = SET_LED_SOURCE,
     .fmt = fmt_app_led_source},
    {.label = "OSD duration",
     .kind = MI_VALUE,
     .setting_id = SET_OSD_SECONDS,
     .fmt = fmt_app_osd},
    {.label = "Screen sleep",
     .kind = MI_VALUE,
     .minus = UI_SLEEP_DOWN,
     .plus = UI_SLEEP_UP,
     .fmt = fmt_app_sleep},
    {.label = "Screen saver",
     .kind = MI_VALUE,
     .setting_id = SET_SAVER_STYLE,
     .fmt = fmt_app_saver},
    {.label = "LED self-test (4 x 1 s on/off)",
     .kind = MI_ACTION,
     .action = UI_LED_TEST},
    {.label = "Screen calibration",
     .kind = MI_ACTION,
     .action = UI_CALIBRATE,
     .fmt = fmt_app_cal},
};
static const menu_item_t app_retro_items[] = {
    {.label = "UI mode",
     .kind = MI_ACTION,
     .action = UI_MODE_NEXT,
     .fmt = fmt_app_mode},
    {.label = "Colour theme",
     .kind = MI_VALUE,
     .setting_id = SET_R_THEME,
     .fmt = fmt_app_r_theme},
    {.label = "Preset",
     .kind = MI_VALUE,
     .setting_id = SET_R_PRESET,
     .fmt = fmt_app_r_preset},
    {.label = "Retro spectrum",
     .kind = MI_VALUE,
     .setting_id = SET_R_SPECTRUM,
     .fmt = fmt_app_r_spec},
    {.label = "Retro level row",
     .kind = MI_VALUE,
     .setting_id = SET_R_SHOW_LEVEL,
     .fmt = fmt_app_r_show_level},
    {.label = "Retro beat",
     .kind = MI_VALUE,
     .setting_id = SET_R_SHOW_BEAT,
     .fmt = fmt_app_r_show_beat},
    {.label = "Retro album row",
     .kind = MI_VALUE,
     .setting_id = SET_R_SHOW_ALBUM,
     .fmt = fmt_app_r_show_album},
    {.label = "Disc-slot LED",
     .kind = MI_VALUE,
     .setting_id = SET_DISC_LIGHT,
     .fmt = fmt_app_led},
    {.label = "LED brightness",
     .kind = MI_VALUE,
     .setting_id = SET_LED_BRIGHTNESS,
     .fmt = fmt_app_led_bright},
    {.label = "LED decay",
     .kind = MI_VALUE,
     .setting_id = SET_LED_DECAY,
     .fmt = fmt_app_led_decay},
    {.label = "LED source",
     .kind = MI_VALUE,
     .setting_id = SET_LED_SOURCE,
     .fmt = fmt_app_led_source},
    {.label = "OSD duration",
     .kind = MI_VALUE,
     .setting_id = SET_OSD_SECONDS,
     .fmt = fmt_app_osd},
    {.label = "Screen sleep",
     .kind = MI_VALUE,
     .minus = UI_SLEEP_DOWN,
     .plus = UI_SLEEP_UP,
     .fmt = fmt_app_sleep},
    {.label = "LED self-test (4 x 1 s on/off)",
     .kind = MI_ACTION,
     .action = UI_LED_TEST},
};
static const menu_item_t app_bg_items[] = {
    {.label = "Background",
     .kind = MI_VALUE,
     .setting_id = SET_M_BACKGROUND,
     .fmt = fmt_app_m_bg},
    {.label = "Panel opacity",
     .kind = MI_VALUE,
     .setting_id = SET_M_PANEL,
     .fmt = fmt_app_m_panel},
};
static const menu_item_t app_card_items[] = {
    {.label = "Artist row",
     .kind = MI_VALUE,
     .setting_id = SET_M_SHOW_INFO,
     .fmt = fmt_app_m_show_info},
    {.label = "Album row",
     .kind = MI_VALUE,
     .setting_id = SET_M_SHOW_ALBUM,
     .fmt = fmt_app_m_show_album},
};
static const menu_item_t app_spec_items[] = {
    {.label = "Spectrum style",
     .kind = MI_VALUE,
     .setting_id = SET_M_SPECTRUM,
     .fmt = fmt_app_m_spec},
    {.label = "Peak caps",
     .kind = MI_VALUE,
     .setting_id = SET_M_PEAK_CAPS,
     .fmt = fmt_app_m_peakkcaps},
    {.label = "Peak fall speed",
     .kind = MI_VALUE,
     .setting_id = SET_M_PEAK_FALL,
     .fmt = fmt_app_m_peakfall},
};
static const menu_item_t diag_items[] = {
    {.label = "Audio", .kind = MI_INFO, .fmt = fmt_diag_audio},
    {.label = "Gaps", .kind = MI_INFO, .fmt = fmt_diag_gaps},
    {.label = "Viz", .kind = MI_INFO, .fmt = fmt_diag_viz},
    {.label = "Heap", .kind = MI_INFO, .fmt = fmt_diag_heap},
    {.label = "Net stack", .kind = MI_INFO, .fmt = fmt_diag_stack},
    {.label = "Write stats to log.txt", .kind = MI_ACTION, .action = UI_STATS},
};

static const menu_page_t menu_pages[PAGE_COUNT] = {
    [PAGE_ROOT] = {"SETUP", root_items, (int)ARRAY_SIZE(root_items)},
    [PAGE_SERVER] = {"SERVER & CONNECTION", server_items,
                     (int)ARRAY_SIZE(server_items)},
    [PAGE_PLAYBACK] = {"PLAYBACK CONTROLS", playback_items,
                       (int)ARRAY_SIZE(playback_items)},
    [PAGE_PAIRING] = {"PAIRING", pairing_items, (int)ARRAY_SIZE(pairing_items)},
    [PAGE_AUDIO] = {"AUDIO & SYNC", audio_items, (int)ARRAY_SIZE(audio_items)},
    [PAGE_APPEARANCE] = {"APPEARANCE", app_modern_items,
                         (int)ARRAY_SIZE(app_modern_items)},
    [PAGE_APP_MODERN] = {"APPEARANCE  //  MODERN", app_modern_items,
                         (int)ARRAY_SIZE(app_modern_items)},
    [PAGE_APP_RETRO] = {"APPEARANCE  //  RETRO", app_retro_items,
                        (int)ARRAY_SIZE(app_retro_items)},
    [PAGE_APP_BG] = {"BACKGROUND & PANEL", app_bg_items,
                     (int)ARRAY_SIZE(app_bg_items), PAGE_APP_MODERN},
    [PAGE_APP_CARD] = {"NOW PLAYING CARD", app_card_items,
                       (int)ARRAY_SIZE(app_card_items), PAGE_APP_MODERN},
    [PAGE_APP_SPEC] = {"SPECTRUM", app_spec_items,
                       (int)ARRAY_SIZE(app_spec_items), PAGE_APP_MODERN},
    [PAGE_DIAG] = {"DIAGNOSTICS", diag_items, (int)ARRAY_SIZE(diag_items)},
};

static void menu_item_text(const menu_item_t* it, const ui_view_t* v, char* out,
                           size_t cap) {
  if (it->fmt)
    it->fmt(out, cap, v);
  else
    snprintf(out, cap, "%s", it->label);
}
static int row_is_value(int p, int i) {
  return menu_pages[p].items[i].kind == MI_VALUE;
}
static int pending_setting_id = -1;
static int pending_setting_dir = 0;

/* dir: 0 = A press, -1 / +1 = stepper or Left/Right. */
static u32 menu_dispatch(int row, const sendspin_t* ss, int dir) {
  const menu_item_t* it = &menu_pages[page].items[row];
  if (it->kind == MI_VALUE) {
    if (!dir) return UI_DIRTY;
    if (it->act) return it->act(ss, dir);
    if (it->setting_id > SET_NONE) {
      pending_setting_id = it->setting_id;
      pending_setting_dir = dir;
      return UI_SETTING_ADJUST | UI_DIRTY;
    }
    return dir < 0 ? it->minus : it->plus;
  }
  if (it->kind == MI_ACTION) {
    if (it->act) return it->act(ss, 0);
    return it->action;
  }
  return UI_NONE;
}
static int menu_visible_rows(int n) {
  return n < MENU_VIS_ROWS ? n : MENU_VIS_ROWS;
}
/* Keep the selection inside the Modern scroll window. Harmless in Retro,
 * which compresses its grid instead of scrolling. */
static void menu_ensure_visible(void) {
  int n = menu_pages[page].count;
  int vis = menu_visible_rows(n);
  if (sel < menu_top) menu_top = sel;
  if (sel >= menu_top + vis) menu_top = sel - vis + 1;
  if (menu_top > n - vis) menu_top = n - vis;
  if (menu_top < 0) menu_top = 0;
}

static int resolve_page(int p) {
  if (p == PAGE_APPEARANCE)
    return ui_mode_is_modern() ? PAGE_APP_MODERN : PAGE_APP_RETRO;
  return p;
}

/* The UI mode changed under us. If an appearance page is open, re-resolve it
 * so its rows match the newly-active mode, instead of making the operator back
 * out and re-enter. Modern-only sub-pages collapse to the mode's top page. */
void ui_retheme_menu(void) {
  if (!menu_open) return;
  if (page == PAGE_APPEARANCE || page == PAGE_APP_MODERN ||
      page == PAGE_APP_RETRO || page == PAGE_APP_BG || page == PAGE_APP_CARD ||
      page == PAGE_APP_SPEC) {
    page = resolve_page(PAGE_APPEARANCE);
    sel = 0;
    menu_top = 0;
  }
}

/* ---- player transport slots --------------------------------------------
 * One resolver for draw, pointer and d-pad. A slot exists only when the
 * server advertises its commands, so a small capability mask collapses the
 * row to the classic previous / play / next trio automatically. */
static int slot_command(int slot, const sendspin_t* ss) {
  switch (slot) {
    case SLOT_SHUFFLE:
      return ss->controller_shuffle ? SS_CTL_UNSHUFFLE : SS_CTL_SHUFFLE;
    case SLOT_PREV:
      return SS_CTL_PREVIOUS;
    case SLOT_PLAY:
      return !strcmp(ss->playback_state, "playing") ? SS_CTL_PAUSE
                                                    : SS_CTL_PLAY;
    case SLOT_NEXT:
      return SS_CTL_NEXT;
    case SLOT_REPEAT: {
      const int order[3] = {SS_CTL_REPEAT_OFF, SS_CTL_REPEAT_ONE,
                            SS_CTL_REPEAT_ALL};
      for (int step = 1; step <= 3; step++) {
        int c = order[(ss->controller_repeat + step) % 3];
        if (ss->controller_supported & SS_CTL_MASK(c)) return c;
      }
      return SS_CTL_REPEAT_OFF;
    }
    default:
      return SS_CTL_PLAY;
  }
}
static int slot_enabled(int slot, const sendspin_t* ss) {
  switch (slot) {
    case SLOT_SHUFFLE:
      return (ss->controller_supported & (SS_CTL_MASK(SS_CTL_SHUFFLE) |
                                          SS_CTL_MASK(SS_CTL_UNSHUFFLE))) != 0;
    case SLOT_PREV:
      return (ss->controller_supported & SS_CTL_MASK(SS_CTL_PREVIOUS)) != 0;
    case SLOT_PLAY:
      return (ss->controller_supported &
              (SS_CTL_MASK(SS_CTL_PLAY) | SS_CTL_MASK(SS_CTL_PAUSE))) != 0;
    case SLOT_NEXT:
      return (ss->controller_supported & SS_CTL_MASK(SS_CTL_NEXT)) != 0;
    case SLOT_REPEAT:
      return (ss->controller_supported &
              (SS_CTL_MASK(SS_CTL_REPEAT_OFF) | SS_CTL_MASK(SS_CTL_REPEAT_ONE) |
               SS_CTL_MASK(SS_CTL_REPEAT_ALL))) != 0;
    case SLOT_GROUP:
      /* Group volume needs a real group, a known group volume and server
       * volume support. Solo playback leaves the chip read-only. */
      return ss->group_name[0] && strcmp(ss->group_name, "-") != 0 &&
             ss->controller_volume >= 0 &&
             (ss->controller_supported & SS_CTL_MASK(SS_CTL_VOLUME)) != 0;
    case SLOT_MENU:
      return 1;
    default:
      return 0;
  }
}
static int slot_step(int from, int dir, const sendspin_t* ss) {
  for (int i = from + dir; i >= SLOT_SHUFFLE && i <= SLOT_REPEAT; i += dir)
    if (slot_enabled(i, ss)) return i;
  return from;
}
static int slot_first(const sendspin_t* ss) {
  for (int i = SLOT_SHUFFLE; i <= SLOT_REPEAT; i++)
    if (slot_enabled(i, ss)) return i;
  return -1;
}

/* ---- Retro player ---- */
static void draw_spectrum(const viz_view_t* v) {
  if (retro_spec == RSPEC_OFF) {
    for (int r = 0; r < SPEC_ROWS; r++) blank(SPEC_TOP + r);
    return;
  }
  int colour = (retro_spec == RSPEC_COLOUR);
  int blocks = (retro_spec == RSPEC_BLOCKS);
  int peaks_only = (retro_spec == RSPEC_PEAKS);
  for (int r = 0; r < SPEC_ROWS; r++) {
    int from_bottom = SPEC_ROWS - r;
    printf("\x1b[%d;1H", SPEC_TOP + r);
    for (int i = 0; i < SPEC_BINS; i++) {
      int val = (i < v->n_bins) ? v->bins[i] : 0;
      int pk = (i < v->n_bins) ? v->peak[i] : 0;
      int h = (val * SPEC_ROWS + 32767) / 65535;
      int ph = (pk * SPEC_ROWS + 32767) / 65535;
      if (!peaks_only && h >= from_bottom) {
        /* The console font has no block glyphs, so the modes differ by
         * colour treatment: COLOUR gradients accent->dim, BLOCKS is a flat
         * accent slab, ASCII is uncoloured. Every cell stays 3 columns wide
         * so the grid never shifts. */
        if (colour)
          printf("%s## ", (from_bottom >= SPEC_ROWS) ? ACC : DIM);
        else if (blocks)
          printf("%s## ", ACC);
        else
          printf("## ");
      } else if (ph == from_bottom && ph > 0) {
        if (colour || blocks || peaks_only)
          printf("%s-- ", TXT);
        else
          printf("-- ");
      } else {
        printf("   ");
      }
    }
    printf("%s ", (colour || blocks || peaks_only) ? RST : "");
  }
}

static void draw_level(const viz_view_t* v) {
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
  if (retro_show_level && retro_show_beat)
    row(23, " LOUD [%s]  BEAT %c%c  PEAK [%s]  %5u Hz", bar,
        v->beat ? '*' : ' ', (v->beat && v->downbeat) ? 'B' : ' ', pk,
        (unsigned)v->f_hz);
  else if (retro_show_level)
    row(23, " LOUD [%s]  PEAK [%s]  %5u Hz", bar, pk, (unsigned)v->f_hz);
  else if (retro_show_beat)
    row(23, " BEAT %c%c", v->beat ? '*' : ' ',
        (v->beat && v->downbeat) ? 'B' : ' ');
  else
    blank(23);
}

static void draw_player(const ui_view_t* v) {
  const sendspin_t* ss = v->ss;
  char pos[80];
  int hm = ss->meta_cur.valid;
  position_line(ss, pos, sizeof pos);
  rowc(1, ACC, "  WiiSpin %s                                          [B] Menu",
       WIISPIN_VERSION);
  rowc(2, DIM,
       "  "
       "-----------------------------------------------------------------------"
       "-");
  rowc(3, ACC, "  NOW PLAYING");
  row(4, "    Title     %s",
      hm ? dash(ss->meta_cur.title) : "(nothing playing)");
  row(5, "    Artist    %s", hm ? dash(ss->meta_cur.artist) : "");
  if (retro_show_album)
    row(6, "    Album     %s", hm ? dash(ss->meta_cur.album) : "");
  else
    blank(6);
  row(7, "    Position  %s", hm ? pos : "");
  blank(8);
  row(9, "    Server    %-24s  State  %s", ss->server_name, ss->playback_state);
  row(10, "    Group     %s", dash(ss->group_name));
  row(11, "    Vol %3d%%%s   Delay %d ms   Buf %lu kB   Clk %s", ss->volume,
      ss->muted ? " MUTE" : "     ", ss->output_delay_ms,
      (unsigned long)(v->as->queued_bytes / 1024),
      ss->clock_synced ? "ok" : "..");
  row(12, "    %s", ss->status);
  if (v->pair_hold)
    rowc(13, ACC, "  Pairing window open - press B, then Pairing");
  else
    row(13, "  %s", v->msg);
  blank(14);
  if (v->vv->active && !v->pair_hold) {
    row(15, "  SPECTRUM  %d bins / %d Hz   disc LED %s", v->vv->n_bins,
        v->vv->rate_max, led_state());
    draw_spectrum(v->vv);
    draw_level(v->vv);
  } else {
    row(15, "  SPECTRUM  %s   disc LED %s",
        v->pair_hold ? "paused for pairing"
                     : (ss->viz_role ? "waiting..." : "role off"),
        led_state());
    for (int r = SPEC_TOP; r < SPEC_TOP + SPEC_ROWS; r++) blank(r);
    blank(23);
  }
  rowc(24, MUT, "  B setup   HOME exit menu   Use Setup > Playback Controls");
}

/* ---- Retro setup: same table, compressed grid (no scroll needed) ---- */
static void draw_menu(const ui_view_t* v) {
  char text[200];
  const menu_page_t* pg = &menu_pages[page];
  int n = pg->count;
  int bot = box_bot;
  int content_last = bot - 3;
  int r_info1 = bot - 7, r_info2 = bot - 6, r_msg = bot - 4;
  int first = 5, spacing = 2, last;
  if (sel >= n) sel = n - 1;
  if (sel < 0) sel = 0;
  if (first + (n - 1) * 2 > r_info1 - 1) spacing = 1;
  last = first + (n - 1) * spacing;
  if (last > content_last) last = content_last;
  box_rule(1);
  box_row(2, ACC, "  WIISPIN // %s", pg->title);
  box_rule(3);
  for (int r = 4; r <= content_last; r++) box_row(r, NULL, "%s", "");
  for (int i = 0; i < n; i++) {
    int r = first + i * spacing;
    if (r > content_last) break;
    menu_item_text(&pg->items[i], v, text, sizeof text);
    if (i == sel)
      box_row(r, ACC, "  > %s%s", text, row_is_value(page, i) ? "   < >" : "");
    else
      box_row(r, TXT, "    %s", text);
  }
  if (page == PAGE_ROOT) {
    if (r_info1 > last && r_info1 <= content_last)
      box_row(r_info1, MUT, "  Server %s   State %s   Clock %s",
              v->ss->server_name, v->ss->playback_state,
              v->ss->clock_synced ? "ok" : "..");
    if (r_info2 > last && r_info2 <= content_last)
      box_row(r_info2, MUT, "  Vol %d%%%s   Delay %d ms   LED %s",
              v->ss->volume, v->ss->muted ? " MUTE" : "",
              v->ss->output_delay_ms, led_state());
    if (r_msg > last && r_msg <= content_last) {
      if (v->msg[0])
        box_row(r_msg, ACC, "  %.72s", v->msg);
      else if (v->reconnecting)
        box_row(r_msg, MUT, "  Reconnecting in %lld s (attempt %d)",
                (long long)v->reconnect_secs, v->attempts);
      else if (v->disconnected)
        box_row(r_msg, MUT, "  Disconnected - Server > Reconnect now");
    }
  } else if (page == PAGE_SERVER) {
    if (r_info1 > last && r_info1 <= content_last)
      box_row(r_info1, MUT, "  Default URL: ws://****:8927/sendspin");
    if (r_info2 > last && r_info2 <= content_last)
      box_row(r_info2, MUT,
              "  Replace **** with the Music Assistant server IP.");
  } else if (page == PAGE_PLAYBACK) {
    if (r_info1 > last && r_info1 <= content_last)
      box_row(r_info1, MUT, "  Uses controller@v1 when active and supported.");
    if (r_info2 > last && r_info2 <= content_last)
      box_row(r_info2, MUT, "  Left/Right adjusts seek and group volume.");
  } else if (page == PAGE_APPEARANCE || page == PAGE_APP_MODERN ||
             page == PAGE_APP_RETRO) {
    if (r_info1 > last && r_info1 <= content_last)
      box_row(r_info1, MUT,
              "  Themes: green, amber, blue, mono, cyan, purple, rose.");
    if (r_info2 > last && r_info2 <= content_last)
      box_row(r_info2, MUT, "  Sleep 0 = never; wakes on any Wiimote button.");
  } else if (page == PAGE_AUDIO) {
    if (r_info1 > last && r_info1 <= content_last)
      box_row(r_info1, MUT, "  Left/Right changes the highlighted value.");
    if (r_info2 > last && r_info2 <= content_last)
      box_row(r_info2, MUT,
              "  Buffer survives Wi-Fi drops; reconnect to apply.");
  } else if (page == PAGE_PAIRING) {
    if (r_info1 > last && r_info1 <= content_last)
      box_row(r_info1, MUT,
              "  In Music Assistant: Pair device, then pairing code.");
    if (r_info2 > last && r_info2 <= content_last)
      box_row(r_info2, MUT,
              "  Opening the window is the required local gesture.");
  }
  box_rule(bot - 2);
  if (page == PAGE_ROOT)
    box_row(bot - 1, MUT, "  Up/Down move   A select   B player   HOME menu");
  else
    box_row(bot - 1, MUT,
            "  Up/Down move   Left/Right adjust   A select   B back");
  box_rule(bot);
}

/* ---- pairing code, big digits ---- */
static const u8 DIGIT_ROWS[10][5] = {
    {0x0E, 0x11, 0x11, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x06, 0x08, 0x1F}, {0x0E, 0x11, 0x06, 0x11, 0x0E},
    {0x02, 0x06, 0x0A, 0x1F, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x1E},
    {0x0E, 0x10, 0x1E, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08},
    {0x0E, 0x11, 0x0E, 0x11, 0x0E}, {0x0E, 0x11, 0x0F, 0x01, 0x0E}};
static void draw_code(const ui_view_t* v, const char* code) {
  int d[6];
  int bot = box_bot, inner = box_w - 2;
  int x0 = (inner - 38) / 2;
  if (x0 < 0) x0 = 0;
  d[0] = code[0] - '0';
  d[1] = code[1] - '0';
  d[2] = code[2] - '0';
  d[3] = code[4] - '0';
  d[4] = code[5] - '0';
  d[5] = code[6] - '0';
  box_rule(1);
  box_row(2, ACC, "  PAIRING CODE");
  box_rule(3);
  for (int r = 4; r <= bot - 3; r++) box_row(r, NULL, "%s", "");
  for (int line = 0; line < 5; line++) {
    char buf[128];
    if (inner > 126) inner = 126;
    memset(buf, ' ', inner);
    buf[inner] = 0;
    for (int i = 0; i < 6; i++) {
      int x = x0 + i * 6 + (i >= 3 ? 2 : 0);
      u8 bits = DIGIT_ROWS[d[i]][line];
      if (x + 5 > inner) continue;
      for (int c = 0; c < 5; c++)
        if (bits & (1u << (4 - c))) buf[x + c] = '#';
    }
    box_row(6 + line, ACC, "%s", buf);
  }
  if (bot - 11 > 10)
    box_row(bot - 11, TXT, "      Enter this code in Music Assistant");
  if (bot - 9 > 10)
    box_row(bot - 9, MUT, "      Output is paused while the code is shown.");
  if (bot - 8 > 10)
    box_row(bot - 8, MUT, "      The window stays open for five minutes.");
  if (v->msg[0] && bot - 6 > 10) box_row(bot - 6, ACC, "  %.72s", v->msg);
  box_rule(bot - 2);
  box_row(bot - 1, MUT, "  B cancels pairing   +/- volume   HOME menu");
  box_rule(bot);
}

/* ---- Modern primitives ---- */
static u32 gx_accent(void) {
  if (theme == UI_THEME_AUTO) return pal_valid ? pal_accent : 0x71F2A5FF;
  switch (theme) {
    case UI_THEME_AMBER:
      return 0xFFC36AFF;
    case UI_THEME_BLUE:
      return 0x78A9FFFF;
    case UI_THEME_MONO:
      return 0xFFFFFFFF;
    case UI_THEME_CYAN:
      return 0x55E5FFFF;
    case UI_THEME_PURPLE:
      return 0xC29BFFFF;
    case UI_THEME_ROSE:
      return 0xFF82A7FF;
    default:
      return 0x71F2A5FF;
  }
}
static u32 gx_alpha(u32 rgba, u32 a) {
  return (rgba & 0xFFFFFF00u) | (a & 0xFF);
}
static void gx_round_rect(int x, int y, int width, int height, int radius,
                          u32 color) {
  ui_gx_round_rect(x, y, width, height, radius, color);
}
/* Truncate to a pixel width, marking the cut with "...". Advances are cached
 * in ui_gx.c so this is array lookups, not font calls. */
static void gx_fit(char* out, size_t cap, int size, const char* text,
                   int max_width) {
  out[0] = 0;
  if (!text || cap < 2 || max_width <= 0) return;
  snprintf(out, cap, "%s", text);
  if (ui_gx_text_width(size, out) <= max_width) return;
  int ell = ui_gx_text_width(size, "...");
  size_t n = strlen(out);
  while (n) {
    n--;
    out[n] = 0;
    if (ui_gx_text_width(size, out) + ell <= max_width) {
      if (n + 4 <= cap) {
        out[n] = '.';
        out[n + 1] = '.';
        out[n + 2] = '.';
        out[n + 3] = 0;
      }
      return;
    }
  }
  out[0] = 0;
}
static void gx_text_limited(int x, int y, int size, u32 color, const char* text,
                            int max_width) {
  char line[192];
  gx_fit(line, sizeof line, size, text, max_width);
  if (line[0]) ui_gx_text(x, y, size, color, line);
}
static void gx_text_right(int right, int y, int size, u32 color,
                          const char* text, int max_width) {
  char line[192];
  gx_fit(line, sizeof line, size, text, max_width);
  if (line[0])
    ui_gx_text(right - ui_gx_text_width(size, line), y, size, color, line);
}
static void gx_text_centred(int cx, int y, int size, u32 color,
                            const char* text) {
  ui_gx_text(cx - ui_gx_text_width(size, text) / 2, y, size, color, text);
}

/* Panel opacity presets. Pure black; only alpha differs, so album art reads
 * through by a controlled amount. Now Playing is deliberately lighter than
 * Setup. Tune these four numbers and nothing else. */
#define PANEL_NOW_TOP 0x0000005Au
#define PANEL_NOW_BOTTOM 0x0000008Cu
#define PANEL_MENU_TOP 0x000000B4u
#define PANEL_MENU_BOTTOM 0x000000E0u
/* In Auto theme, swap the panels' black fill for the album's background_dark
 * so the spec's contrast guarantee applies to the pixels actually drawn. The
 * alpha is untouched, so glass depth is unchanged. No palette, no theme=Auto,
 * or a server that omits background_dark -> pure black as before. */
static u32 panel_tint(u32 base) {
  if (theme != UI_THEME_AUTO || !pal_bg) return base;
  return (pal_bg & 0xFFFFFF00u) | (base & 0xFFu);
}

static void gx_glass_panel_a(int x, int y, int width, int height, int radius,
                             u32 top, u32 bottom) {
  gx_round_rect(x, y, width, height, radius, 0xFFFFFF18);
  ui_gx_round_gradient(x + 2, y + 2, width - 4, height - 4, radius - 2,
                       panel_tint(top), panel_tint(bottom));
  gx_round_rect(x + 20, y + 3, width - 40, 1, 0, 0xFFFFFF20);
}
static void gx_glass_panel(int x, int y, int width, int height, int radius) {
  gx_glass_panel_a(x, y, width, height, radius, PANEL_MENU_TOP,
                   PANEL_MENU_BOTTOM);
}
/* Panel opacity ladder (Track A). NORMAL is the long-standing look; LIGHT
 * lets more album art through, HEAVY reads more solid. */
static void panel_mode_alpha(int mode, u32* top, u32* bottom) {
  switch (mode) {
    case PANEL_LIGHT:
      *top = 0x00000040u;
      *bottom = 0x00000068u;
      break;
    case PANEL_HEAVY:
      *top = 0x000000A4u;
      *bottom = 0x000000E0u;
      break;
    default:
      *top = PANEL_NOW_TOP;
      *bottom = PANEL_NOW_BOTTOM;
      break;
  }
}
static void gx_glass_panel_player(int x, int y, int w, int h, int r, int mode) {
  u32 top, bottom;
  panel_mode_alpha(mode, &top, &bottom);
  gx_glass_panel_a(x, y, w, h, r, top, bottom);
}

/* One button language for the whole Modern UI: light border, dark glass fill,
 * accent tint for the primary action, accent ring only for d-pad focus. */
static void gx_button(int x, int y, int w, int h, int r, int hover, int focus,
                      int primary, int enabled, u32 accent) {
  u32 border = focus ? accent : (hover && enabled ? 0xC8DCECAA : 0x93AABC58);
  gx_round_rect(x, y, w, h, r, border);
  gx_round_rect(x + 2, y + 2, w - 4, h - 4, r - 2,
                enabled ? 0x0B131BC8 : 0x0B131B78);
  if (enabled && primary)
    gx_round_rect(x + 2, y + 2, w - 4, h - 4, r - 2,
                  gx_alpha(accent, hover ? 0x5C : 0x34));
  else if (enabled && hover)
    gx_round_rect(x + 2, y + 2, w - 4, h - 4, r - 2, 0xFFFFFF22);
}

/* Thin straight stroke for transport glyphs: one quad per 2 px step along
 * the dominant axis. Diagonals stay smooth instead of stair-stepping in
 * 3 px blocks, which is what made shuffle and repeat hard to read. */
static void gx_line(int x0, int y0, int x1, int y1, int thick, u32 color) {
  int dx = x1 - x0, dy = y1 - y0;
  int steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
  if (steps == 0) {
    ui_gx_fill(x0, y0, thick, thick, color);
    return;
  }
  for (int i = 0; i <= steps; i += 2) {
    int x = x0 + dx * i / steps;
    int y = y0 + dy * i / steps;
    ui_gx_fill(x, y, thick, thick, color);
  }
  ui_gx_fill(x1, y1, thick, thick, color);
}
static void gx_arrow_right(int tx, int ty, u32 color) {
  gx_line(tx - 4, ty - 3, tx, ty, 2, color);
  gx_line(tx - 4, ty + 3, tx, ty, 2, color);
}
static void gx_arrow_left(int tx, int ty, u32 color) {
  gx_line(tx + 4, ty - 3, tx, ty, 2, color);
  gx_line(tx + 4, ty + 3, tx, ty, 2, color);
}

/* Transport icons, all GX primitives so themes cannot break them.
 * Skip bars stay on the OUTSIDE of the direction of travel:
 * previous = |<   next = >|
 * `state` is the LIVE controller state, not the command A would send:
 *   shuffle: 0 = straight pass-through arrows, 1 = crossing arrows
 *   repeat : 0 = plain loop, 1 = loop + "1", 2 = plain loop
 * The caller supplies the accent colour whenever state != 0. */
static void draw_transport_icon(int slot, int command, int cx, int cy,
                                u32 color, int state) {
  if (command == SS_CTL_PAUSE) {
    ui_gx_fill(cx - 7, cy - 8, 4, 16, color);
    ui_gx_fill(cx + 3, cy - 8, 4, 16, color);
    return;
  }
  if (command == SS_CTL_PLAY) {
    for (int dy = -8; dy <= 8; dy++) {
      int ady = dy < 0 ? -dy : dy;
      int w = 15 - (15 * ady) / 8;
      if (w > 0) ui_gx_fill(cx - 6, cy + dy, w, 1, color);
    }
    return;
  }
  if (command == SS_CTL_PREVIOUS) {
    ui_gx_fill(cx - 10, cy - 8, 3, 16, color);
    for (int dy = -7; dy <= 7; dy++) {
      int ady = dy < 0 ? -dy : dy;
      int w = 13 - (13 * ady) / 7;
      if (w > 0) ui_gx_fill(cx + 8 - w, cy + dy, w, 1, color);
    }
    return;
  }
  if (command == SS_CTL_NEXT) {
    for (int dy = -7; dy <= 7; dy++) {
      int ady = dy < 0 ? -dy : dy;
      int w = 13 - (13 * ady) / 7;
      if (w > 0) ui_gx_fill(cx - 8, cy + dy, w, 1, color);
    }
    ui_gx_fill(cx + 7, cy - 8, 3, 16, color);
    return;
  }
  if (slot == SLOT_SHUFFLE) {
    if (state) {
      /* On: two crossing paths; the down-right one breaks at the
       * crossing so the other reads as passing over it. */
      gx_line(cx - 11, cy + 6, cx + 4, cy - 6, 2, color);
      gx_line(cx + 4, cy - 6, cx + 9, cy - 6, 2, color);
      gx_line(cx - 11, cy - 6, cx - 5, cy - 2, 2, color);
      gx_line(cx + 1, cy + 2, cx + 4, cy + 6, 2, color);
      gx_line(cx + 4, cy + 6, cx + 9, cy + 6, 2, color);
    } else {
      /* Off: tracks pass straight through, nothing crosses. */
      gx_line(cx - 11, cy - 6, cx + 9, cy - 6, 2, color);
      gx_line(cx - 11, cy + 6, cx + 9, cy + 6, 2, color);
    }
    gx_arrow_right(cx + 9, cy - 6, color);
    gx_arrow_right(cx + 9, cy + 6, color);
    return;
  }
  /* Repeat: circulation loop with two arrowheads; gaps where they sit. */
  gx_line(cx - 8, cy - 6, cx + 4, cy - 6, 2, color);
  gx_line(cx + 8, cy - 6, cx + 8, cy + 6, 2, color);
  gx_line(cx + 8, cy + 6, cx - 4, cy + 6, 2, color);
  gx_line(cx - 8, cy + 6, cx - 8, cy - 6, 2, color);
  gx_arrow_right(cx + 8, cy - 6, color);
  gx_arrow_left(cx - 8, cy + 6, color);
  if (state == 1) {
    ui_gx_fill(cx - 1, cy - 3, 2, 6, color);
    gx_line(cx - 3, cy - 1, cx - 1, cy - 3, 1, color);
  }
}
static int seek_supported(const sendspin_t* ss) {
  return (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK)) ||
         (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE));
}
static int seek_ready(const sendspin_t* ss) {
  return seek_supported(ss) && ss->meta_cur.valid &&
         ss->meta_cur.has_progress && ss->meta_cur.duration_ms > 0;
}
static s64 seek_target_from_pointer(int pointer_x, const sendspin_t* ss) {
  s64 duration = ss->meta_cur.duration_ms;
  if (duration <= 0) return 0;
  int x = pointer_x;
  if (x < PL_PAD) x = PL_PAD;
  if (x > PL_RIGHT) x = PL_RIGHT;
  s64 target = (s64)(x - PL_PAD) * duration / PL_TRACK_W;
  if ((ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK)) &&
      ss->controller_seek_max_ms >= 0 && target > ss->controller_seek_max_ms)
    target = ss->controller_seek_max_ms;
  return target;
}

/* ---- scrolling title ----------------------------------------------------
 * Drop-in replacement for gx_text_limited on the title: same signature. A
 * title that fits is drawn as-is. One that overflows holds at the start,
 * drifts left, holds at the end, then snaps back. Time-based, not
 * frame-based, so the speed is identical at 20 Hz idle and 60 Hz pointing.
 * Modern only; Retro keeps its bounded single-line row. */
#define MARQUEE_HOLD_US 1500000
#define MARQUEE_PX_PER_S 60
static char marquee_text[128];
static s64 marquee_start_us;
static void draw_title_marquee(int x, int y, int size, u32 color,
                               const char* text, int max_width) {
  if (!text || max_width <= 0) return;
  int text_w = ui_gx_text_width(size, text);
  if (text_w <= max_width) {
    marquee_text[0] = 0;
    ui_gx_text(x, y, size, color, text);
    return;
  }
  if (strcmp(marquee_text, text)) {
    snprintf(marquee_text, sizeof marquee_text, "%s", text);
    marquee_start_us = now_us();
  }
  int over = text_w - max_width;
  s64 travel_us = (s64)over * 1000000 / MARQUEE_PX_PER_S;
  s64 cycle = MARQUEE_HOLD_US + travel_us + MARQUEE_HOLD_US;
  s64 phase = (now_us() - marquee_start_us) % cycle;
  int off = 0;
  if (phase >= MARQUEE_HOLD_US + travel_us)
    off = over;
  else if (phase >= MARQUEE_HOLD_US)
    off = (int)((phase - MARQUEE_HOLD_US) * MARQUEE_PX_PER_S / 1000000);
  if (off > over) off = over;
  ui_gx_clip(x, y - 2, max_width, size + 4);
  ui_gx_text(x - off, y, size, color, text);
  ui_gx_clip_reset();
}

/* Same hue, lower luminance: the buffered segment must read as "more of the
 * same bar", not as a second colour. */
static u32 gx_shade(u32 rgba, int num, int den) {
  u32 r = ((rgba >> 24) & 0xFF) * (u32)num / (u32)den;
  u32 g = ((rgba >> 16) & 0xFF) * (u32)num / (u32)den;
  u32 b = ((rgba >> 8) & 0xFF) * (u32)num / (u32)den;
  return (r << 24) | (g << 16) | (b << 8) | (rgba & 0xFFu);
}

/* How much audio is already queued AHEAD of the playhead, in milliseconds.
 * 48 kHz * 2 bytes * ch = 96*ch bytes per ms. queued_bytes is payload plus
 * 13 B per chunk of ring accounting, so strip that first. */
static int buffered_ahead_ms(const ui_view_t* v) {
  if (!v->as) return 0;
  int ch = v->ss->stream_ch;
  if (ch != 1 && ch != 2) ch = 2;
  u32 bytes = v->as->queued_bytes;
  u32 overhead = v->as->queued_chunks * 13u;
  bytes = bytes > overhead ? bytes - overhead : 0;
  return (int)(bytes / (u32)(96 * ch));
}

/* ---- transient OSD chip --------------------------------------------------
 * Volume / mute / delay feedback that does not steal the footer hint line. */
static void draw_osd_gx(const ui_view_t* v) {
  char text[32];
  int w = 216, h = 36;
  int x = PL_RIGHT - w, y = 64;
  u32 accent;
  if (!v || v->osd_kind == UI_OSD_NONE) return;
  accent = gx_accent();
  if (v->osd_kind == UI_OSD_VOLUME) {
    int vol = v->osd_value;
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    gx_glass_panel(x, y, w, h, 12);
    ui_gx_text(x + 12, y + 9, 15, 0xD2DEE8FF, "VOL");
    gx_round_rect(x + 52, y + 14, 100, 8, 4, 0x6E8296A0);
    if (vol > 0) gx_round_rect(x + 52, y + 14, vol, 8, 4, accent);
    snprintf(text, sizeof text, "%d%%", vol);
    gx_text_right(x + w - 12, y + 9, 15, 0xFFFFFFFF, text, 48);
  } else if (v->osd_kind == UI_OSD_MUTE) {
    gx_glass_panel(x, y, w, h, 12);
    snprintf(text, sizeof text, "%s", v->osd_value ? "MUTED" : "UNMUTED");
    ui_gx_text(x + 12, y + 9, 15, v->osd_value ? 0xFF82A7FF : 0xD2DEE8FF, text);
  } else if (v->osd_kind == UI_OSD_DELAY) {
    gx_glass_panel(x, y, w, h, 12);
    snprintf(text, sizeof text, "DELAY %d MS", v->osd_value);
    ui_gx_text(x + 12, y + 9, 15, 0xD2DEE8FF, text);
  }
}

/* ---- Wii-disc placeholder art -------------------------------------------
 * Drawn when no artwork texture is ready: a dark rounded tile with layered
 * circles reading as a Wii disc. All primitives, theme-independent. */
static void draw_disc_placeholder(int x, int y, int size, int r) {
  gx_round_rect(x, y, size, size, r, 0x18222CF0);
  gx_round_rect(x + 2, y + 2, size - 4, size - 4, r > 2 ? r - 2 : 1,
                0x101820E8);
  int cx = x + size / 2, cy = y + size / 2;
  ui_gx_circle(cx, cy, size * 34 / 100, 0x2A3844FF); /* disc body   */
  ui_gx_circle(cx, cy, size * 20 / 100, 0x22303CC0); /* inner sheen */
  ui_gx_circle(cx, cy, size * 12 / 100, 0x101820FF); /* label hole  */
  ui_gx_circle(cx, cy, size * 5 / 100, 0x3A4A5AFF);  /* spindle     */
}

/* ---- group volume popup --------------------------------------------------
 * Group-master slider + mute only. Sendspin has no per-player volume
 * command; the controller role addresses its own group as a whole, so this
 * popup deliberately does not pretend otherwise. */
static u32 vol_commit(const sendspin_t* ss, int value) {
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  if (value == ss->controller_volume) return UI_DIRTY;
  pending_controller_command = SS_CTL_VOLUME;
  pending_controller_arg = value;
  return UI_CONTROLLER | UI_DIRTY;
}
static int vol_from_pointer(int px) {
  int v = (px - VP_SLIDER_X) * 100 / VP_SLIDER_W;
  if (v < 0) v = 0;
  if (v > 100) v = 100;
  return v;
}
static void draw_vol_popup_gx(const ui_view_t* v) {
  const sendspin_t* ss = v->ss;
  u32 accent = gx_accent();
  int show_ring = nav_mode == NAV_DPAD;
  int vol = ss->controller_volume;
  char text[40];
  if (vol < 0) vol = 0;
  if (vol > 100) vol = 100;

  ui_gx_fill(0, 0, 640, 480, 0x00000060);
  /* Near-opaque panel: the glass preset let the seek bar and transport row
   * show through at exactly the slider's height, which read as a doubled
   * bar behind the popup. */
  gx_round_rect(VP_X, VP_Y, VP_W, VP_H, 20, 0xFFFFFF18);
  ui_gx_round_gradient(VP_X + 2, VP_Y + 2, VP_W - 4, VP_H - 4, 18,
                       panel_tint(0x000000E4), panel_tint(0x000000F6));
  gx_round_rect(VP_X + 20, VP_Y + 3, VP_W - 40, 1, 0, 0xFFFFFF20);
  ui_gx_text(VP_X + 24, VP_Y + 18, 20, accent, "GROUP VOLUME");
  gx_text_limited(VP_X + 24, VP_Y + 46, 15, 0xC6D0DAFF, dash(ss->group_name),
                  VP_W - 48);

  /* Slider: pointer drag or d-pad +/-5. */
  int hover =
      v->pointer_valid && in_rect(v->pointer_x, v->pointer_y, VP_SLIDER_X - 8,
                                  VP_SLIDER_Y - 12, VP_SLIDER_W + 16, 34);
  if (show_ring && vol_popup_sel == 0)
    ui_gx_round_rect(VP_SLIDER_X - 6, VP_SLIDER_Y - 6, VP_SLIDER_W + 12, 22, 8,
                     0xDCEBFA40);
  ui_gx_round_rect(VP_SLIDER_X, VP_SLIDER_Y, VP_SLIDER_W, 10, 5, 0x6E8296A0);
  int fill = VP_SLIDER_W * vol / 100;
  if (fill > 0) ui_gx_round_rect(VP_SLIDER_X, VP_SLIDER_Y, fill, 10, 5, accent);
  ui_gx_circle(VP_SLIDER_X + fill, VP_SLIDER_Y + 5,
               (hover || vol_drag_active) ? 11 : 9, 0xF5FAFFFF);
  snprintf(text, sizeof text, "%d%%", vol);
  gx_text_right(VP_X + VP_W - 24, VP_SLIDER_Y - 4, 17, 0xFFFFFFFF, text, 70);

  /* Mute + Close. Mute carries the accent tint while muted. */
  int mute_hover =
      v->pointer_valid && in_rect(v->pointer_x, v->pointer_y, VP_MUTE_X,
                                  VP_MUTE_Y, VP_MUTE_W, VP_MUTE_H);
  int close_hover =
      v->pointer_valid && in_rect(v->pointer_x, v->pointer_y, VP_CLOSE_X,
                                  VP_CLOSE_Y, VP_CLOSE_W, VP_CLOSE_H);
  gx_button(VP_MUTE_X, VP_MUTE_Y, VP_MUTE_W, VP_MUTE_H, 11, mute_hover,
            show_ring && vol_popup_sel == 1, ss->controller_muted, 1, accent);
  gx_text_centred(VP_MUTE_X + VP_MUTE_W / 2, VP_MUTE_Y + 10, 14, 0xFFFFFFFF,
                  ss->controller_muted ? "UNMUTE" : "MUTE");
  gx_button(VP_CLOSE_X, VP_CLOSE_Y, VP_CLOSE_W, VP_CLOSE_H, 11, close_hover,
            show_ring && vol_popup_sel == 2, 0, 1, accent);
  gx_text_centred(VP_CLOSE_X + VP_CLOSE_W / 2, VP_CLOSE_Y + 10, 14, 0xFFFFFFFF,
                  "CLOSE");
}

/* The group chip hugs its label instead of spanning a fixed 300 px pill, so
 * the status row carries no big empty bar. Draw and hit test share this. */
static int group_chip_width(const sendspin_t* ss) {
  char line[96];
  if (ss->controller_volume >= 0)
    snprintf(line, sizeof line, "GROUP  %s   %d%%", dash(ss->group_name),
             ss->controller_volume);
  else
    snprintf(line, sizeof line, "GROUP  %s", dash(ss->group_name));
  int w = ui_gx_text_width(14, line) + 28;
  if (w < 120) w = 120;
  if (w > PL_CHIP_W) w = PL_CHIP_W;
  return w;
}

/* ---- Modern player: v1.9.0 layout ---- */
static void draw_player_gx(const ui_view_t* v) {
  const sendspin_t* ss = v->ss;
  u32 accent = gx_accent();
  char line[192], t0[16], t1[16];
  int px = v->pointer_x, py = v->pointer_y;
  int show_ring = nav_mode == NAV_DPAD;
  int hm = ss->meta_cur.valid;

  /* While the group-volume popup is up, nothing underneath may react to
   * the pointer. Clicks were already blocked, but hover tints still showed
   * through the dim and made dead buttons look alive. */
  int hover_live = v->pointer_valid && !vol_popup_open;

  /* Track A appearance knobs (Modern block), with safe fallbacks. */
  int mspec = MSPEC_BARS, mcaps = 1, mpanel = PANEL_NORMAL, mbg = BG_ART_BLUR;
  int mshow_album = 1, mshow_info = 1;
  if (v->ui) {
    mspec = v->ui->m_spectrum;
    mcaps = v->ui->m_peak_caps;
    mpanel = v->ui->m_panel;
    mbg = v->ui->m_background;
    mshow_album = v->ui->m_show_album;
    mshow_info = v->ui->m_show_info;
  }
  if (mspec < 0 || mspec >= MSPEC_COUNT) mspec = MSPEC_BARS;
  if (mpanel < 0 || mpanel >= PANEL_COUNT) mpanel = PANEL_NORMAL;
  if (mbg < 0 || mbg >= BG_COUNT) mbg = BG_ART_BLUR;

  ui_gx_begin(theme);

  /* Background variant. ui_gx_begin already drew the blurred art; an opaque
   * or translucent full-screen layer selects the look without touching the
   * GX art pipeline in ui_gx.c. */
  if (mbg == BG_SOLID)
    ui_gx_fill(0, 0, 640, 480, 0x0A0F16FF);
  else if (mbg == BG_OFF)
    ui_gx_fill(0, 0, 640, 480, 0x000000FF);
  else if (mbg == BG_ART_DIM)
    ui_gx_fill(0, 0, 640, 480, 0x000000A8);

  gx_glass_panel_player(PL_PANEL_X, PL_PANEL_Y, PL_PANEL_W, PL_PANEL_H, 26,
                        mpanel);

  /* Header: brand | version | server ......... [MENU] */
  ui_gx_text(PL_PAD, 30, 22, accent, "WIISPIN");
  int vx = PL_PAD + ui_gx_text_width(22, "WIISPIN") + 12;
  ui_gx_text(vx, 36, 14, 0x8FA3B4FF, WIISPIN_VERSION);
  int server_right = PL_MENU_X - 18;
  int server_left = vx + ui_gx_text_width(14, WIISPIN_VERSION) + 22;
  if (server_right - server_left > 60)
    gx_text_right(server_right, 36, 14, 0xC8D6E2FF, ss->server_name,
                  server_right - server_left);
  int menu_hover = hover_live && in_menu_button(px, py);
  gx_button(PL_MENU_X, PL_MENU_Y, PL_MENU_W, PL_MENU_H, 11, menu_hover,
            show_ring && dash_focus == SLOT_MENU, 0, 1, accent);
  gx_text_centred(PL_MENU_X + PL_MENU_W / 2, PL_MENU_Y + 9, 15, 0xFFFFFFFF,
                  "MENU");

  /* Now Playing card: art thumbnail + metadata. The crisp texture lands in
   * batch 2 (ui_gx.c); until then ui_gx_art_thumb() returns 0 and the
   * Wii-disc placeholder shows. */
  {
    u32 ct, cb;
    panel_mode_alpha(mpanel, &ct, &cb);
    gx_glass_panel_a(PL_CARD_X, PL_CARD_Y, PL_CARD_W, PL_CARD_H, PL_CARD_R, ct,
                     cb);
  }
  /* Art thumbnail or Wii-disc placeholder. The light frame is drawn UNDER
   * the thumbnail so its edge reads as a border; drawing it on top washed
   * the whole image white by 19 %. */
  if (ui_gx_art_ready()) {
    gx_round_rect(PL_ART_X - 2, PL_ART_Y - 2, PL_ART_SIZE + 4, PL_ART_SIZE + 4,
                  PL_ART_R + 2, 0xFFFFFF30);
    ui_gx_art_thumb(PL_ART_X, PL_ART_Y, PL_ART_SIZE);
  } else {
    draw_disc_placeholder(PL_ART_X, PL_ART_Y, PL_ART_SIZE, PL_ART_R);
  }
  ui_gx_text(PL_META_X, PL_EYEBROW_Y, 13, accent, "NOW PLAYING");
  if (hm) {
    draw_title_marquee(PL_META_X, PL_TITLE_Y, 26, 0xFFFFFFFF,
                       ss->meta_cur.title, PL_META_W);
    if (mshow_info)
      gx_text_limited(PL_META_X, PL_ARTIST_Y, 18, 0xE2E8EEFF,
                      dash(ss->meta_cur.artist), PL_META_W);
    if (mshow_album)
      gx_text_limited(PL_META_X, PL_ALBUM_Y, 14, 0xA9BAC8FF,
                      dash(ss->meta_cur.album), PL_META_W);
  } else {
    ui_gx_text(PL_META_X, PL_TITLE_Y, 26, 0xD6DEE5FF, "NOTHING PLAYING");
    gx_text_limited(PL_META_X, PL_ARTIST_Y, 15, 0x93A6B6FF, ss->status,
                    PL_META_W);
  }

  /* Times, then the track. The seek hit band stops well above transport. */
  s64 duration = ss->meta_cur.duration_ms;
  s64 position = seek_drag_active ? seek_preview_ms : sendspin_position_ms(ss);
  int can_seek = seek_ready(ss);
  int seek_hover = hover_live && can_seek && py >= PL_SEEK_Y0 &&
                   py <= PL_SEEK_Y1 && px >= PL_PAD - 10 && px <= PL_RIGHT + 10;
  if (position >= 0)
    fmt_time(position, t0, sizeof t0);
  else
    snprintf(t0, sizeof t0, "LIVE");
  if (duration > 0)
    fmt_time(duration, t1, sizeof t1);
  else
    snprintf(t1, sizeof t1, "--:--");
  ui_gx_text(PL_PAD, PL_TIME_Y, 14, seek_drag_active ? accent : 0xB8C6D0FF, t0);
  gx_text_right(PL_RIGHT, PL_TIME_Y, 14, 0x8FA3B4FF, t1, 120);
  gx_round_rect(PL_PAD, PL_TRACK_Y, PL_TRACK_W, PL_TRACK_H, 4,
                seek_hover || seek_drag_active ? 0x9FB6C8B0 : 0x6E8296A0);
  int fill = 0;
  if (duration > 0 && position >= 0) {
    fill = (int)(position * PL_TRACK_W / duration);
    if (fill < 0) fill = 0;
    if (fill > PL_TRACK_W) fill = PL_TRACK_W;
  }
  /* Buffered-ahead segment: suppressed while dragging (preview is not the
   * real playhead). */
  if (duration > 0 && !seek_drag_active) {
    int bw = (int)((s64)buffered_ahead_ms(v) * PL_TRACK_W / duration);
    if (bw > PL_TRACK_W - fill) bw = PL_TRACK_W - fill;
    if (bw > 0)
      gx_round_rect(PL_PAD + fill, PL_TRACK_Y, bw, PL_TRACK_H, 4,
                    gx_shade(accent, 45, 100));
  }
  if (fill > 0) gx_round_rect(PL_PAD, PL_TRACK_Y, fill, PL_TRACK_H, 4, accent);
  if (duration > 0) {
    int knob = seek_drag_active ? 9 : (seek_hover ? 8 : 7);
    ui_gx_circle(PL_PAD + fill, PL_TRACK_CY, knob + 2, 0x00000090);
    ui_gx_circle(PL_PAD + fill, PL_TRACK_CY, knob,
                 can_seek ? 0xF5FAFFFF : 0x8090A0FF);
  }

  /* Transport: 5 contextual slots. Disabled slots are not drawn, so a
   * small capability mask collapses the row to the classic trio. */
  for (int slot = SLOT_SHUFFLE; slot <= SLOT_REPEAT; slot++) {
    int x, y, w, h;
    if (!slot_enabled(slot, ss)) continue;
    slot_rect(slot, &x, &y, &w, &h);
    int hover = hover_live && in_rect(px, py, x, y, w, h);
    int primary = slot == SLOT_PLAY;
    int active = (slot == SLOT_SHUFFLE && ss->controller_shuffle) ||
                 (slot == SLOT_REPEAT && ss->controller_repeat != 0);
    gx_button(x, y, w, h, primary ? 22 : (w < 50 ? 12 : 18), hover,
              show_ring && dash_focus == slot, primary, 1, accent);
    int state = 0;
    if (slot == SLOT_SHUFFLE)
      state = ss->controller_shuffle;
    else if (slot == SLOT_REPEAT)
      state = ss->controller_repeat;
    draw_transport_icon(slot, slot_command(slot, ss), x + w / 2, y + h / 2,
                        active ? accent : 0xFFFFFFFF, state);
  }

  /* Status row: group chip left, state + local volume right. Output delay
   * moved out of the player screen in v1.9.0 (Setup > Audio & sync). */
  int chip_on = slot_enabled(SLOT_GROUP, ss);
  int chip_w = group_chip_width(ss);
  int chip_focus = show_ring && dash_focus == SLOT_GROUP;
  int chip_hover =
      hover_live && chip_on &&
      in_rect(px, py, PL_CHIP_X, PL_STATUS_Y, group_chip_width(ss), PL_CHIP_H);
  gx_round_rect(PL_CHIP_X, PL_STATUS_Y, chip_w, PL_CHIP_H, 15,
                (chip_hover || chip_focus) ? 0xDCEBFA40 : 0xFFFFFF14);
  if (chip_on && chip_focus)
    gx_round_rect(PL_CHIP_X, PL_STATUS_Y, chip_w, PL_CHIP_H, 15, accent);
  if (ss->controller_volume >= 0)
    snprintf(line, sizeof line, "GROUP  %s   %d%%", dash(ss->group_name),
             ss->controller_volume);
  else
    snprintf(line, sizeof line, "GROUP  %s", dash(ss->group_name));
  gx_text_limited(PL_CHIP_X + 14, PL_STATUS_Y + 7, 14, 0xD2DEE8FF, line,
                  PL_CHIP_W - 28);
  snprintf(line, sizeof line, "%s   %d%%%s", ss->playback_state, ss->volume,
           ss->muted ? " MUTED" : "");
  gx_text_right(PL_RIGHT, PL_STATUS_Y + 7, 14, 0x9FB2C2FF, line, 260);

  /* Spectrum with peak caps, or the status line when there is no stream */
  if (v->vv->active && !v->pair_hold && mspec != MSPEC_OFF) {
    ui_gx_text(PL_PAD, PL_SPEC_LBL_Y, 12, 0xA9B6C2FF, "SPECTRUM");
    int count = v->vv->n_bins;
    if (count > VIZ_DEF_BINS) count = VIZ_DEF_BINS;
    if (mspec == MSPEC_MIRRORED) {
      int cy = PL_SPEC_BASE - PL_SPEC_H / 2;
      for (int i = 0; i < count; i++) {
        int h = (v->vv->bins[i] * (PL_SPEC_H / 2) + 32767) / 65535;
        if (h < 1) h = 1;
        ui_gx_fill(PL_SPEC_X + i * PL_SPEC_PITCH, cy - h, PL_SPEC_BAR, h * 2,
                   accent);
      }
    } else if (mspec == MSPEC_FAT) {
      int n = count / 2;
      for (int i = 0; i < n; i++) {
        int b = v->vv->bins[i * 2];
        if (i * 2 + 1 < count && v->vv->bins[i * 2 + 1] > b)
          b = v->vv->bins[i * 2 + 1];
        int pk = v->vv->peak[i * 2];
        int height = (b * PL_SPEC_H + 32767) / 65535;
        int peak = (pk * PL_SPEC_H + 32767) / 65535;
        if (height < 2) height = 2;
        if (height > PL_SPEC_H) height = PL_SPEC_H;
        if (peak > PL_SPEC_H) peak = PL_SPEC_H;
        int x = PL_SPEC_X + i * PL_SPEC_PITCH * 2;
        ui_gx_fill(x, PL_SPEC_BASE - height, PL_SPEC_BAR * 2 - 2, height,
                   accent);
        if (mcaps && peak > height + 1)
          ui_gx_fill(x, PL_SPEC_BASE - peak, PL_SPEC_BAR * 2 - 2, 2,
                     0xE8F2FFC8);
      }
    } else if (mspec == MSPEC_DOTS) {
      for (int i = 0; i < count; i++) {
        int height = (v->vv->bins[i] * PL_SPEC_H + 32767) / 65535;
        if (height < 2) height = 2;
        if (height > PL_SPEC_H) height = PL_SPEC_H;
        ui_gx_circle(PL_SPEC_X + i * PL_SPEC_PITCH + PL_SPEC_BAR / 2,
                     PL_SPEC_BASE - height, 3, accent);
      }
    } else if (mspec == MSPEC_PEAKS) {
      for (int i = 0; i < count; i++) {
        int peak = (v->vv->peak[i] * PL_SPEC_H + 32767) / 65535;
        if (peak < 1) peak = 1;
        if (peak > PL_SPEC_H) peak = PL_SPEC_H;
        ui_gx_fill(PL_SPEC_X + i * PL_SPEC_PITCH, PL_SPEC_BASE - peak,
                   PL_SPEC_BAR, 2, accent);
      }
    } else { /* MSPEC_BARS */
      for (int i = 0; i < count; i++) {
        int height = (v->vv->bins[i] * PL_SPEC_H + 32767) / 65535;
        int peak = (v->vv->peak[i] * PL_SPEC_H + 32767) / 65535;
        if (height < 2) height = 2;
        if (height > PL_SPEC_H) height = PL_SPEC_H;
        if (peak > PL_SPEC_H) peak = PL_SPEC_H;
        int x = PL_SPEC_X + i * PL_SPEC_PITCH;
        ui_gx_fill(x, PL_SPEC_BASE - height, PL_SPEC_BAR, height, accent);
        if (mcaps && peak > height + 1)
          ui_gx_fill(x, PL_SPEC_BASE - peak, PL_SPEC_BAR, 2, 0xE8F2FFC8);
      }
    }
  } else {
    gx_text_limited(PL_PAD, PL_SPEC_LBL_Y + 4, 15, 0xA9B6C2FF,
                    v->pair_hold ? "Output paused for pairing" : ss->status,
                    PL_TRACK_W);
  }

  if (v->msg && v->msg[0] && v->osd_kind == UI_OSD_NONE)
    gx_text_limited(PL_PAD, PL_FOOT_Y, 13, accent, v->msg, PL_TRACK_W);
  else if (show_ring)
    ui_gx_text(PL_PAD, PL_FOOT_Y, 12, 0xD1D8DFFF,
               "D-PAD MOVE   A SELECT   B SETUP   HOME MENU");
  else
    ui_gx_text(PL_PAD, PL_FOOT_Y, 12, 0xD1D8DFFF,
               "POINT + A   HOLD A ON THE BAR TO SEEK   B SETUP   HOME MENU");

  int vp_slider_hover =
      vol_popup_open && v->pointer_valid &&
      in_rect(px, py, VP_SLIDER_X - 8, VP_SLIDER_Y - 12, VP_SLIDER_W + 16, 34);

  draw_osd_gx(v);
  if (vol_popup_open) draw_vol_popup_gx(v);
  if (v->pointer_valid)
    draw_pointer_gx(px, py, seek_hover || seek_drag_active || vp_slider_hover);
  ui_gx_end();
}

/* ---- Modern setup ---- */
static void draw_step_gx(int x, int y, const char* glyph, int hover,
                         u32 accent) {
  gx_round_rect(x, y, MENU_STEP_W, MENU_STEP_H, 8, hover ? accent : 0x93AABC58);
  gx_round_rect(x + 2, y + 2, MENU_STEP_W - 4, MENU_STEP_H - 4, 6,
                hover ? gx_alpha(gx_shade(accent, 40, 100), 0xC8) : 0x121C26C0);
  gx_text_centred(x + MENU_STEP_W / 2, y + 4, 17, 0xFFFFFFFF, glyph);
}
static void draw_menu_scrollbar(int n, int vis, u32 accent) {
  if (n <= vis) return;
  gx_round_rect(MENU_SB_X, MENU_SB_Y0, MENU_SB_W, MENU_SB_H, 2, 0x6E829660);
  int th = MENU_SB_H * vis / n;
  if (th < 18) th = 18;
  int ty = MENU_SB_Y0 + (MENU_SB_H - th) * menu_top / (n - vis);
  gx_round_rect(MENU_SB_X, ty, MENU_SB_W, th, 2, gx_alpha(accent, 0xC0));
}
/* One header line carries the whole path, so a sub-page no longer needs its
 * own title row. The appearance family inserts its parent segment explicitly:
 * PAGE_APPEARANCE is a routing sentinel, so it can't be a real parent. */
static void menu_breadcrumb(char* out, size_t cap) {
  if (page == PAGE_ROOT) {
    snprintf(out, cap, "WIISPIN  //  SETUP");
    return;
  }
  if (page == PAGE_APP_MODERN) {
    snprintf(out, cap, "WIISPIN  //  APPEARANCE  //  MODERN");
    return;
  }
  if (page == PAGE_APP_RETRO) {
    snprintf(out, cap, "WIISPIN  //  APPEARANCE  //  RETRO");
    return;
  }
  if (page == PAGE_APP_BG || page == PAGE_APP_CARD || page == PAGE_APP_SPEC) {
    snprintf(out, cap, "WIISPIN  //  APPEARANCE  //  %s",
             menu_pages[page].title);
    return;
  }
  snprintf(out, cap, "WIISPIN  //  %s", menu_pages[page].title);
}

static void draw_menu_gx(const ui_view_t* v) {
  char text[200];
  const menu_page_t* pg = &menu_pages[page];
  int n = pg->count;
  int vis = menu_visible_rows(n);
  u32 accent = gx_accent();
  int px = v->pointer_x, py = v->pointer_y;
  int show_sel = nav_mode == NAV_DPAD;
  if (sel >= n) sel = n - 1;
  if (sel < 0) sel = 0;
  if (menu_top > n - vis) menu_top = n - vis;
  if (menu_top < 0) menu_top = 0;

  ui_gx_begin(theme);
  gx_glass_panel(PL_PANEL_X, PL_PANEL_Y, PL_PANEL_W, PL_PANEL_H, 26);
  char crumb[160];
  menu_breadcrumb(crumb, sizeof crumb);
  gx_text_limited(24, 32, 18, accent, crumb, PL_MENU_X - 42);
  int back_hover = v->pointer_valid && in_menu_button(px, py);
  gx_button(PL_MENU_X, PL_MENU_Y, PL_MENU_W, PL_MENU_H, 11, back_hover, 0, 0, 1,
            accent);
  gx_text_centred(PL_MENU_X + PL_MENU_W / 2, PL_MENU_Y + 9, 15, 0xFFFFFFFF,
                  page == PAGE_ROOT ? "CLOSE" : "BACK");

  for (int i = 0; i < vis; i++) {
    int row = menu_top + i;
    const menu_item_t* it = &pg->items[row];
    int y = MENU_ROW_Y0 + i * MENU_ROW_H;
    int value = it->kind == MI_VALUE;
    int is_page = it->kind == MI_PAGE;
    menu_item_text(it, v, text, sizeof text);
    int hovered = v->pointer_valid && menu_row_at(px, py, vis) == i;
    int selected = show_sel && row == sel;
    if (hovered || selected) {
      gx_round_rect(MENU_ROW_X, y - 4, MENU_ROW_W, 29, 10,
                    hovered ? 0xDCEBFA58 : 0xDCEBFA30);
      gx_round_rect(MENU_ROW_X + 2, y - 2, MENU_ROW_W - 4, 25, 8,
                    gx_alpha(gx_shade(accent, 40, 100), hovered ? 0xB8 : 0x78));
      gx_round_rect(25, y + 3, 3, 15, 1, accent);
    }
    int text_max = value ? (MENU_STEP_MX - 12 - 36) : (is_page ? 530 : 565);
    gx_text_limited(36, y, 20, (hovered || selected) ? 0xFFFFFFFF : 0xC6D0DAFF,
                    text, text_max);
    if (value) {
      int minus_hover =
          v->pointer_valid && in_menu_step(px, py, MENU_STEP_MX, y);
      int plus_hover =
          v->pointer_valid && in_menu_step(px, py, MENU_STEP_PX, y);
      draw_step_gx(MENU_STEP_MX, y - 2, "-", minus_hover, accent);
      draw_step_gx(MENU_STEP_PX, y - 2, "+", plus_hover, accent);
    } else if (is_page) {
      /* Subcategory affordance: a chevron marks rows that open another page,
       * so they no longer read as plain toggles. */
      gx_arrow_right(MENU_ROW_X + MENU_ROW_W - 20, y + 10,
                     (hovered || selected) ? accent : 0x8FA3B4FF);
    }
  }
  draw_menu_scrollbar(n, vis, accent);

  if (v->msg && v->msg[0] && v->osd_kind == UI_OSD_NONE)
    gx_text_limited(24, MENU_MSG_Y, 16, accent, v->msg, 584);
  else if (page == PAGE_SERVER)
    ui_gx_text(
        24, MENU_MSG_Y, 14, 0xA9B6C2FF,
        "DEFAULT URL: ws://****:8927/sendspin  (replace **** with server IP)");
  else if (page == PAGE_PLAYBACK)
    ui_gx_text(24, MENU_MSG_Y, 15, 0xA9B6C2FF,
               "USE - / + OR LEFT/RIGHT TO ADJUST");
  else
    ui_gx_text(24, MENU_MSG_Y, 15, 0xA9B6C2FF,
               "POINT + A SELECT    - / + ADJUST");
  ui_gx_text(24, MENU_HINT_Y, 15, 0xD1D8DFFF, "B BACK    HOME MENU");
  draw_osd_gx(v);
  if (v->pointer_valid) draw_pointer_gx(px, py, 0);
  ui_gx_end();
}

static void draw_code_gx(const ui_view_t* v, const char* code) {
  u32 accent = gx_accent();
  ui_gx_begin(theme);
  gx_glass_panel(30, 66, 580, 350, 24);
  ui_gx_text(56, 90, 24, accent, "PAIRING CODE");
  gx_text_centred(320, 166, 60, 0xFFFFFFFF, code);
  ui_gx_text(56, 274, 19, 0xD1D8DFFF, "ENTER THIS CODE IN MUSIC ASSISTANT");
  ui_gx_text(56, 308, 17, 0xA9B6C2FF,
             "OUTPUT IS PAUSED WHILE THE WINDOW IS OPEN");
  if (v->msg && v->msg[0]) gx_text_limited(56, 354, 18, accent, v->msg, 520);
  ui_gx_text(56, 384, 16, 0xD1D8DFFF,
             "B CANCELS PAIRING    +/- VOLUME    HOME MENU");
  draw_osd_gx(v);
  ui_gx_end();
}

static void draw_editor_gx(const char* title, const char* value, size_t cursor,
                           int key_x, int key_y, int uppercase,
                           int pointer_valid, int pointer_x, int pointer_y,
                           int confirm_exit, int confirm_sel) {
  u32 accent = gx_accent();
  size_t start = cursor, end;
  char visible[256], prefix[256];
  int cursor_x;
  int field_hover = pointer_valid && pointer_y >= 60 && pointer_y < 100 &&
                    pointer_x >= 24 && pointer_x < 614;
  int show_keys = nav_mode == NAV_DPAD;

  while (start > 0) {
    size_t n = cursor - start + 1;
    memcpy(prefix, value + start - 1, n);
    prefix[n] = 0;
    if (ui_gx_text_width(19, prefix) > 570) break;
    start--;
  }
  end = start;
  while (value[end]) {
    size_t n = end - start + 1;
    memcpy(visible, value + start, n);
    visible[n] = 0;
    if (ui_gx_text_width(19, visible) > 570) break;
    end++;
  }
  size_t shown = end - start;
  memcpy(visible, value + start, shown);
  visible[shown] = 0;
  size_t before_cursor = cursor - start;
  if (before_cursor > shown) before_cursor = shown;
  memcpy(prefix, visible, before_cursor);
  prefix[before_cursor] = 0;
  cursor_x = 24 + ui_gx_text_width(19, prefix);

  ui_gx_begin(theme);
  gx_glass_panel(PL_PANEL_X, PL_PANEL_Y, PL_PANEL_W, PL_PANEL_H, 26);
  ui_gx_text(24, 28, 24, accent, title);
  if (field_hover) gx_round_rect(22, 66, 594, 30, 8, 0xDCEBFA28);
  ui_gx_text(24, 70, 19, 0xFFFFFFFF, visible);
  ui_gx_fill(cursor_x, 70, 2, 22, accent);
  if (start > 0) ui_gx_text(14, 70, 18, accent, "<");
  if (value[end]) ui_gx_text(606, 70, 18, accent, ">");
  ui_gx_text(24, 108, 16, 0xA9B6C2FF,
             "POINT + A TYPE   ARROWS MOVE   +/- CURSOR   HOME SAVE/DISCARD");
  ui_gx_text(38, 134, 12, 0xA9B6C2FF, "LETTERS / SYMBOLS");
  ui_gx_text(394, 134, 12, 0xA9B6C2FF, "NUMPAD");
  ui_gx_fill(388, 150, 2, 255, 0x536170FF);
  for (int y = 0; y < 7; y++) {
    for (int x = 0; x < 8; x++) {
      int cell_x = 38 + x * 71;
      int cell_y = 152 + y * 36;
      int hovered = pointer_valid &&
                    in_rect(pointer_x, pointer_y, cell_x, cell_y, 65, 29);
      int selected = show_keys && x == key_x && y == key_y;
      char label[16];
      snprintf(label, sizeof label, "%s", text_keys[y][x]);
      if (uppercase && strlen(label) == 1 && label[0] >= 'a' && label[0] <= 'z')
        label[0] = (char)(label[0] - 'a' + 'A');
      gx_button(cell_x, cell_y, 65, 29, 8, hovered, selected, 0, 1, accent);
      gx_text_limited(cell_x + 6, cell_y + 6, 15,
                      (hovered || selected) ? 0xFFFFFFFF : 0xC6D0DAFF, label,
                      54);
    }
  }
  if (confirm_exit) {
    int show_sel = nav_mode != NAV_POINTER;
    ui_gx_fill(0, 0, 640, 480, 0x00000060);
    gx_glass_panel(132, 180, 376, 140, 20);
    gx_text_centred(320, 202, 20, 0xFFFFFFFF, "SAVE CHANGES?");
    int save_hover =
        pointer_valid && in_rect(pointer_x, pointer_y, 160, 254, 140, 42);
    int discard_hover =
        pointer_valid && in_rect(pointer_x, pointer_y, 340, 254, 140, 42);
    gx_button(160, 254, 140, 42, 12, save_hover, show_sel && confirm_sel == 0,
              1, 1, accent);
    gx_button(340, 254, 140, 42, 12, discard_hover,
              show_sel && confirm_sel == 1, 0, 1, accent);
    if (discard_hover || (show_sel && confirm_sel == 1))
      gx_round_rect(342, 256, 136, 38, 10, 0xFF4A4A40);
    gx_text_centred(230, 266, 16, 0xFFFFFFFF, "SAVE");
    gx_text_centred(410, 266, 16, 0xFFFFFFFF, "DISCARD");
    gx_text_centred(320, 304, 13, 0xA9B6C2FF,
                    "ARROWS CHOOSE   A SELECT   B DISCARD");
  }
  if (pointer_valid) draw_pointer_gx(pointer_x, pointer_y, 0);
  ui_gx_end();
}

static void draw_editor_exit_retro(int sel) {
  box_rule(15);
  box_row(16, ACC, "  SAVE CHANGES?");
  box_row(17, sel == 0 ? ACC : MUT, "  %s Save and exit", sel == 0 ? ">" : " ");
  box_row(18, sel == 1 ? ACC : MUT, "  %s Discard and exit",
          sel == 1 ? ">" : " ");
  box_row(19, MUT, "  Arrows choose   A select   B discard   HOME return");
  box_rule(20);
}

static void draw_home_menu_gx(const ui_view_t* v) {
  u32 accent = gx_accent();
  int show_sel = nav_mode != NAV_POINTER;
  ui_gx_begin(theme);
  ui_gx_fill(0, 0, 640, 480, 0x00000060);
  gx_glass_panel(110, 178, 420, 170, 22);
  gx_text_centred(320, 200, 24, 0xFFFFFFFF, "EXIT TO HOMEBREW?");
  int resume_hover = v->pointer_valid &&
                     in_rect(v->pointer_x, v->pointer_y, 175, 270, 140, 50);
  int exit_hover = v->pointer_valid &&
                   in_rect(v->pointer_x, v->pointer_y, 325, 270, 140, 50);
  gx_button(175, 270, 140, 50, 14, resume_hover, show_sel && home_sel == 0, 1,
            1, accent);
  gx_button(325, 270, 140, 50, 14, exit_hover, show_sel && home_sel == 1, 0, 1,
            accent);
  if (exit_hover || (show_sel && home_sel == 1))
    gx_round_rect(327, 272, 136, 46, 12, 0xFF4A4A40);
  gx_text_centred(245, 286, 18, 0xFFFFFFFF, "RESUME");
  gx_text_centred(395, 286, 18, 0xFFFFFFFF, "EXIT");
  gx_text_centred(320, 330, 13, 0xA9B6C2FF,
                  "ARROWS CHOOSE   A SELECT   B RESUME");
  if (v->pointer_valid) draw_pointer_gx(v->pointer_x, v->pointer_y, 0);
  ui_gx_end();
}

static void draw_home_menu_retro(void) {
  /* Clear ONCE per opening, not per repaint (Retro redraws ~4 Hz). */
  if (!home_retro_clean) {
    ui_clear();
    home_retro_clean = 1;
  }
  box_rule(8);
  box_row(10, ACC, "  EXIT TO HOMEBREW?");
  box_rule(12);
  box_row(15, home_sel == 0 ? ACC : MUT, "  %s Resume playback",
          home_sel == 0 ? ">" : " ");
  box_row(17, home_sel == 1 ? ACC : MUT, "  %s Exit to the Homebrew Channel",
          home_sel == 1 ? ">" : " ");
  box_row(19, MUT, "  Arrows choose   A select   B resume");
  box_rule(21);
}

/* ---- screensaver ----------------------------------------------------------
 * Shown instead of a blank screen when the sleep timer fires in Modern mode.
 * A dimmed album-art card drifts slowly on a Lissajous path so no pixel sits
 * still long enough to burn in. Retro blanks via VIDEO_SetBlack in main.c. */
static void draw_screensaver_gx(const ui_view_t* v) {
  const sendspin_t* ss = v->ss;
  int hm = ss->meta_cur.valid;
  ui_gx_begin(theme);
  /* Heavy dim over the blurred-art backdrop drawn by ui_gx_begin. */
  ui_gx_fill(0, 0, 640, 480, 0x000000C8);
  /* Wide, slow Lissajous drift. 71 s and 53 s are coprime, so the combined
   * path does not repeat for ~63 minutes - no short loop for a pixel to
   * settle on. */
  double t = (double)now_us() / 1000000.0;
  int dx = (int)(56.0 * sin(t * 6.2831853 / 71.0));
  int dy = (int)(42.0 * sin(t * 6.2831853 / 53.0 + 1.0));
  int cx = 320 + dx, cy = 240 + dy;

  /* Beat-flashing border, drawn UNDER the art so only the rim shows. The
   * beat value (0-255) decays after each beat, so the rim holds a faint glow
   * between beats and flares in the theme accent on the hit. Only while a
   * visualizer stream is live. */
  if (v->vv && v->vv->active) {
    /* Flash every OTHER beat: 1st, 3rd, 5th... On the skipped beats the rim
     * holds its faint idle glow; on the flashing beats it swells 5 -> 7 px
     * and brightens as vv->beat decays. beat_count includes interpolated
     * fill-ins, so a missed beat keeps the alternation steady. */
    int beat = ((v->vv->beat_count % 2) == 1) ? v->vv->beat : 0;
    int rim = 5 + (beat * 2) / 255;
    u32 alpha = 0x40 + (u32)beat * 0xB0 / 255;
    if (alpha > 0xFF) alpha = 0xFF;
    gx_round_rect(cx - 100 - rim, cy - 130 - rim, 200 + 2 * rim, 200 + 2 * rim,
                  16 + rim, gx_alpha(gx_accent(), alpha));
  }

  if (ui_gx_art_ready())
    ui_gx_art_thumb(cx - 100, cy - 130, 200);
  else
    draw_disc_placeholder(cx - 100, cy - 130, 200, 16);

  if (hm) {
    char line[128];
    gx_fit(line, sizeof line, 22, dash(ss->meta_cur.title), 560);
    gx_text_centred(cx, cy + 92, 22, 0xC6D0DAFF, line);
    gx_fit(line, sizeof line, 16, dash(ss->meta_cur.artist), 560);
    gx_text_centred(cx, cy + 122, 16, 0x8FA3B4FF, line);
  }
  ui_gx_end();
}

void ui_draw_screensaver(const ui_view_t* v) {
  if (!ui_mode_is_modern()) return;
  draw_screensaver_gx(v);
}

void ui_draw(const ui_view_t* v) {
  char code[8];
  pairing_format_code(v->ss->pair.code_packed, code);
  /* Dialog closed: allow the next opening to clear the console again. */
  if (!home_menu) home_retro_clean = 0;
  if (home_menu) {
    if (ui_mode_is_modern())
      draw_home_menu_gx(v);
    else
      draw_home_menu_retro();
    return;
  }
  if (ui_mode_is_modern()) {
    if (code[0])
      draw_code_gx(v, code);
    else if (menu_open)
      draw_menu_gx(v);
    else
      draw_player_gx(v);
    return;
  }
  if (code[0]) {
    draw_code(v, code);
    return;
  }
  if (menu_open)
    draw_menu(v);
  else
    draw_player(v);
}

void ui_draw_live(const viz_view_t* v, u32 code_packed) {
  if (ui_mode_is_modern()) return;
  if (menu_open || home_menu || (code_packed & (1u << 24))) return;
  if (!v->active) return;
  draw_spectrum(v);
  draw_level(v);
}

/* ---- refused controls ----
 * The server advertises which controller commands it allows. Pressing a
 * greyed-out control names what was pressed and raises UI_UNAVAILABLE;
 * main.c words the message. Menu rows pass their own table label. */
static const char* unavailable_label;
static u32 unavailable(const char* label) {
  unavailable_label = label;
  return UI_UNAVAILABLE | UI_DIRTY;
}

/* Activate a focused transport slot or the group chip. Refusals name the
 * slot; the group chip opens the volume popup instead of sending anything. */
static u32 activate_slot(int slot, const sendspin_t* ss) {
  if (!slot_enabled(slot, ss)) {
    switch (slot) {
      case SLOT_SHUFFLE:
        return unavailable("Shuffle");
      case SLOT_PREV:
        return unavailable("Previous");
      case SLOT_PLAY:
        return unavailable(!strcmp(ss->playback_state, "playing") ? "Pause"
                                                                  : "Play");
      case SLOT_NEXT:
        return unavailable("Next");
      case SLOT_REPEAT:
        return unavailable("Repeat");
      case SLOT_GROUP:
        return unavailable("Group volume");
      default:
        return UI_DIRTY;
    }
  }
  if (slot == SLOT_GROUP) {
    vol_popup_open = 1;
    vol_popup_sel = 0;
    vol_drag_active = 0;
    return UI_DIRTY;
  }
  pending_controller_command = slot_command(slot, ss);
  pending_controller_arg = 0;
  return UI_CONTROLLER | UI_DIRTY;
}
static u32 activate_seek(const sendspin_t* ss) {
  s64 target = seek_preview_ms;
  if (target < 0) target = 0;
  if (target > ss->meta_cur.duration_ms) target = ss->meta_cur.duration_ms;
  if (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK)) {
    if (ss->controller_seek_max_ms >= 0 && target > ss->controller_seek_max_ms)
      target = ss->controller_seek_max_ms;
    pending_controller_command = SS_CTL_SEEK;
    pending_controller_arg = (int)target;
  } else if (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE)) {
    s64 current = sendspin_position_ms(ss);
    if (current < 0) return UI_DIRTY;
    pending_controller_command = SS_CTL_SEEK_RELATIVE;
    pending_controller_arg = (int)(target - current);
  } else {
    return unavailable("Seek");
  }
  return UI_CONTROLLER | UI_DIRTY;
}

/* Pointer movement owns the highlight; a d-pad press reveals the ring; the
 * pointer leaving the screen clears everything. 2 px deadband so IR jitter
 * does not steal focus back from the d-pad. */
static void nav_update(int pointer_valid, int px, int py, u32 down) {
  if (pointer_valid) {
    if (last_px < 0 || abs(px - last_px) > 2 || abs(py - last_py) > 2)
      nav_mode = NAV_POINTER;
    last_px = px;
    last_py = py;
  } else {
    last_px = last_py = -1;
    if (nav_mode == NAV_POINTER) nav_mode = NAV_NONE;
  }
  if (down & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_LEFT |
              WPAD_BUTTON_RIGHT))
    nav_mode = NAV_DPAD;
}

u32 ui_input(u32 down, u32 held, u32 code_packed, const sendspin_t* ss,
             int pointer_valid, int pointer_x, int pointer_y) {
  u32 a = UI_NONE;
  nav_update(pointer_valid, pointer_x, pointer_y, down);
  if (!down && !menu_open && !home_menu && !seek_drag_active && !vol_popup_open)
    return a;

  if (home_menu) {
    if (down & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP |
                WPAD_BUTTON_DOWN)) {
      home_sel ^= 1;
      return a | UI_DIRTY;
    }
    if (ui_mode_is_modern() && pointer_valid && (down & WPAD_BUTTON_A)) {
      if (in_rect(pointer_x, pointer_y, 175, 270, 140, 50)) {
        home_menu = 0;
        return UI_HOME_CANCEL | UI_DIRTY;
      }
      if (in_rect(pointer_x, pointer_y, 325, 270, 140, 50)) {
        home_menu = 0;
        return UI_EXIT | UI_DIRTY;
      }
      return a;
    }
    if (down & WPAD_BUTTON_A) {
      home_menu = 0;
      return (home_sel == 1 ? UI_EXIT : UI_HOME_CANCEL) | UI_DIRTY;
    }
    if (down & (WPAD_BUTTON_B | WPAD_BUTTON_HOME)) {
      home_menu = 0;
      return UI_HOME_CANCEL | UI_DIRTY;
    }
    return a;
  }

  if (down & WPAD_BUTTON_HOME) {
    seek_drag_active = 0;
    vol_popup_open = 0;
    home_menu = 1;
    home_sel = 0;
    return UI_HOME_OPEN | UI_DIRTY;
  }
  if (down & WPAD_BUTTON_PLUS) a |= UI_VOL_UP;
  if (down & WPAD_BUTTON_MINUS) a |= UI_VOL_DOWN;
  if (down & WPAD_BUTTON_1) a |= UI_MUTE;

  if (code_packed & (1u << 24)) {
    seek_drag_active = 0;
    vol_popup_open = 0;
    if (down & (WPAD_BUTTON_A | WPAD_BUTTON_B)) a |= UI_PAIR_TOGGLE | UI_DIRTY;
    return a;
  }

  /* ---- group volume popup (Modern player screen) ---- */
  if (vol_popup_open && ui_mode_is_modern() && !menu_open) {
    /* The group disappeared under us (solo, reconnect, role drop). */
    if (!slot_enabled(SLOT_GROUP, ss)) {
      vol_popup_open = 0;
      return a | UI_DIRTY;
    }
    if (down & WPAD_BUTTON_B) {
      vol_popup_open = 0;
      return a | UI_DIRTY;
    }
    if (vol_drag_active) {
      if ((held & WPAD_BUTTON_A) && pointer_valid)
        return a | vol_commit(ss, vol_from_pointer(pointer_x));
      vol_drag_active = 0;
      return a | UI_DIRTY;
    }
    if (pointer_valid && (down & WPAD_BUTTON_A)) {
      if (!in_rect(pointer_x, pointer_y, VP_X, VP_Y, VP_W, VP_H)) {
        vol_popup_open = 0; /* click outside closes */
        return a | UI_DIRTY;
      }
      if (in_rect(pointer_x, pointer_y, VP_SLIDER_X - 8, VP_SLIDER_Y - 12,
                  VP_SLIDER_W + 16, 34)) {
        vol_popup_sel = 0;
        vol_drag_active = 1;
        return a | vol_commit(ss, vol_from_pointer(pointer_x));
      }
      if (in_rect(pointer_x, pointer_y, VP_MUTE_X, VP_MUTE_Y, VP_MUTE_W,
                  VP_MUTE_H)) {
        vol_popup_sel = 1;
        if (!(ss->controller_supported & SS_CTL_MASK(SS_CTL_MUTE)))
          return unavailable("Group mute");
        pending_controller_command = SS_CTL_MUTE;
        pending_controller_arg = !ss->controller_muted;
        return a | UI_CONTROLLER | UI_DIRTY;
      }
      if (in_rect(pointer_x, pointer_y, VP_CLOSE_X, VP_CLOSE_Y, VP_CLOSE_W,
                  VP_CLOSE_H)) {
        vol_popup_open = 0;
        return a | UI_DIRTY;
      }
      return a;
    }
    if (down & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) {
      vol_popup_sel = (vol_popup_sel + 1) % 3;
      return a | UI_DIRTY;
    }
    if (down & WPAD_BUTTON_LEFT) {
      if (vol_popup_sel == 0)
        return a | vol_commit(ss, ss->controller_volume - 5);
      vol_popup_sel = (vol_popup_sel + 2) % 3;
      return a | UI_DIRTY;
    }
    if (down & WPAD_BUTTON_RIGHT) {
      if (vol_popup_sel == 0)
        return a | vol_commit(ss, ss->controller_volume + 5);
      vol_popup_sel = (vol_popup_sel + 1) % 3;
      return a | UI_DIRTY;
    }
    if (down & WPAD_BUTTON_A) {
      if (vol_popup_sel == 1) {
        if (!(ss->controller_supported & SS_CTL_MASK(SS_CTL_MUTE)))
          return unavailable("Group mute");
        pending_controller_command = SS_CTL_MUTE;
        pending_controller_arg = !ss->controller_muted;
        return a | UI_CONTROLLER | UI_DIRTY;
      }
      if (vol_popup_sel == 2) {
        vol_popup_open = 0;
        return a | UI_DIRTY;
      }
      return a | UI_DIRTY;
    }
    return a;
  }

  /* ---- player screen ---- */
  if (!menu_open) {
    if (ui_mode_is_modern()) {
      if (seek_drag_active) {
        if ((held & WPAD_BUTTON_A) && pointer_valid) {
          seek_preview_ms = seek_target_from_pointer(pointer_x, ss);
          return a | UI_DIRTY;
        }
        if (held & WPAD_BUTTON_A) return a;
        seek_drag_active = 0;
        return a | activate_seek(ss);
      }
      if (down & WPAD_BUTTON_A) {
        if (pointer_valid) {
          if (seek_ready(ss) && pointer_y >= PL_SEEK_Y0 &&
              pointer_y <= PL_SEEK_Y1 && pointer_x >= PL_PAD - 10 &&
              pointer_x <= PL_RIGHT + 10) {
            seek_preview_ms = seek_target_from_pointer(pointer_x, ss);
            seek_drag_active = 1;
            return a | UI_DIRTY;
          }
          if (in_menu_button(pointer_x, pointer_y)) {
            open_menu(0);
            return a | UI_DIRTY;
          }
          for (int slot = SLOT_SHUFFLE; slot <= SLOT_REPEAT; slot++) {
            if (!slot_enabled(slot, ss)) continue;
            if (in_slot(pointer_x, pointer_y, slot)) {
              dash_focus = slot;
              return a | activate_slot(slot, ss);
            }
          }
          if (slot_enabled(SLOT_GROUP, ss) &&
              in_rect(pointer_x, pointer_y, PL_CHIP_X, PL_STATUS_Y, PL_CHIP_W,
                      PL_CHIP_H)) {
            dash_focus = SLOT_GROUP;
            return a | activate_slot(SLOT_GROUP, ss);
          }
          /* Empty space is empty: never fall through to a command. */
          return a;
        }
        if (nav_mode != NAV_DPAD) {
          nav_mode = NAV_DPAD;
          return a | UI_DIRTY;
        }
        if (dash_focus == SLOT_MENU) {
          open_menu(1);
          return a | UI_DIRTY;
        }
        return a | activate_slot(dash_focus, ss);
      }
      if (down & WPAD_BUTTON_UP) {
        dash_focus = SLOT_MENU;
        return a | UI_DIRTY;
      }
      if (down & WPAD_BUTTON_DOWN) {
        if (dash_focus == SLOT_MENU) {
          int first = slot_first(ss);
          if (first >= 0) dash_focus = first;
        } else if (dash_focus >= SLOT_SHUFFLE && dash_focus <= SLOT_REPEAT &&
                   slot_enabled(SLOT_GROUP, ss)) {
          dash_focus = SLOT_GROUP;
        }
        return a | UI_DIRTY;
      }
      if (down & WPAD_BUTTON_LEFT) {
        if (dash_focus > SLOT_SHUFFLE && dash_focus <= SLOT_REPEAT)
          dash_focus = slot_step(dash_focus, -1, ss);
        return a | UI_DIRTY;
      }
      if (down & WPAD_BUTTON_RIGHT) {
        if (dash_focus >= SLOT_SHUFFLE && dash_focus < SLOT_REPEAT)
          dash_focus = slot_step(dash_focus, 1, ss);
        return a | UI_DIRTY;
      }
    }
    if (down & WPAD_BUTTON_B) {
      open_menu(1);
      a |= UI_DIRTY;
    }
    return a;
  }

  /* ---- setup: one table drives pointer, d-pad, steppers and refusals ---- */
  const menu_page_t* pg = &menu_pages[page];
  int n = pg->count;
  int vis = menu_visible_rows(n);
  if (sel >= n) sel = n - 1;
  if (sel < 0) sel = 0;

  if (ui_mode_is_modern() && pointer_valid && (down & WPAD_BUTTON_A)) {
    if (in_menu_button(pointer_x, pointer_y)) {
      if (page == PAGE_ROOT) {
        menu_open = 0;
        dash_focus = SLOT_MENU;
      } else {
        page = resolve_page(menu_pages[page].parent);
        sel = 0;
        menu_top = 0;
      }
      return a | UI_DIRTY;
    }
    if (n > vis && pointer_x >= MENU_SB_X - 2 &&
        pointer_x < MENU_SB_X + MENU_SB_W + 2 && pointer_y >= MENU_SB_Y0 &&
        pointer_y < MENU_SB_Y0 + MENU_SB_H) {
      sel = (pointer_y - MENU_SB_Y0) * n / MENU_SB_H;
      if (sel >= n) sel = n - 1;
      menu_ensure_visible();
      return a | UI_DIRTY;
    }
    int vi = menu_row_at(pointer_x, pointer_y, vis);
    if (vi >= 0) {
      int row = menu_top + vi;
      int ry = MENU_ROW_Y0 + vi * MENU_ROW_H;
      const menu_item_t* it = &pg->items[row];
      if (it->kind == MI_VALUE) {
        if (in_menu_step(pointer_x, pointer_y, MENU_STEP_MX, ry)) {
          sel = row;
          return a | menu_dispatch(row, ss, -1) | UI_DIRTY;
        }
        if (in_menu_step(pointer_x, pointer_y, MENU_STEP_PX, ry)) {
          sel = row;
          return a | menu_dispatch(row, ss, 1) | UI_DIRTY;
        }
      }
      if (sel != row) {
        sel = row;
        a |= UI_DIRTY;
      }
      if (it->kind == MI_PAGE) {
        page = resolve_page(it->target);
        sel = 0;
        menu_top = 0;
        return a | UI_DIRTY;
      }
      if (it->kind == MI_ACTION)
        return a | menu_dispatch(row, ss, 0) | UI_DIRTY;
      return a | UI_DIRTY;
    }
    return a;
  }
  if (down & WPAD_BUTTON_UP) {
    sel = (sel + n - 1) % n;
    menu_ensure_visible();
    return a | UI_DIRTY;
  }
  if (down & WPAD_BUTTON_DOWN) {
    sel = (sel + 1) % n;
    menu_ensure_visible();
    return a | UI_DIRTY;
  }
  if (down & WPAD_BUTTON_B) {
    if (page == PAGE_ROOT) {
      menu_open = 0;
      dash_focus = SLOT_MENU;
    } else {
      page = resolve_page(menu_pages[page].parent);
      sel = 0;
      menu_top = 0;
    }
    return a | UI_DIRTY;
  }
  if (down & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) {
    if (row_is_value(page, sel))
      a |= menu_dispatch(sel, ss, (down & WPAD_BUTTON_RIGHT) ? 1 : -1);
    return a | UI_DIRTY;
  }
  if (down & WPAD_BUTTON_A) {
    const menu_item_t* it = &pg->items[sel];
    if (it->kind == MI_PAGE) {
      page = resolve_page(it->target);
      sel = 0;
      menu_top = 0;
      return a | UI_DIRTY;
    }
    if (it->kind == MI_ACTION) return a | menu_dispatch(sel, ss, 0) | UI_DIRTY;
    return a | UI_DIRTY;
  }
  return a;
}

const char* ui_unavailable_take(void) {
  const char* label = unavailable_label;
  unavailable_label = NULL;
  return label;
}
int ui_setting_take(int* id, int* dir) {
  if (pending_setting_id <= SET_NONE || !id || !dir) return 0;
  *id = pending_setting_id;
  *dir = pending_setting_dir;
  pending_setting_id = -1;
  return 1;
}

int ui_controller_take(int* command, int* argument) {
  if (!pending_controller_command || !command || !argument) return 0;
  *command = pending_controller_command;
  *argument = pending_controller_arg;
  pending_controller_command = 0;
  pending_controller_arg = 0;
  return 1;
}

int ui_edit_text(const char* title, char* value, size_t cap,
                 int sleep_minutes) {
  char edit[256];
  int key_x = 0, key_y = 0;
  size_t cursor;
  int pointer_valid = 0, pointer_x = 0, pointer_y = 0;
  int uppercase = 0;
  int redraw = 1, confirm_exit = 0, confirm_sel = 0;
  int sleeping = 0;
  int last_pointer_valid = 0, last_pointer_x = 0, last_pointer_y = 0;
  s64 last_activity_us = now_us();
  if (!value || cap < 2 || cap > sizeof edit) return -1;
  snprintf(edit, sizeof edit, "%s", value);
  if (!edit[0] && title && !strcasecmp(title, "SERVER URL")) {
    snprintf(edit, sizeof edit, "ws://****:8927/sendspin");
    cursor = strlen("ws://****");
  } else {
    cursor = strlen(edit);
  }
  for (;;) {
    if (redraw) {
      if (ui_mode_is_modern()) {
        draw_editor_gx(title ? title : "EDIT TEXT", edit, cursor, key_x, key_y,
                       uppercase, pointer_valid, pointer_x, pointer_y,
                       confirm_exit, confirm_sel);
      } else {
        ui_clear();
        box_rule(1);
        box_row(2, ACC, "  EDIT %s", title ? title : "TEXT");
        box_rule(3);
        char before[112];
        size_t start = cursor > 50 ? cursor - 50 : 0;
        size_t prefix = cursor - start;
        if (prefix >= sizeof before) prefix = sizeof before - 1;
        memcpy(before, edit + start, prefix);
        before[prefix] = 0;
        box_row(5, TXT, "  Value: %s|%.58s", before, edit + cursor);
        box_row(6, MUT,
                "  Arrows move   +/- cursor   A types   B deletes   HOME "
                "save/discard");
        for (int y = 0; y < 7; y++) {
          char line[160];
          size_t used = 0;
          line[0] = 0;
          for (int x = 0; x < 8; x++) {
            char label[16], cell[24];
            snprintf(label, sizeof label, "%s", text_keys[y][x]);
            if (uppercase && strlen(label) == 1 && label[0] >= 'a' &&
                label[0] <= 'z')
              label[0] = (char)(label[0] - 'a' + 'A');
            snprintf(cell, sizeof cell, "%s[%-5.5s]", x ? " " : "  ", label);
            size_t n = strlen(cell);
            if (used + n >= sizeof line) break;
            memcpy(line + used, cell, n + 1);
            used += n;
          }
          box_row(8 + y, NULL, "%s", line);
          if (y == key_y) {
            char selected[24], label[16];
            snprintf(label, sizeof label, "%s", text_keys[y][key_x]);
            if (uppercase && strlen(label) == 1 && label[0] >= 'a' &&
                label[0] <= 'z')
              label[0] = (char)(label[0] - 'a' + 'A');
            snprintf(selected, sizeof selected, "[%s]", label);
            put(8 + y, 4 + key_x * 8, ACC, selected);
          }
        }
        box_rule(box_bot - 2);
        box_row(box_bot - 1, MUT,
                "  Arrows move around keys; +/- moves the text cursor.");
        box_rule(box_bot);
      }
      if (confirm_exit && !ui_mode_is_modern())
        draw_editor_exit_retro(confirm_sel);
      redraw = 0;
    }
    VIDEO_WaitVSync();
    WPAD_ScanPads();
    u32 down = WPAD_ButtonsDown(0);
    WPADData* wpad = WPAD_Data(0);
    pointer_x = wpad ? wpad->ir.x : 0;
    pointer_y = wpad ? wpad->ir.y : 0;
    pointer_valid = ui_mode_is_modern() && wpad && wpad->ir.valid &&
                    pointer_x >= 0 && pointer_x < 640 && pointer_y >= 0 &&
                    pointer_y < 480;
    if (pointer_valid != last_pointer_valid ||
        (pointer_valid &&
         (pointer_x != last_pointer_x || pointer_y != last_pointer_y)))
      redraw = 1;
    last_pointer_valid = pointer_valid;
    last_pointer_x = pointer_x;
    last_pointer_y = pointer_y;
    nav_update(pointer_valid, pointer_x, pointer_y, down);
    if (pointer_valid && !confirm_exit) {
      int px = pointer_x - 38;
      int py = pointer_y - 152;
      int cell_x = px / 71, cell_y = py / 36;
      int in_cell = px >= 0 && py >= 0 && cell_x < 8 && cell_y < 7 &&
                    px % 71 < 65 && py % 36 < 29;
      if ((down & WPAD_BUTTON_A) && in_cell) {
        key_x = cell_x;
        key_y = cell_y;
      } else if ((down & WPAD_BUTTON_A) && pointer_y >= 60 && pointer_y < 100 &&
                 pointer_x >= 24 && pointer_x < 614) {
        size_t start = cursor;
        while (start > 0) {
          char prefix[256];
          size_t n = cursor - start + 1;
          memcpy(prefix, edit + start - 1, n);
          prefix[n] = 0;
          if (ui_gx_text_width(19, prefix) > 570) break;
          start--;
        }
        int target_x = pointer_x - 24;
        cursor = start;
        for (size_t i = start; i <= strlen(edit); i++) {
          char prefix[256];
          size_t n = i - start;
          memcpy(prefix, edit + start, n);
          prefix[n] = 0;
          if (ui_gx_text_width(19, prefix) >= target_x) {
            cursor = i;
            break;
          }
          cursor = i;
        }
        redraw = 1;
        down &= ~WPAD_BUTTON_A;
      } else if ((down & WPAD_BUTTON_A) && !in_cell) {
        down &= ~WPAD_BUTTON_A;
      }
    }
    if (down) {
      last_activity_us = now_us();
      if (sleeping) {
        VIDEO_SetBlack(FALSE);
        VIDEO_Flush();
        sleeping = 0;
        redraw = 1;
      }
    } else if (!sleeping && sleep_minutes > 0 &&
               now_us() - last_activity_us >= (s64)sleep_minutes * 60000000) {
      VIDEO_SetBlack(TRUE);
      VIDEO_Flush();
      sleeping = 1;
    }
    if (!down) {
      log_pump();
      continue;
    }
    redraw = 1;
    if (confirm_exit) {
      if (down & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP |
                  WPAD_BUTTON_DOWN)) {
        confirm_sel ^= 1;
      } else if (down & WPAD_BUTTON_HOME) {
        confirm_exit = 0;
      } else if (down & WPAD_BUTTON_A) {
        if (pointer_valid) {
          if (in_rect(pointer_x, pointer_y, 160, 254, 140, 42)) {
            snprintf(value, cap, "%s", edit);
            return 1;
          }
          if (in_rect(pointer_x, pointer_y, 340, 254, 140, 42)) return 0;
        } else if (confirm_sel == 0) {
          snprintf(value, cap, "%s", edit);
          return 1;
        } else {
          return 0;
        }
      } else if (down & WPAD_BUTTON_B) {
        return 0;
      }
      continue;
    }
    if (down & WPAD_BUTTON_HOME) {
      confirm_exit = 1;
      confirm_sel = 0;
      continue;
    }
    if ((down & WPAD_BUTTON_MINUS) && cursor) cursor--;
    if ((down & WPAD_BUTTON_PLUS) && cursor < strlen(edit)) cursor++;
    if (down & WPAD_BUTTON_B) {
      if (cursor) {
        size_t n = strlen(edit);
        memmove(edit + cursor - 1, edit + cursor, n - cursor + 1);
        cursor--;
      }
    }
    if (down & WPAD_BUTTON_LEFT) key_x = (key_x + 7) % 8;
    if (down & WPAD_BUTTON_RIGHT) key_x = (key_x + 1) % 8;
    if (down & WPAD_BUTTON_UP) key_y = (key_y + 6) % 7;
    if (down & WPAD_BUTTON_DOWN) key_y = (key_y + 1) % 7;
    if (down & WPAD_BUTTON_A) {
      const char* key = text_keys[key_y][key_x];
      size_t n = strlen(edit), add = 0;
      if (!strcmp(key, "SAVE")) {
        snprintf(value, cap, "%s", edit);
        return 1;
      }
      if (!strcmp(key, "SHIFT"))
        uppercase = !uppercase;
      else if (!strcmp(key, "DEL")) {
        if (cursor) {
          memmove(edit + cursor - 1, edit + cursor, n - cursor + 1);
          cursor--;
        }
      } else if (!strcmp(key, "CLEAR")) {
        edit[0] = 0;
        cursor = 0;
      } else if (!strcmp(key, "space")) {
        if (n + 1 < cap && n + 1 < sizeof edit) {
          memmove(edit + cursor + 1, edit + cursor, n - cursor + 1);
          edit[cursor++] = ' ';
        }
      } else {
        add = strlen(key);
        if (n + add < cap && n + add < sizeof edit) {
          if (uppercase && add == 1 && key[0] >= 'a' && key[0] <= 'z') {
            memmove(edit + cursor + 1, edit + cursor, n - cursor + 1);
            edit[cursor++] = (char)(key[0] - 'a' + 'A');
          } else {
            memmove(edit + cursor + add, edit + cursor, n - cursor + 1);
            memcpy(edit + cursor, key, add);
            cursor += add;
          }
        }
      }
    }
    log_pump();
  }
}
