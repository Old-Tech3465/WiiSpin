#ifndef UI_H
#define UI_H
#include "common.h"
#include "sendspin.h"
#include "identity.h"
#include "audio.h"
#include "viz.h"

/* Themes share their accent across both renderers. Modern uses blurred
 * artwork when available and black otherwise; Retro uses a black background. */
enum {
    UI_THEME_GREEN = 0,
    UI_THEME_AMBER,
    UI_THEME_BLUE,
    UI_THEME_MONO,
    UI_THEME_CYAN,
    UI_THEME_PURPLE,
    UI_THEME_ROSE,
    UI_THEME_COUNT
};

enum {
    UI_MODE_MODERN = 0,
    UI_MODE_RETRO,
    UI_MODE_COUNT
};

/* Action bits returned by ui_input(). The UI owns navigation and decides
 * what a button MEANS; main.c owns every side effect. */
#define UI_NONE        0u
#define UI_VOL_UP      (1u << 0)
#define UI_VOL_DOWN    (1u << 1)
#define UI_MUTE        (1u << 2)
#define UI_RECONNECT   (1u << 3)
#define UI_PAIR_TOGGLE (1u << 4)
#define UI_TOKEN_SHOW  (1u << 5)   /* reserved: long token is not shown in the UI */
#define UI_LED_TOGGLE  (1u << 6)
#define UI_LED_TEST    (1u << 7)
#define UI_DELAY_DOWN  (1u << 8)
#define UI_DELAY_UP    (1u << 9)
#define UI_LAT_DOWN    (1u << 10)
#define UI_LAT_UP      (1u << 11)
#define UI_THEME_PREV  (1u << 12)
#define UI_THEME_NEXT  (1u << 13)
#define UI_VIZ_TOGGLE  (1u << 14)
#define UI_STATS       (1u << 15)
#define UI_EXIT        (1u << 16)
#define UI_DIRTY       (1u << 17)
#define UI_BUF_DOWN    (1u << 18)
#define UI_BUF_UP      (1u << 19)
#define UI_SLEEP_DOWN  (1u << 20)
#define UI_SLEEP_UP    (1u << 21)
#define UI_EDIT_URL    (1u << 22)
#define UI_EDIT_NAME   (1u << 24)
#define UI_TOGGLE_UNPAIRED (1u << 25)
#define UI_TOGGLE_RECONNECT (1u << 26)
#define UI_CONTROLLER   (1u << 27)
#define UI_MODE_PREV    (1u << 28)
#define UI_MODE_NEXT    (1u << 29)
#define UI_HOME_OPEN    (1u << 30)
#define UI_HOME_CANCEL  (1u << 31)

/* Everything the screens read. Filled by main.c once per redraw so ui.c
 * never reaches into globals or calls into the protocol. */
typedef struct {
    const sendspin_t *ss;
    const identity_t *id;
    const viz_view_t *vv;
    const audio_stats_t *as;
    const char *url, *player_name, *ip, *msg;
    u32 heap_free, heap_low, stack_free;
    int latency_us, viz_color, disc_light, screen_sleep_min;
    int allow_unpaired, auto_reconnect;
    int buffer_ms;
    int pair_hold, reconnecting, attempts, disconnected;
    int pointer_valid, pointer_x, pointer_y;
    s64 reconnect_secs;
} ui_view_t;

void ui_init(int theme, int viz_color);
int  ui_mode_get(void);
int  ui_mode_is_modern(void);
const char *ui_mode_name(int mode);
int  ui_mode_parse(const char *name);
int  ui_set_mode(int mode);
void ui_set_theme(int theme);
int  ui_theme_get(void);
const char *ui_theme_name(int theme);
int  ui_theme_parse(const char *name);
void ui_set_viz_color(int on);

/* code_packed is ss.pair.code_packed: while a code is live the only keys
 * that do anything are volume, mute, A/B (cancel pairing) and HOME. */
u32  ui_input(u32 down, u32 held, u32 code_packed, const sendspin_t *ss,
              int pointer_valid, int pointer_x, int pointer_y);
void ui_close_menu(void);
void ui_open_server_setup(void);
void ui_clear(void);
void ui_draw(const ui_view_t *v);
int  ui_edit_text(const char *title, char *value, size_t cap, int sleep_minutes);
int  ui_controller_take(int *command, int *argument);

/* Fast partial redraw of Retro spectrum rows. Modern mode redraws its player
 * view from ui_draw(); the menu and pairing-code views own the display. */
void ui_draw_live(const viz_view_t *v, u32 code_packed);

/* Boot lines, before the main loop starts. */
void ui_boot(int row, const char *fmt, ...);
#endif