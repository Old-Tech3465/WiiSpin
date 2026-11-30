#ifndef UI_H
#define UI_H
#include "common.h"
#include "sendspin.h"
#include "identity.h"
#include "audio.h"
#include "viz.h"

/* Colour themes. The console background stays black; a theme picks the
 * accent used for headings, the menu cursor and the spectrum bars. */
enum {
    UI_THEME_GREEN = 0,
    UI_THEME_AMBER,
    UI_THEME_BLUE,
    UI_THEME_MONO,
    UI_THEME_COUNT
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

/* Everything the screens read. Filled by main.c once per redraw so ui.c
 * never reaches into globals or calls into the protocol. */
typedef struct {
    const sendspin_t *ss;
    const identity_t *id;
    const viz_view_t *vv;
    const audio_stats_t *as;
    const char *url, *discovery, *ip, *msg;
    u32 heap_free, heap_low, stack_free;
    int latency_us, viz_color, disc_light;
    int buffer_ms;
    int pair_hold, reconnecting, attempts, disconnected;
    s64 reconnect_secs;
} ui_view_t;

void ui_init(int theme, int viz_color);
void ui_set_theme(int theme);
int  ui_theme_get(void);
const char *ui_theme_name(int theme);
int  ui_theme_parse(const char *name);
void ui_set_viz_color(int on);

/* code_packed is ss.pair.code_packed: while a code is live the only keys
 * that do anything are volume, mute, B (cancel pairing) and HOME. */
u32  ui_input(u32 down, u32 code_packed);
void ui_close_menu(void);
void ui_clear(void);
void ui_draw(const ui_view_t *v);

/* Fast partial redraw of the spectrum and level rows. Call at ~20 Hz,
 * independent of the full-page redraw. Draws only when the player screen is
 * the visible view: the menu and the pairing-code screen own those rows, so
 * it does nothing then. */
void ui_draw_live(const viz_view_t *v, u32 code_packed);

/* Boot / discovery lines, before the main loop starts. */
void ui_boot(int row, const char *fmt, ...);
void ui_search(s64 elapsed_us);
#endif