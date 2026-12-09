#ifndef UI_H
#define UI_H
#include "audio.h"
#include "common.h"
#include "identity.h"
#include "sendspin.h"
#include "settings.h"
#include "viz.h"

enum {
  UI_THEME_GREEN = 0,
  UI_THEME_AMBER,
  UI_THEME_BLUE,
  UI_THEME_MONO,
  UI_THEME_CYAN,
  UI_THEME_PURPLE,
  UI_THEME_ROSE,
  UI_THEME_AUTO,
  UI_THEME_COUNT
};

enum { UI_MODE_MODERN = 0, UI_MODE_RETRO, UI_MODE_COUNT };

#define UI_NONE 0u
#define UI_VOL_UP (1u << 0)
#define UI_VOL_DOWN (1u << 1)
#define UI_MUTE (1u << 2)
#define UI_RECONNECT (1u << 3)
#define UI_PAIR_TOGGLE (1u << 4)
/* Bit 5 was reserved for the long pairing token, which invariant 10 keeps
 * hidden. Reused for "the server does not allow this control", so no new bit
 * is needed and the token stays out of the UI. */
#define UI_UNAVAILABLE (1u << 5)
#define UI_SETTING_ADJUST (1u << 6) /* reused from UI_LED_TOGGLE */
#define UI_LED_TEST (1u << 7)
#define UI_DELAY_DOWN (1u << 8)
#define UI_DELAY_UP (1u << 9)
#define UI_LAT_DOWN (1u << 10)
#define UI_LAT_UP (1u << 11)
/* bits 12-14 freed by UI_SETTING_ADJUST */
#define UI_STATS (1u << 15)
#define UI_EXIT (1u << 16)
#define UI_DIRTY (1u << 17)
#define UI_BUF_DOWN (1u << 18)
#define UI_BUF_UP (1u << 19)
#define UI_SLEEP_DOWN (1u << 20)
#define UI_SLEEP_UP (1u << 21)
#define UI_EDIT_URL (1u << 22)
#define UI_CALIBRATE (1u << 23)
#define UI_EDIT_NAME (1u << 24)
#define UI_TOGGLE_UNPAIRED (1u << 25)
#define UI_TOGGLE_RECONNECT (1u << 26)
#define UI_CONTROLLER (1u << 27)
#define UI_MODE_PREV (1u << 28)
#define UI_MODE_NEXT (1u << 29)
#define UI_HOME_OPEN (1u << 30)
#define UI_HOME_CANCEL (1u << 31)

/* Transient on-screen control feedback: volume, mute and output delay get a
 * short-lived chip instead of replacing the footer hint line. */
#define UI_OSD_NONE 0
#define UI_OSD_VOLUME 1
#define UI_OSD_MUTE 2
#define UI_OSD_DELAY 3

typedef struct {
  const sendspin_t* ss;
  const identity_t* id;
  const viz_view_t* vv;
  const audio_stats_t* as;
  const char *url, *player_name, *ip, *msg;
  u32 heap_free, heap_low, stack_free;
  int latency_us, viz_color, disc_light, screen_sleep_min;
  int allow_unpaired, auto_reconnect;
  int buffer_ms;
  int disp_width, disp_shift_x, disp_shift_y;
  const ui_settings_t* ui;
  int pair_hold, reconnecting, attempts, disconnected;
  int pointer_valid, pointer_x, pointer_y;
  int osd_kind, osd_value;
  s64 reconnect_secs;
} ui_view_t;

void ui_init(int theme, int viz_color);
int ui_mode_get(void);
int ui_mode_is_modern(void);
const char* ui_mode_name(int mode);
int ui_mode_parse(const char* name);
int ui_set_mode(int mode);
void ui_retheme_menu(void);
void ui_set_theme(int theme);
int ui_theme_get(void);
const char* ui_theme_name(int theme);
int ui_theme_parse(const char* name);
void ui_set_viz_color(int on);
void ui_set_palette(const color_t* c);
void ui_set_retro_opts(int show_level, int show_beat, int show_album);
void ui_set_retro_spectrum(int mode);

/* Shared with display.c so the calibration screen matches the theme. */
u32 ui_accent_rgba(void);
void ui_draw_pointer(int x, int y, int open_hover);

u32 ui_input(u32 down, u32 held, u32 code_packed, const sendspin_t* ss,
             int pointer_valid, int pointer_x, int pointer_y);
void ui_close_menu(void);
void ui_open_server_setup(void);
void ui_clear(void);
void ui_draw(const ui_view_t* v);
void ui_draw_screensaver(const ui_view_t* v);
int ui_edit_text(const char* title, char* value, size_t cap, int sleep_minutes);
int ui_controller_take(int* command, int* argument);
int ui_setting_take(int* id, int* dir);
/* Label of the control the server refused, or NULL. Clears the pending flag.
 * ui.c only names what was pressed; main.c owns the message text. */
const char* ui_unavailable_take(void);
void ui_draw_live(const viz_view_t* v, u32 code_packed);
void ui_boot(int row, const char* fmt, ...);

#endif