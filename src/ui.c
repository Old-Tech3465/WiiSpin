/* Modern GX and Retro console screens share one menu and input state.
 *
 * Main-thread only, paced by VIDEO_WaitVSync() in main.c. This file draws and
 * interprets buttons; it performs no protocol, SD or LED side effects. Those
 * belong to main.c, which acts on the bits ui_input() returns.
 *
 * The Retro renderer uses only ASCII and SGR colour codes: the libogc console
 * font has no box-drawing glyphs, so frames use '+', '-', and '|'.
 *
 * Grid: the console size is measured with CON_GetMetrics(), never assumed.
 * Writing to the LAST column makes the console wrap, and wrapping on the
 * last row makes it scroll - that clipped the box's right border and pushed
 * the whole frame up. Everything here stays one column and one row inside
 * the measured edge.
 *
 * Pairing is six-digit dynamic code only: the long pairing token is not
 * shown anywhere in this UI. */
#include "ui.h"
#include "ui_gx.h"
#include "disc_led.h"
#include "log.h"
#include "version.h"
#include <console.h>
#include <wiiuse/wpad.h>
#include <stdarg.h>
#include <strings.h>

#define SPEC_ROWS 7
#define SPEC_TOP  16
#define SPEC_BINS VIZ_DEF_BINS
#define DASH_CONTROLS_Y 292
#define DASH_MENU_X 546
#define DASH_MENU_Y 24

enum {
    PAGE_ROOT = 0,
    PAGE_SERVER,
    PAGE_PLAYBACK,
    PAGE_PAIRING,
    PAGE_AUDIO,
    PAGE_APPEARANCE,
    PAGE_DIAG,
    PAGE_COUNT
};

static const char *ACC = "\x1b[92m";   /* accent  */
static const char *DIM = "\x1b[32m";   /* dim accent */
static const char *TXT = "\x1b[97m";   /* body text */
static const char *MUT = "\x1b[37m";   /* muted */
static const char *RST = "\x1b[0m";

static int theme = UI_THEME_GREEN;
static int ui_mode = UI_MODE_RETRO;
static int viz_color = 1;
static int menu_open, page, sel;
static int home_menu;
static int dash_focus = 1;
static int seek_drag_active;
static s64 seek_preview_ms;
static int pending_controller_command, pending_controller_arg;
static const char *text_keys[7][8] = {
    {"q", "w", "e", "r", "t", "7", "8", "9"},
    {"y", "u", "i", "o", "p", "4", "5", "6"},
    {"a", "s", "d", "f", "g", "1", "2", "3"},
    {"h", "j", "k", "l", "z", "@", ".", "0"},
    {"x", "c", "v", "b", "n", "/", ":", "_"},
    {"m", "-", "?", "!", "=", "&", "+", "space"},
    {"SHIFT", "CLEAR", "DEL", "SAVE", "[", "]", "#", "%"}
};

static void gx_round_rect(int x, int y, int width, int height, int radius,
                          u32 color);

static void draw_pointer_gx(int x, int y) {
    gx_round_rect(x + 2, y + 13, 23, 19, 8, 0x000000B0);
    gx_round_rect(x + 4, y + 15, 19, 15, 6, 0xF5FAFFFF);
    gx_round_rect(x + 8, y, 11, 24, 5, 0x000000FF);
    gx_round_rect(x + 10, y + 2, 7, 21, 3, 0xFFFFFFFF);
    gx_round_rect(x, y + 19, 12, 9, 4, 0x000000FF);
    gx_round_rect(x + 2, y + 21, 8, 5, 2, 0xE5F4FFFF);
}

/* Measured console grid, and the geometry derived from it. */
static int con_cols = 80, con_rows = 25;
static int row_w = 79;      /* text width for row(): one column spare */
static int box_w = 78;      /* full frame width, including both '|' */
static int box_bot = 23;    /* bottom rule row: one row spare */

static void measure(void) {
    int c = 0, r = 0;
    CON_GetMetrics(&c, &r);
    if (c >= 40 && c <= 160) con_cols = c;
    if (r >= 18 && r <= 60)  con_rows = r;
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

/* ---- low-level drawing ---- */
static void row(int r, const char *fmt, ...) {
    char buf[200];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    printf("\x1b[%d;0H%-*.*s", r, row_w, row_w, buf);
}

static void rowc(int r, const char *col, const char *fmt, ...) {
    char buf[200];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    printf("\x1b[%d;0H%s%-*.*s%s", r, col, row_w, row_w, buf, RST);
}

/* Positioned, coloured, no padding: the caller supplies an exact-width line. */
static void put(int r, int c, const char *col, const char *s) {
    printf("\x1b[%d;%dH%s%s%s", r, c, col, s, RST);
}

static void blank(int r) { row(r, "%s", ""); }
static void gx_text_limited(int x, int y, int size, u32 color,
                            const char *text, int max_width);

void ui_clear(void) {
    if (ui_mode == UI_MODE_MODERN && ui_gx_ready()) {
        ui_gx_begin(theme);
        ui_gx_end();
    } else {
        printf("\x1b[2J");
    }
}

void ui_boot(int r, const char *fmt, ...) {
    char buf[200];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (ui_mode_is_modern()) {
        int y = 52 + r * 25;
        if (y > 400) y = 400;
        ui_gx_begin(theme);
        ui_gx_fill(28, 48, 584, 370, 0x00000070);
        gx_text_limited(52, y, 18, 0xE2E8EEFF, buf, 530);
        ui_gx_end();
        return;
    }
    row(r, "  %s", buf);
}

/* Frame rows start at column 0 and span box_w columns, so the right-hand
 * '|' is always at least two columns clear of the console edge. */
static void box_rule(int r) {
    char b[136];
    b[0] = '+';
    memset(b + 1, '-', box_w - 2);
    b[box_w - 1] = '+';
    b[box_w] = 0;
    put(r, 0, DIM, b);
}

static void box_row(int r, const char *col, const char *fmt, ...) {
    char text[200], pad[128];
    int inner = box_w - 2;
    if (inner > 126) inner = 126;
    va_list ap; va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    snprintf(pad, sizeof pad, "%-*.*s", inner, inner, text);
    /* One printf at one position, with the colour changes embedded: the
     * borders stay DIM and only the inner text takes the row colour. Padding
     * is done into `pad` first so the escape bytes never count toward the
     * visible width, and there is no second pass to land on the left '|'. */
    printf("\x1b[%d;0H%s|%s%s%s|%s", r, DIM,
           (col && col[0]) ? col : DIM, pad, DIM, RST);
}

/* ---- themes ---- */
void ui_set_theme(int t) {
    if (t < 0 || t >= UI_THEME_COUNT) t = UI_THEME_GREEN;
    theme = t;
    switch (t) {
    case UI_THEME_AMBER: ACC = "\x1b[93m"; DIM = "\x1b[33m"; break;
    case UI_THEME_BLUE:  ACC = "\x1b[94m"; DIM = "\x1b[34m"; break;
    case UI_THEME_MONO:  ACC = "\x1b[97m"; DIM = "\x1b[37m"; break;
    case UI_THEME_CYAN:  ACC = "\x1b[96m"; DIM = "\x1b[36m"; break;
    case UI_THEME_PURPLE: ACC = "\x1b[95m"; DIM = "\x1b[35m"; break;
    case UI_THEME_ROSE:  ACC = "\x1b[91m"; DIM = "\x1b[31m"; break;
    default:             ACC = "\x1b[92m"; DIM = "\x1b[32m"; break;
    }
    TXT = "\x1b[97m";
    MUT = "\x1b[37m";
}

int ui_theme_get(void) { return theme; }

const char *ui_theme_name(int t) {
    switch (t) {
    case UI_THEME_AMBER: return "amber";
    case UI_THEME_BLUE:  return "blue";
    case UI_THEME_MONO:  return "mono";
    case UI_THEME_CYAN: return "cyan";
    case UI_THEME_PURPLE: return "purple";
    case UI_THEME_ROSE: return "rose";
    default:             return "green";
    }
}

int ui_theme_parse(const char *n) {
    if (!n) return UI_THEME_GREEN;
    if (!strcasecmp(n, "amber") || !strcasecmp(n, "orange")) return UI_THEME_AMBER;
    if (!strcasecmp(n, "blue"))  return UI_THEME_BLUE;
    if (!strcasecmp(n, "mono") || !strcasecmp(n, "white")) return UI_THEME_MONO;
    if (!strcasecmp(n, "cyan")) return UI_THEME_CYAN;
    if (!strcasecmp(n, "purple")) return UI_THEME_PURPLE;
    if (!strcasecmp(n, "rose")) return UI_THEME_ROSE;
    return UI_THEME_GREEN;
}

void ui_set_viz_color(int on) { viz_color = on ? 1 : 0; }

int ui_mode_get(void) { return ui_mode; }

int ui_mode_is_modern(void) {
    return ui_mode == UI_MODE_MODERN && ui_gx_ready();
}

const char *ui_mode_name(int mode) {
    return mode == UI_MODE_MODERN ? "modern" : "retro";
}

int ui_mode_parse(const char *name) {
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
    home_menu = 0;
    dash_focus = 1;
}

void ui_close_menu(void) {
    menu_open = 0;
    page = PAGE_ROOT;
    sel = 0;
    dash_focus = 1;
}
void ui_open_server_setup(void) {
    menu_open = 1;
    page = PAGE_SERVER;
    sel = 0;
    dash_focus = 3;
}

/* ---- shared helpers ---- */
static const char *dash(const char *s) { return (s && s[0]) ? s : "-"; }

static const char *led_state(void) {
    if (!disc_led_available()) return "n/a";
    return disc_led_enabled() ? "on" : "off";
}

static void fmt_time(s64 ms, char *out, size_t cap) {
    if (ms < 0) { snprintf(out, cap, "--:--"); return; }
    s64 t = ms / 1000;
    int m = (int)(t / 60), s = (int)(t % 60);
    if (m > 999) m = 999;
    snprintf(out, cap, "%d:%02d", m, s);
}

static void position_line(const sendspin_t *ss, char *out, size_t cap) {
    s64 pos = sendspin_position_ms(ss);
    if (pos < 0) { snprintf(out, cap, "live / no timeline"); return; }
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

/* ---- player screen ---- */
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
                if (viz_color) {
                    printf("%s## ", (from_bottom >= SPEC_ROWS) ? ACC : DIM);
                } else printf("## ");
            } else if (ph == from_bottom && ph > 0) {
                if (viz_color) printf("%s-- ", TXT);
                else printf("-- ");
            } else printf("   ");
        }
        printf("%s ", viz_color ? RST : "");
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

static void draw_player(const ui_view_t *v) {
    const sendspin_t *ss = v->ss;
    char pos[80];
    int hm = ss->meta_cur.valid;
    position_line(ss, pos, sizeof pos);
    rowc(1, ACC, "  WiiSpin %s                                          [B] Menu",
         WIISPIN_VERSION);
    rowc(2, DIM, "  ------------------------------------------------------------------------");
    rowc(3, ACC, "  NOW PLAYING");
    row(4, "    Title     %s", hm ? dash(ss->meta_cur.title) : "(nothing playing)");
    row(5, "    Artist    %s", hm ? dash(ss->meta_cur.artist) : "");
    row(6, "    Album     %s", hm ? dash(ss->meta_cur.album) : "");
    row(7, "    Position  %s", hm ? pos : "");
    blank(8);
    row(9,  "    Server    %-24s  State  %s", ss->server_name, ss->playback_state);
    row(10, "    Group     %s", dash(ss->group_name));
    row(11, "    Vol %3d%%%s   Delay %d ms   Buf %lu kB   Clk %s",
        ss->volume, ss->muted ? " MUTE" : "     ", ss->output_delay_ms,
        (unsigned long)(v->as->queued_bytes / 1024), ss->clock_synced ? "ok" : "..");
    row(12, "    %s", ss->status);
    if (v->pair_hold) rowc(13, ACC, "  Pairing window open - press B, then Pairing");
    else row(13, "  %s", v->msg);
    blank(14);
    if (v->vv->active && !v->pair_hold) {
        row(15, "  SPECTRUM  %d bins / %d Hz   disc LED %s",
            v->vv->n_bins, v->vv->rate_max, led_state());
        draw_spectrum(v->vv);
        draw_level(v->vv);
    } else {
        row(15, "  SPECTRUM  %s   disc LED %s",
            v->pair_hold ? "paused for pairing"
                         : (ss->viz_role ? "waiting..." : "role off"), led_state());
        for (int r = SPEC_TOP; r < SPEC_TOP + SPEC_ROWS; r++) blank(r);
        blank(23);
    }
    rowc(24, MUT, "  B setup   HOME exit menu   Use Setup > Playback Controls");
}

/* ---- menu ---- */
static int page_rows(int p) {
    switch (p) {
    case PAGE_ROOT:       return 6;
    case PAGE_SERVER:     return 8;
    case PAGE_PLAYBACK:   return 10;
    case PAGE_PAIRING:    return 3;   /* state, gesture, client ID */
    case PAGE_AUDIO:      return 6;
    case PAGE_APPEARANCE: return 6;
    default:              return 6;   /* PAGE_DIAG */
    }
}

static const char *page_title(int p) {
    switch (p) {
    case PAGE_SERVER:     return "SERVER & CONNECTION";
    case PAGE_PLAYBACK:   return "PLAYBACK CONTROLS";
    case PAGE_PAIRING:    return "PAIRING";
    case PAGE_AUDIO:      return "AUDIO & SYNC";
    case PAGE_APPEARANCE: return "APPEARANCE";
    case PAGE_DIAG:       return "DIAGNOSTICS";
    default:              return "SETUP";
    }
}

/* Value rows accept Left/Right; action rows fire on A. */
static int row_is_value(int p, int i) {
    if (p == PAGE_AUDIO) return i == 0 || i == 2 || i == 3 || i == 4;
    if (p == PAGE_PLAYBACK) return i == 4 || i == 5;
    if (p == PAGE_APPEARANCE) return i == 0 || i == 1 || i == 4;
    return 0;
}

static int row_is_action(int p, int i) {
    if (p == PAGE_ROOT) return 1;
    if (p == PAGE_SERVER) return i <= 3 || i == 7;
    if (p == PAGE_PLAYBACK) return i <= 3 || i >= 6;
    if (p == PAGE_PAIRING) return i == 1;
    if (p == PAGE_AUDIO) return i == 1;
    if (p == PAGE_APPEARANCE) return i == 2 || i == 3 || i == 5;
    if (p == PAGE_DIAG) return i == 5;
    return 0;
}

static void page_text(int p, int i, const ui_view_t *v, char *out, size_t cap) {
    const sendspin_t *ss = v->ss;
    s64 err = ss->clock_error_us;
    if (err < 0) err = 0;

    if (p == PAGE_ROOT) {
        static const char *items[6] = {
            "Server & connection", "Playback controls", "Pairing",
            "Audio & sync", "Appearance", "Diagnostics"
        };
        snprintf(out, cap, "%s", items[i]);
        return;
    }

    if (p == PAGE_SERVER) {
        switch (i) {
        case 0: snprintf(out, cap, "Server URL   %.58s", dash(v->url)); break;
        case 1: snprintf(out, cap, "Player name  %.58s", dash(v->player_name)); break;
        case 2: snprintf(out, cap, "Allow unpaired %s",
                         v->allow_unpaired ? "on" : "off"); break;
        case 3: snprintf(out, cap, "Auto reconnect %s",
                         v->auto_reconnect ? "on" : "off"); break;
        case 4: snprintf(out, cap, "Credential   %-8s  Paired %d",
                         ss->category, v->id->npairings); break;
        case 5: snprintf(out, cap, "Roles        %.58s", ss->roles); break;
        case 6: snprintf(out, cap, "IP address   %s", dash(v->ip)); break;
        default: snprintf(out, cap, "Reconnect now"); break;
        }
        return;
    }

    if (p == PAGE_PLAYBACK) {
        int playing = !strcmp(ss->playback_state, "playing");
        switch (i) {
        case 0:
            snprintf(out, cap, "Playback     %s%s",
                     playing ? "Pause" : "Play",
                     (ss->controller_supported &
                      SS_CTL_MASK(playing ? SS_CTL_PAUSE : SS_CTL_PLAY))
                        ? "" : " (unavailable)");
            break;
        case 1: snprintf(out, cap, "Stop         %s",
                         (ss->controller_supported & SS_CTL_MASK(SS_CTL_STOP))
                           ? "" : "(unavailable)"); break;
        case 2: snprintf(out, cap, "Previous     %s",
                         (ss->controller_supported & SS_CTL_MASK(SS_CTL_PREVIOUS))
                           ? "" : "(unavailable)"); break;
        case 3: snprintf(out, cap, "Next         %s",
                         (ss->controller_supported & SS_CTL_MASK(SS_CTL_NEXT))
                           ? "" : "(unavailable)"); break;
        case 4: snprintf(out, cap, "Seek         %s",
                         (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE))
                           ? "Left/Right 10 s" : "(unavailable)"); break;
        case 5: snprintf(out, cap, "Group volume %s",
                         (ss->controller_supported & SS_CTL_MASK(SS_CTL_VOLUME)) &&
                           ss->controller_volume >= 0
                           ? "Left/Right 5%" : "(unavailable)"); break;
        case 6: snprintf(out, cap, "Group mute   %s",
                         (ss->controller_supported & SS_CTL_MASK(SS_CTL_MUTE))
                           ? (ss->controller_muted ? "on" : "off")
                           : "(unavailable)"); break;
        case 7:
            if (ss->controller_supported &
                (SS_CTL_MASK(SS_CTL_REPEAT_OFF) | SS_CTL_MASK(SS_CTL_REPEAT_ONE) |
                 SS_CTL_MASK(SS_CTL_REPEAT_ALL))) {
                static const char *repeat[] = {"off", "one", "all"};
                snprintf(out, cap, "Repeat       %s   Left/Right",
                         repeat[ss->controller_repeat]);
            } else snprintf(out, cap, "Repeat       (unavailable)");
            break;
        case 8: snprintf(out, cap, "Shuffle      %s",
                         (ss->controller_supported &
                          (SS_CTL_MASK(SS_CTL_SHUFFLE) | SS_CTL_MASK(SS_CTL_UNSHUFFLE)))
                           ? (ss->controller_shuffle ? "on" : "off")
                           : "(unavailable)"); break;
        default: snprintf(out, cap, "Switch group %s",
                          (ss->controller_supported & SS_CTL_MASK(SS_CTL_SWITCH))
                            ? "" : "(unavailable)"); break;
        }
        return;
    }

    if (p == PAGE_PAIRING) {
        /* Six-digit dynamic code only: no long-token row. */
        switch (i) {
        case 0:
            snprintf(out, cap, "State        %s",
                     ss->pair.ui_window ? "window open" : "closed");
            break;
        case 1:
            snprintf(out, cap, "%s", ss->pair.ui_window
                     ? "Close the pairing window"
                     : "Open pairing window (6-digit code)");
            break;
        default:
            snprintf(out, cap, "Client ID    %s", v->id->client_id);
            break;
        }
        return;
    }

    if (p == PAGE_AUDIO) {
        switch (i) {
        case 0: snprintf(out, cap, "Volume       %d%%%s", ss->volume,
                         ss->muted ? "  (muted)" : ""); break;
        case 1: snprintf(out, cap, "Mute         %s", ss->muted ? "on" : "off"); break;
        case 2: snprintf(out, cap, "Output delay %d ms", ss->output_delay_ms); break;
        case 3: snprintf(out, cap, "Wii latency  %d.%03d ms",
                         v->latency_us / 1000, v->latency_us % 1000); break;
        case 4: snprintf(out, cap, "Buffer       %d ms (%lu kB)",
                         v->buffer_ms,
                         (unsigned long)(audio_bytes_for_ms(v->buffer_ms) / 1024)); break;
        default:
            snprintf(out, cap, "Clock        %s  err %lld.%02lld ms  drift %lld ppm",
                     ss->clock_synced ? "ok" : "..",
                     (long long)(err / 1000), (long long)((err % 1000) / 10),
                     (long long)ss->clock_drift_ppm);
            break;
        }
        return;
    }

    if (p == PAGE_APPEARANCE) {
        switch (i) {
        case 0: snprintf(out, cap, "UI mode      %s", ui_mode_name(ui_mode)); break;
        case 1: snprintf(out, cap, "Colour theme %s", ui_theme_name(theme)); break;
        case 2: snprintf(out, cap, "Spectrum     %s",
                         viz_color ? "colour" : "plain ASCII"); break;
        case 3: snprintf(out, cap, "Disc-slot LED %s", led_state()); break;
        case 4:
            if (v->screen_sleep_min == 0)
                snprintf(out, cap, "Screen sleep Never");
            else
                snprintf(out, cap, "Screen sleep %d minute%s",
                         v->screen_sleep_min,
                         v->screen_sleep_min == 1 ? "" : "s");
            break;
        default: snprintf(out, cap, "LED self-test (4 x 1 s on/off)"); break;
        }
        return;
    }

    /* PAGE_DIAG */
    switch (i) {
    case 0: snprintf(out, cap, "Audio  played %lu  late %lu",
                     (unsigned long)v->as->played_chunks,
                     (unsigned long)v->as->late_frames); break;
    case 1: snprintf(out, cap, "Gaps %lu  underrun %lu  DMA %lu",
                     (unsigned long)v->as->gap_frames,
                     (unsigned long)v->as->underrun_frames,
                     (unsigned long)v->as->dma_calls); break;
    case 2: snprintf(out, cap, "Viz    rx %lu  drop %lu  late %lu",
                     (unsigned long)v->vv->rx, (unsigned long)v->vv->dropped,
                     (unsigned long)v->vv->late); break;
    case 3: snprintf(out, cap, "Heap   %lu K  (low %lu K)",
                     (unsigned long)(v->heap_free / 1024),
                     (unsigned long)(v->heap_low / 1024)); break;
    case 4: snprintf(out, cap, "Net stack free %lu K",
                     (unsigned long)(v->stack_free / 1024)); break;
    default: snprintf(out, cap, "Write stats to log.txt"); break;
    }
}

static void draw_menu(const ui_view_t *v) {
    char text[200];
    int n = page_rows(page);
    int bot = box_bot;
    int content_last = bot - 3;
    int r_info1 = bot - 7, r_info2 = bot - 6, r_msg = bot - 4;
    int first = 5, spacing = 2, last;

    if (sel >= n) sel = n - 1;
    if (sel < 0) sel = 0;

    /* On a short console, pack the rows so they cannot reach the info block. */
    if (first + (n - 1) * 2 > r_info1 - 1) spacing = 1;
    last = first + (n - 1) * spacing;
    if (last > content_last) last = content_last;

    box_rule(1);
    box_row(2, ACC, "  WIISPIN // %s", page_title(page));
    box_rule(3);
    for (int r = 4; r <= content_last; r++) box_row(r, NULL, "%s", "");

    for (int i = 0; i < n; i++) {
        int r = first + i * spacing;
        if (r > content_last) break;
        page_text(page, i, v, text, sizeof text);
        if (i == sel) {
            box_row(r, ACC, "  > %s%s", text,
                    row_is_value(page, i) ? "   < >" : "");
        } else {
            box_row(r, TXT, "    %s", text);
        }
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
            if (v->msg[0]) box_row(r_msg, ACC, "  %.72s", v->msg);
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
            box_row(r_info2, MUT, "  Replace **** with the Music Assistant server IP.");
    } else if (page == PAGE_PLAYBACK) {
        if (r_info1 > last && r_info1 <= content_last)
            box_row(r_info1, MUT, "  Uses controller@v1 when active and supported.");
        if (r_info2 > last && r_info2 <= content_last)
            box_row(r_info2, MUT, "  Left/Right adjusts seek, group volume, mute, repeat, shuffle.");
    } else if (page == PAGE_APPEARANCE) {
        if (r_info1 > last && r_info1 <= content_last)
            box_row(r_info1, MUT, "  Themes: green, amber, blue, mono, cyan, purple, rose.");
        if (r_info2 > last && r_info2 <= content_last)
            box_row(r_info2, MUT, "  Sleep 0 = never; wakes on any Wiimote button.");
    } else if (page == PAGE_AUDIO) {
        if (r_info1 > last && r_info1 <= content_last)
            box_row(r_info1, MUT, "  Left/Right changes the highlighted value.");
        if (r_info2 > last && r_info2 <= content_last)
            box_row(r_info2, MUT, "  Buffer survives Wi-Fi drops; reconnect to apply.");
    } else if (page == PAGE_PAIRING) {
        if (r_info1 > last && r_info1 <= content_last)
            box_row(r_info1, MUT, "  In Music Assistant: Pair device, then pairing code.");
        if (r_info2 > last && r_info2 <= content_last)
            box_row(r_info2, MUT, "  Opening the window is the required local gesture.");
    }

    box_rule(bot - 2);
    if (page == PAGE_ROOT)
        box_row(bot - 1, MUT, "  Up/Down move   A select   B player   HOME menu");
    else
        box_row(bot - 1, MUT, "  Up/Down move   Left/Right adjust   A select   B back");
    box_rule(bot);
}

/* ---- pairing code, big digits ---- */
static const u8 DIGIT_ROWS[10][5] = {
    {0x0E,0x11,0x11,0x11,0x0E},  /* 0 */
    {0x04,0x0C,0x04,0x04,0x0E},  /* 1 */
    {0x0E,0x11,0x06,0x08,0x1F},  /* 2 */
    {0x0E,0x11,0x06,0x11,0x0E},  /* 3 */
    {0x02,0x06,0x0A,0x1F,0x02},  /* 4 */
    {0x1F,0x10,0x1E,0x01,0x1E},  /* 5 */
    {0x0E,0x10,0x1E,0x11,0x0E},  /* 6 */
    {0x1F,0x01,0x02,0x04,0x08},  /* 7 */
    {0x0E,0x11,0x0E,0x11,0x0E},  /* 8 */
    {0x0E,0x11,0x0F,0x01,0x0E}   /* 9 */
};

static void draw_code(const ui_view_t *v, const char *code) {
    int d[6];
    int bot = box_bot, inner = box_w - 2;
    int x0 = (inner - 38) / 2;
    if (x0 < 0) x0 = 0;
    d[0] = code[0] - '0'; d[1] = code[1] - '0'; d[2] = code[2] - '0';
    d[3] = code[4] - '0'; d[4] = code[5] - '0'; d[5] = code[6] - '0';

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

    if (bot - 11 > 10) box_row(bot - 11, TXT, "      Enter this code in Music Assistant");
    if (bot - 9  > 10) box_row(bot - 9,  MUT, "      Output is paused while the code is shown.");
    if (bot - 8  > 10) box_row(bot - 8,  MUT, "      The window stays open for five minutes.");
    if (v->msg[0] && bot - 6 > 10) box_row(bot - 6, ACC, "  %.72s", v->msg);

    box_rule(bot - 2);
    box_row(bot - 1, MUT, "  B cancels pairing   +/- volume   HOME menu");
    box_rule(bot);
}

static u32 gx_accent(void) {
    switch (theme) {
    case UI_THEME_AMBER: return 0xFFC36AFF;
    case UI_THEME_BLUE:  return 0x78A9FFFF;
    case UI_THEME_MONO:  return 0xFFFFFFFF;
    case UI_THEME_CYAN:  return 0x55E5FFFF;
    case UI_THEME_PURPLE: return 0xC29BFFFF;
    case UI_THEME_ROSE: return 0xFF82A7FF;
    default:             return 0x71F2A5FF;
    }
}

static void gx_round_rect(int x, int y, int width, int height, int radius,
                          u32 color) {
    if (width <= 0 || height <= 0) return;
    if (radius < 0) radius = 0;
    if (radius > width / 2) radius = width / 2;
    if (radius > height / 2) radius = height / 2;
    for (int row = 0; row < height; row++) {
        int dy = 0;
        if (row < radius) dy = radius - row;
        else if (row >= height - radius) dy = row - (height - radius - 1);
        int dx = 0;
        while (dx < radius && (dx + 1) * (dx + 1) + dy * dy <= radius * radius)
            dx++;
        int inset = radius - dx;
        ui_gx_fill(x + inset, y + row, width - inset * 2, 1, color);
    }
}

static void gx_glass_panel(int x, int y, int width, int height, int radius) {
    gx_round_rect(x, y, width, height, radius, 0xDCEBFA36);
    gx_round_rect(x + 2, y + 2, width - 4, height - 4, radius - 2,
                  0x071018A8);
    gx_round_rect(x + 20, y + 3, width - 40, 1, 1, 0xFFFFFF48);
}

static void gx_text_limited(int x, int y, int size, u32 color,
                            const char *text, int max_width) {
    char line[160];
    size_t n;
    if (!text) return;
    snprintf(line, sizeof line, "%s", text);
    n = strlen(line);
    while (n && ui_gx_text_width(size, line) > max_width) {
        line[--n] = 0;
    }
    ui_gx_text(x, y, size, color, line);
}

static void draw_transport_icon(int command, int cx, int cy, u32 color) {
    if (command == SS_CTL_PAUSE) {
        ui_gx_fill(cx - 7, cy - 8, 4, 16, color);
        ui_gx_fill(cx + 3, cy - 8, 4, 16, color);
        return;
    }
    if (command == SS_CTL_PLAY) {
        for (int dy = -7; dy <= 7; dy++) {
            int abs_dy = dy < 0 ? -dy : dy;
            int width = 15 - 2 * abs_dy;
            ui_gx_fill(cx - 7, cy + dy, width, 1, color);
        }
        return;
    }

    int previous = command == SS_CTL_PREVIOUS;
    for (int dy = -7; dy <= 7; dy++) {
        int abs_dy = dy < 0 ? -dy : dy;
        int width = 15 - 2 * abs_dy;
        if (previous)
            ui_gx_fill(cx + 6 - width + 1, cy + dy, width, 1, color);
        else
            ui_gx_fill(cx - 7, cy + dy, width, 1, color);
    }
    ui_gx_fill(previous ? cx + 9 : cx - 10, cy - 8, 2, 16, color);
}

static void draw_player_gx(const ui_view_t *v) {
    const sendspin_t *ss = v->ss;
    u32 accent = gx_accent();
    char line[160], pos[80];
    int title_y = 140;
    s64 position = sendspin_position_ms(ss);
    s64 duration = ss->meta_cur.duration_ms;
    if (seek_drag_active) position = seek_preview_ms;

    ui_gx_begin(theme);
    gx_glass_panel(12, 12, 616, 456, 26);
    ui_gx_text(36, 31, 24, accent, "WIISPIN");
    ui_gx_text(174, 36, 16, 0xC8D1DAFF, WIISPIN_VERSION);
    gx_text_limited(310, 37, 15, 0xD6DEE5FF,
                    ss->server_name, 275);

    ui_gx_text(38, 98, 16, accent, "NOW PLAYING");
    if (ss->meta_cur.valid) {
        gx_text_limited(38, title_y, 28, 0xFFFFFFFF,
                        ss->meta_cur.title, 550);
        gx_text_limited(40, 185, 21, 0xE2E8EEFF,
                        ss->meta_cur.artist, 540);
        gx_text_limited(40, 214, 17, 0xB8C6D0FF,
                        ss->meta_cur.album, 540);
    } else {
        ui_gx_text(38, title_y, 28, 0xE2E8EEFF, "NOTHING PLAYING");
    }

    if (position >= 0) {
        fmt_time(position, pos, sizeof pos);
        if (duration > 0) {
            char duration_text[16];
            fmt_time(duration, duration_text, sizeof duration_text);
            snprintf(line, sizeof line, "%s   /   %s", pos, duration_text);
            ui_gx_text(40, 247, 16, 0xB8C6D0FF, line);
        } else {
            snprintf(line, sizeof line, "%s   /   LIVE", pos);
            ui_gx_text(40, 247, 16, 0xB8C6D0FF, line);
        }
        int f = 0;
        if (duration > 0) {
            f = (int)(position * 540 / duration);
            if (f < 0) f = 0;
            if (f > 540) f = 540;
        }
        gx_round_rect(40, 278, 540, 10, 5, 0x8295A780);
        if (f) gx_round_rect(40, 278, f, 10, 5, accent);
        if (duration > 0) ui_gx_circle(40 + f, 283, 7, 0xF5FAFFFF);
    }

    int play_command = !strcmp(ss->playback_state, "playing")
        ? SS_CTL_PAUSE : SS_CTL_PLAY;
    int controls[3] = {SS_CTL_PREVIOUS, play_command, SS_CTL_NEXT};
    for (int i = 0; i < 3; i++) {
        int cx = 220 + i * 100;
        int cy = DASH_CONTROLS_Y + 18;
        int hovered = v->pointer_valid && v->pointer_x >= cx - 27 &&
            v->pointer_x < cx + 27 && v->pointer_y >= cy - 25 &&
            v->pointer_y < cy + 25;
        int focused = dash_focus == i;
        int enabled = (ss->controller_supported & SS_CTL_MASK(controls[i])) != 0;
        u32 fill = hovered ? (enabled ? 0x315A47C8 : 0x30343AB0)
                           : (enabled ? 0x101923B8 : 0x10192380);
        u32 icon = enabled ? 0xFFFFFFFF : 0x909090FF;
        gx_round_rect(cx - 29, cy - 27, 58, 54, 19,
                      focused ? accent : 0xDCEBFA50);
        gx_round_rect(cx - 27, cy - 25, 54, 50, 17, fill);
        draw_transport_icon(controls[i], cx, cy, icon);
    }
    int menu_hovered = v->pointer_valid &&
        v->pointer_x >= DASH_MENU_X && v->pointer_x < DASH_MENU_X + 68 &&
        v->pointer_y >= DASH_MENU_Y && v->pointer_y < DASH_MENU_Y + 30;
    gx_round_rect(DASH_MENU_X, DASH_MENU_Y, 72, 34, 11,
                  (menu_hovered || dash_focus == 3) ? 0x315A47D8 : 0xDCEBFA44);
    gx_round_rect(DASH_MENU_X + 2, DASH_MENU_Y + 2, 68, 30, 9,
                  (menu_hovered || dash_focus == 3) ? 0x315A47B0 : 0x101923A8);
    ui_gx_text(DASH_MENU_X + 9, DASH_MENU_Y + 8, 14, 0xFFFFFFFF, "MENU");

    snprintf(line, sizeof line, "GROUP  %.32s", dash(ss->group_name));
    ui_gx_text(38, 338, 16, 0xE2E8EEFF, line);
    snprintf(line, sizeof line, "%s   %d%% %s   DELAY %d MS",
             ss->playback_state, ss->volume, ss->muted ? "MUTED" : "",
             ss->output_delay_ms);
    gx_text_limited(320, 338, 15, 0xB8C6D0FF, line, 280);
    if (v->vv->active && !v->pair_hold) {
        int count = v->vv->n_bins;
        if (count > VIZ_DEF_BINS) count = VIZ_DEF_BINS;
        ui_gx_text(38, 369, 13, 0xA9B6C2FF, "SPECTRUM");
        for (int i = 0; i < count; i++) {
            int height = (v->vv->bins[i] * 38 + 32767) / 65535;
            int x = 132 + i * 18;
            if (height < 2) height = 2;
            if (height > 38) height = 38;
            ui_gx_fill(x, 405 - height, 12, height, accent);
        }
    } else {
        gx_text_limited(38, 372, 15, 0xA9B6C2FF,
                        ss->status, 550);
    }

    if (v->msg && v->msg[0])
        gx_text_limited(34, 440, 13, accent, v->msg, 570);
    else
        ui_gx_text(34, 440, 13, 0xD1D8DFFF,
                   "POINT + HOLD A SEEK  ARROWS MOVE  A SELECT  UP MENU  B SETUP");
    if (v->pointer_valid) draw_pointer_gx(v->pointer_x, v->pointer_y);
    ui_gx_end();
}

static void draw_menu_gx(const ui_view_t *v) {
    char text[200];
    int n = page_rows(page);
    int first_y = 95, row_height = 30;
    u32 accent = gx_accent();
    if (sel >= n) sel = n - 1;
    if (sel < 0) sel = 0;

    ui_gx_begin(theme);
    gx_glass_panel(12, 12, 616, 456, 26);
    ui_gx_text(24, 28, 20, accent, "WIISPIN  //  SETUP");
    gx_text_limited(24, 56, 24, 0xFFFFFFFF, page_title(page), 590);
    int back_hovered = v->pointer_valid &&
        v->pointer_x >= DASH_MENU_X && v->pointer_x < DASH_MENU_X + 68 &&
        v->pointer_y >= DASH_MENU_Y && v->pointer_y < DASH_MENU_Y + 30;
    gx_round_rect(DASH_MENU_X, DASH_MENU_Y, 72, 34, 11,
                  back_hovered ? 0x315A47D8 : 0xDCEBFA44);
    gx_round_rect(DASH_MENU_X + 2, DASH_MENU_Y + 2, 68, 30, 9,
                  back_hovered ? 0x315A47B0 : 0x101923A8);
    ui_gx_text(DASH_MENU_X + 8, DASH_MENU_Y + 8, 14, 0xFFFFFFFF,
               page == PAGE_ROOT ? "CLOSE" : "BACK");

    for (int i = 0; i < n; i++) {
        int y = first_y + i * row_height;
        page_text(page, i, v, text, sizeof text);
        int hovered = v->pointer_valid && v->pointer_x >= 18 &&
                      v->pointer_x < 622 && v->pointer_y >= y - 4 &&
                      v->pointer_y < y + 25;
        if (i == sel || hovered) {
            gx_round_rect(18, y - 4, 604, 29, 10,
                          hovered ? 0xDCEBFA58 : 0xDCEBFA30);
            gx_round_rect(20, y - 2, 600, 25, 8,
                          hovered ? 0x315A47B8 : 0x315A4778);
            gx_round_rect(25, y + 3, 3, 15, 2, accent);
            gx_text_limited(36, y, 20, 0xFFFFFFFF, text, 565);
        } else {
            gx_text_limited(36, y, 20, 0xC6D0DAFF, text, 565);
        }
    }

    if (v->msg && v->msg[0])
        gx_text_limited(24, 414, 16, accent, v->msg, 590);
    else if (page == PAGE_SERVER)
        ui_gx_text(24, 414, 14, 0xA9B6C2FF,
                   "DEFAULT URL: ws://****:8927/sendspin  (replace **** with server IP)");
    else if (page == PAGE_PLAYBACK)
        ui_gx_text(24, 414, 15, 0xA9B6C2FF, "LEFT/RIGHT ADJUSTS THE SELECTED CONTROL");
    else
        ui_gx_text(24, 414, 15, 0xA9B6C2FF, "POINT + A SELECT    LEFT/RIGHT ADJUST");
    ui_gx_text(24, 440, 15, 0xD1D8DFFF, "B BACK    HOME MENU");
    if (v->pointer_valid) draw_pointer_gx(v->pointer_x, v->pointer_y);
    ui_gx_end();
}

static void draw_code_gx(const ui_view_t *v, const char *code) {
    int width = ui_gx_text_width(54, code);
    int x = (640 - width) / 2;
    u32 accent = gx_accent();
    ui_gx_begin(theme);
    gx_glass_panel(30, 66, 580, 350, 24);
    ui_gx_text(56, 90, 24, accent, "PAIRING CODE");
    ui_gx_text(x, 166, 60, 0xFFFFFFFF, code);
    ui_gx_text(56, 274, 19, 0xD1D8DFFF, "ENTER THIS CODE IN MUSIC ASSISTANT");
    ui_gx_text(56, 308, 17, 0xA9B6C2FF, "OUTPUT IS PAUSED WHILE THE WINDOW IS OPEN");
    if (v->msg && v->msg[0])
        gx_text_limited(56, 354, 18, accent, v->msg, 520);
    ui_gx_text(56, 384, 16, 0xD1D8DFFF, "B CANCELS PAIRING    +/- VOLUME    HOME MENU");
    ui_gx_end();
}

static void draw_editor_gx(const char *title, const char *value,
                           size_t cursor, int key_x, int key_y, int uppercase,
                           int pointer_valid, int pointer_x, int pointer_y,
                           int confirm_exit) {
    u32 accent = gx_accent();
    size_t start = cursor, end;
    char visible[256], prefix[256];
    int cursor_x;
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
    gx_glass_panel(12, 12, 616, 456, 26);
    ui_gx_text(24, 28, 24, accent, title);
    ui_gx_text(24, 70, 19, 0xFFFFFFFF, visible);
    ui_gx_fill(cursor_x, 70, 2, 22, accent);
    ui_gx_text(24, 108, 16, 0xA9B6C2FF,
               "POINT + A TYPE   ARROWS MOVE   +/- CURSOR   HOME SAVE/DISCARD");
    ui_gx_text(38, 134, 12, 0xA9B6C2FF, "LETTERS / SYMBOLS");
    ui_gx_text(394, 134, 12, 0xA9B6C2FF, "NUMPAD");
    ui_gx_fill(388, 150, 2, 255, 0x536170FF);
    for (int y = 0; y < 7; y++) {
        for (int x = 0; x < 8; x++) {
            int cell_x = 38 + x * 71;
            int cell_y = 152 + y * 36;
            int hovered = pointer_valid && pointer_x >= cell_x &&
                pointer_x < cell_x + 65 && pointer_y >= cell_y &&
                pointer_y < cell_y + 29;
            char label[16];
            snprintf(label, sizeof label, "%s", text_keys[y][x]);
            if (uppercase && strlen(label) == 1 &&
                label[0] >= 'a' && label[0] <= 'z')
                label[0] = (char)(label[0] - 'a' + 'A');
            if ((x == key_x && y == key_y) || hovered) {
                gx_round_rect(cell_x, cell_y, 65, 29, 8,
                              hovered ? 0xDCEBFA58 : 0xDCEBFA36);
                gx_round_rect(cell_x + 1, cell_y + 1, 63, 27, 7,
                              hovered ? 0x315A47C8 : 0x315A4798);
            } else {
                gx_round_rect(cell_x, cell_y, 65, 29, 8, 0x202B36C8);
            }
            gx_text_limited(cell_x + 6, cell_y + 6, 15,
                            ((x == key_x && y == key_y) || hovered)
                                ? 0xFFFFFFFF : 0xC6D0DAFF,
                            label, 54);
        }
    }
    if (confirm_exit) {
        ui_gx_fill(132, 180, 376, 132, 0x000000F0);
        ui_gx_text(164, 202, 20, 0xFFFFFFFF, "SAVE CHANGES?");
        int save_hover = pointer_valid && pointer_x >= 160 &&
            pointer_x < 300 && pointer_y >= 254 && pointer_y < 296;
        int discard_hover = pointer_valid && pointer_x >= 340 &&
            pointer_x < 480 && pointer_y >= 254 && pointer_y < 296;
        ui_gx_fill(160, 254, 140, 42,
                   save_hover ? 0x46845FFF : 0x315A47FF);
        ui_gx_fill(340, 254, 140, 42,
                   discard_hover ? 0xB34A4AFF : 0x8B3030FF);
        ui_gx_text(194, 266, 16, 0xFFFFFFFF, "SAVE");
        ui_gx_text(369, 266, 16, 0xFFFFFFFF, "DISCARD");
        ui_gx_text(164, 306, 13, 0xD1D8DFFF, "A SAVE   B DISCARD   HOME RETURN");
    }
    if (pointer_valid) draw_pointer_gx(pointer_x, pointer_y);
    ui_gx_end();
}

static void draw_editor_exit_retro(void) {
    box_rule(15);
    box_row(16, ACC, "  SAVE CHANGES?");
    box_row(18, TXT, "  A = save and exit   B = discard and exit");
    box_row(19, MUT, "  HOME = return to editing");
    box_rule(20);
}

static void draw_home_menu_gx(const ui_view_t *v) {
    ui_gx_begin(theme);
    ui_gx_fill(110, 178, 420, 150, 0x000000E0);
    ui_gx_text(152, 202, 25, 0xFFFFFFFF, "EXIT TO WII MENU?");
    int resume_hover = v->pointer_valid && v->pointer_x >= 175 &&
        v->pointer_x < 315 && v->pointer_y >= 270 && v->pointer_y < 330;
    int exit_hover = v->pointer_valid && v->pointer_x >= 325 &&
        v->pointer_x < 465 && v->pointer_y >= 270 && v->pointer_y < 330;
    ui_gx_fill(175, 270, 140, 50, resume_hover ? 0x315A47FF : 0x202020FF);
    ui_gx_fill(325, 270, 140, 50, exit_hover ? 0x8B3030FF : 0x402020FF);
    ui_gx_text(200, 286, 18, 0xFFFFFFFF, "RESUME");
    ui_gx_text(350, 286, 18, 0xFFFFFFFF, "EXIT");
    if (v->pointer_valid) draw_pointer_gx(v->pointer_x, v->pointer_y);
    ui_gx_end();
}

static void draw_home_menu_retro(void) {
    ui_clear();
    box_rule(8);
    box_row(10, ACC, "  EXIT TO WII MENU?");
    box_rule(12);
    box_row(15, TXT, "  A = exit to Wii Menu");
    box_row(17, TXT, "  B = resume playback");
    box_rule(19);
}

void ui_draw(const ui_view_t *v) {
    char code[8];
    pairing_format_code(v->ss->pair.code_packed, code);
    if (home_menu) {
        if (ui_mode_is_modern()) draw_home_menu_gx(v);
        else draw_home_menu_retro();
        return;
    }
    if (ui_mode_is_modern()) {
        if (code[0]) draw_code_gx(v, code);
        else if (menu_open) draw_menu_gx(v);
        else draw_player_gx(v);
        return;
    }
    if (code[0]) { draw_code(v, code); return; }
    if (menu_open) draw_menu(v);
    else draw_player(v);
}

void ui_draw_live(const viz_view_t *v, u32 code_packed) {
    if (ui_mode_is_modern()) return;
    if (menu_open || home_menu || (code_packed & (1u << 24))) return;
    if (!v->active) return;
    draw_spectrum(v);
    draw_level(v);
}

/* ---- input ---- */
static u32 activate_dash_control(int control, const sendspin_t *ss) {
    int command;
    if (control == 0) command = SS_CTL_PREVIOUS;
    else if (control == 1)
        command = !strcmp(ss->playback_state, "playing")
            ? SS_CTL_PAUSE : SS_CTL_PLAY;
    else command = SS_CTL_NEXT;

    if (ss->controller_supported & SS_CTL_MASK(command)) {
        pending_controller_command = command;
        pending_controller_arg = 0;
        return UI_CONTROLLER | UI_DIRTY;
    }
    return UI_DIRTY;
}

static int seek_supported(const sendspin_t *ss) {
    return (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK)) ||
           (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE));
}

static s64 seek_target_from_pointer(int pointer_x, const sendspin_t *ss) {
    int x = pointer_x;
    s64 duration = ss->meta_cur.duration_ms;
    if (duration <= 0) return 0;
    if (x < 40) x = 40;
    if (x > 580) x = 580;
    s64 target = (s64)(x - 40) * duration / 540;
    if ((ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK)) &&
        ss->controller_seek_max_ms >= 0 &&
        target > ss->controller_seek_max_ms)
        target = ss->controller_seek_max_ms;
    return target;
}

static u32 activate_seek(const sendspin_t *ss) {
    s64 target = seek_preview_ms;
    if (target < 0) target = 0;
    if (target > ss->meta_cur.duration_ms) target = ss->meta_cur.duration_ms;
    if (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK)) {
        if (ss->controller_seek_max_ms >= 0 &&
            target > ss->controller_seek_max_ms)
            target = ss->controller_seek_max_ms;
        pending_controller_command = SS_CTL_SEEK;
        pending_controller_arg = (int)target;
    } else if (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE)) {
        s64 current = sendspin_position_ms(ss);
        if (current < 0) return UI_DIRTY;
        pending_controller_command = SS_CTL_SEEK_RELATIVE;
        pending_controller_arg = (int)(target - current);
    } else {
        return UI_DIRTY;
    }
    return UI_CONTROLLER | UI_DIRTY;
}

u32 ui_input(u32 down, u32 held, u32 code_packed, const sendspin_t *ss,
             int pointer_valid, int pointer_x, int pointer_y) {
    u32 a = UI_NONE;
    if (!down && !menu_open && !home_menu && !seek_drag_active) return a;
    if (home_menu) {
        if (ui_mode_is_modern() && pointer_valid && (down & WPAD_BUTTON_A)) {
            if (pointer_y >= 270 && pointer_y < 330 &&
                pointer_x >= 175 && pointer_x < 315) {
                home_menu = 0;
                return UI_HOME_CANCEL | UI_DIRTY;
            }
            if (pointer_y >= 270 && pointer_y < 330 &&
                pointer_x >= 325 && pointer_x < 465) {
                home_menu = 0;
                return UI_EXIT | UI_DIRTY;
            }
            return UI_NONE;
        }
        if (down & WPAD_BUTTON_A) {
            home_menu = 0;
            return UI_EXIT | UI_DIRTY;
        }
        if (down & (WPAD_BUTTON_B | WPAD_BUTTON_HOME)) {
            home_menu = 0;
            return UI_HOME_CANCEL | UI_DIRTY;
        }
        return UI_NONE;
    }
    if (down & WPAD_BUTTON_HOME) {
        seek_drag_active = 0;
        home_menu = 1;
        return UI_HOME_OPEN | UI_DIRTY;
    }
    if (down & WPAD_BUTTON_PLUS)  a |= UI_VOL_UP;
    if (down & WPAD_BUTTON_MINUS) a |= UI_VOL_DOWN;
    if (down & WPAD_BUTTON_1)     a |= UI_MUTE;

    /* A live code owns the screen: only cancel is meaningful. */
    if (code_packed & (1u << 24)) {
        seek_drag_active = 0;
        if (down & (WPAD_BUTTON_A | WPAD_BUTTON_B)) a |= UI_PAIR_TOGGLE | UI_DIRTY;
        return a;
    }

    if (!menu_open) {
        if (ui_mode_is_modern() && seek_drag_active) {
            if ((held & WPAD_BUTTON_A) && pointer_valid) {
                seek_preview_ms = seek_target_from_pointer(
                    pointer_x, ss);
                return UI_DIRTY;
            }
            if (held & WPAD_BUTTON_A) return UI_NONE;
            seek_drag_active = 0;
            return activate_seek(ss);
        }
        if (ui_mode_is_modern() && (down & WPAD_BUTTON_A) && pointer_valid &&
            ss->meta_cur.valid && ss->meta_cur.has_progress &&
            ss->meta_cur.duration_ms > 0 &&
            seek_supported(ss) && pointer_x >= 34 && pointer_x <= 586 &&
            pointer_y >= 263 && pointer_y <= 303) {
            seek_preview_ms = seek_target_from_pointer(
                pointer_x, ss);
            seek_drag_active = 1;
            return UI_DIRTY;
        }
        if (ui_mode_is_modern() && (down & WPAD_BUTTON_A) && pointer_valid &&
            pointer_x >= DASH_MENU_X && pointer_x < DASH_MENU_X + 68 &&
            pointer_y >= DASH_MENU_Y && pointer_y < DASH_MENU_Y + 30) {
            menu_open = 1;
            page = PAGE_ROOT;
            sel = 0;
            dash_focus = 3;
            return UI_DIRTY;
        }
        int dy = pointer_y - (DASH_CONTROLS_Y + 18);
        int control = -1;
        if (ui_mode_is_modern() && (down & WPAD_BUTTON_A) && pointer_valid) {
            for (int i = 0; i < 3; i++) {
                int dx = pointer_x - (220 + i * 100);
                if (dx * dx + dy * dy <= 24 * 24) {
                    control = i;
                    break;
                }
            }
        }
        if (control >= 0) {
            dash_focus = control;
            return activate_dash_control(control, ss);
        }
        if (ui_mode_is_modern()) {
            if (down & WPAD_BUTTON_UP) {
                dash_focus = 3;
                return a | UI_DIRTY;
            }
            if (down & WPAD_BUTTON_DOWN) {
                if (dash_focus == 3) dash_focus = 1;
                return a | UI_DIRTY;
            }
            if (down & WPAD_BUTTON_LEFT) {
                if (dash_focus < 3 && dash_focus > 0) {
                    dash_focus--;
                    return a | UI_DIRTY;
                }
            }
            if (down & WPAD_BUTTON_RIGHT) {
                if (dash_focus < 2) {
                    dash_focus++;
                    return a | UI_DIRTY;
                }
            }
            if (down & WPAD_BUTTON_A) {
                if (dash_focus == 3) {
                    menu_open = 1;
                    page = PAGE_ROOT;
                    sel = 0;
                    return a | UI_DIRTY;
                }
                return a | activate_dash_control(dash_focus, ss);
            }
        }
        if (down & WPAD_BUTTON_B) {
            menu_open = 1; page = PAGE_ROOT; sel = 0;
            dash_focus = 3;
            a |= UI_DIRTY;
        }
        return a;
    }

    int n = page_rows(page);
    if (ui_mode_is_modern() && pointer_valid &&
        pointer_x >= 18 && pointer_x < 622) {
        if ((down & WPAD_BUTTON_A) && pointer_x >= DASH_MENU_X &&
            pointer_x < DASH_MENU_X + 68 && pointer_y >= DASH_MENU_Y &&
            pointer_y < DASH_MENU_Y + 30) {
            if (page == PAGE_ROOT) {
                menu_open = 0;
                dash_focus = 3;
            }
            else { page = PAGE_ROOT; sel = 0; }
            return a | UI_DIRTY;
        }
        int row = (pointer_y - 91) / 30;
        if (pointer_y >= 91 && row >= 0 && row < n) {
            if (sel != row) {
                sel = row;
                a |= UI_DIRTY;
            }
            if (down & WPAD_BUTTON_A) {
                if (page == PAGE_ROOT) {
                    page = PAGE_SERVER + sel;
                    sel = 0;
                    return a | UI_DIRTY;
                }
                if (row_is_action(page, sel))
                    down = WPAD_BUTTON_A;
                else
                    down &= ~WPAD_BUTTON_A;
            }
        }
    }
    if (down & WPAD_BUTTON_UP)   { sel = (sel + n - 1) % n; a |= UI_DIRTY; }
    if (down & WPAD_BUTTON_DOWN) { sel = (sel + 1) % n;     a |= UI_DIRTY; }

    if (down & WPAD_BUTTON_B) {
        if (page == PAGE_ROOT) menu_open = 0;
        else { page = PAGE_ROOT; sel = 0; }
        a |= UI_DIRTY;
        return a;
    }

    if (down & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) {
        int right = (down & WPAD_BUTTON_RIGHT) != 0;
        if (row_is_value(page, sel)) {
            if (page == PAGE_AUDIO) {
                if (sel == 0) a |= right ? UI_VOL_UP : UI_VOL_DOWN;
                else if (sel == 2) a |= right ? UI_DELAY_UP : UI_DELAY_DOWN;
                else if (sel == 3) a |= right ? UI_LAT_UP : UI_LAT_DOWN;
                else a |= right ? UI_BUF_UP : UI_BUF_DOWN;
            } else if (page == PAGE_PLAYBACK) {
                int command = 0, argument = 0;
                int dir = right ? 1 : -1;
                if (sel == 4 &&
                    (ss->controller_supported & SS_CTL_MASK(SS_CTL_SEEK_RELATIVE))) {
                    command = SS_CTL_SEEK_RELATIVE;
                    argument = dir * 10000;
                } else if (sel == 5 &&
                           (ss->controller_supported & SS_CTL_MASK(SS_CTL_VOLUME)) &&
                           ss->controller_volume >= 0) {
                    command = SS_CTL_VOLUME;
                    argument = ss->controller_volume + dir * 5;
                    if (argument < 0) argument = 0;
                    if (argument > 100) argument = 100;
                    if (argument == ss->controller_volume) command = 0;
                }
                if (command) {
                    pending_controller_command = command;
                    pending_controller_arg = argument;
                    a |= UI_CONTROLLER;
                }
            } else if (page == PAGE_APPEARANCE) {
                if (sel == 0) a |= right ? UI_MODE_NEXT : UI_MODE_PREV;
                else if (sel == 1) a |= right ? UI_THEME_NEXT : UI_THEME_PREV;
                else a |= right ? UI_SLEEP_UP : UI_SLEEP_DOWN;
            }
            a |= UI_DIRTY;
        }
        return a;
    }

    if (down & WPAD_BUTTON_A) {
        a |= UI_DIRTY;
        if (page == PAGE_ROOT) {
            page = PAGE_SERVER + sel;
            sel = 0;
            if (page >= PAGE_COUNT) page = PAGE_SERVER;
            return a;
        }
        if (!row_is_action(page, sel)) return a;
        if (page == PAGE_SERVER && sel == 0) a |= UI_EDIT_URL;
        else if (page == PAGE_SERVER && sel == 1) a |= UI_EDIT_NAME;
        else if (page == PAGE_SERVER && sel == 2) a |= UI_TOGGLE_UNPAIRED;
        else if (page == PAGE_SERVER && sel == 3) a |= UI_TOGGLE_RECONNECT;
        else if (page == PAGE_SERVER && sel == 7) a |= UI_RECONNECT;
        else if (page == PAGE_PLAYBACK) {
            int command = 0;
            if (sel == 0)
                command = !strcmp(ss->playback_state, "playing")
                    ? SS_CTL_PAUSE : SS_CTL_PLAY;
            else if (sel == 1) command = SS_CTL_STOP;
            else if (sel == 2) command = SS_CTL_PREVIOUS;
            else if (sel == 3) command = SS_CTL_NEXT;
            else if (sel == 9) command = SS_CTL_SWITCH;
            else if (sel == 6 &&
                     (ss->controller_supported & SS_CTL_MASK(SS_CTL_MUTE))) {
                command = SS_CTL_MUTE;
                pending_controller_arg = !ss->controller_muted;
            } else if (sel == 7) {
                int states[3] = {SS_CTL_REPEAT_OFF, SS_CTL_REPEAT_ONE,
                                 SS_CTL_REPEAT_ALL};
                for (int step = 1; step <= 3 && !command; step++) {
                    int state = (ss->controller_repeat + step) % 3;
                    if (ss->controller_supported & SS_CTL_MASK(states[state]))
                        command = states[state];
                }
            } else if (sel == 8) {
                command = ss->controller_shuffle ? SS_CTL_UNSHUFFLE
                                                  : SS_CTL_SHUFFLE;
            }
            if (command &&
                (ss->controller_supported & SS_CTL_MASK(command))) {
                pending_controller_command = command;
                if (sel < 6 || sel > 8) pending_controller_arg = 0;
                a |= UI_CONTROLLER;
            }
        }
        else if (page == PAGE_PAIRING) a |= UI_PAIR_TOGGLE;
        else if (page == PAGE_AUDIO)   a |= UI_MUTE;
        else if (page == PAGE_APPEARANCE && sel == 2) a |= UI_VIZ_TOGGLE;
        else if (page == PAGE_APPEARANCE && sel == 3) a |= UI_LED_TOGGLE;
        else if (page == PAGE_APPEARANCE && sel == 5) a |= UI_LED_TEST;
        else if (page == PAGE_DIAG)    a |= UI_STATS;
    }
    return a;
}

int ui_controller_take(int *command, int *argument) {
    if (!pending_controller_command || !command || !argument) return 0;
    *command = pending_controller_command;
    *argument = pending_controller_arg;
    pending_controller_command = 0;
    pending_controller_arg = 0;
    return 1;
}

int ui_edit_text(const char *title, char *value, size_t cap, int sleep_minutes) {
    char edit[256];
    int key_x = 0, key_y = 0;
    size_t cursor;
    int pointer_valid = 0, pointer_x = 0, pointer_y = 0;
    int uppercase = 0;
    int redraw = 1, confirm_exit = 0;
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
                draw_editor_gx(title ? title : "EDIT TEXT", edit,
                               cursor, key_x, key_y, uppercase,
                               pointer_valid, pointer_x, pointer_y,
                               confirm_exit);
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
                box_row(5, TXT, "  Value: %s|%.58s", before,
                        edit + cursor);
                box_row(6, MUT, "  Arrows move   +/- cursor   A types   B deletes   HOME save/discard");
                for (int y = 0; y < 7; y++) {
                    char line[160];
                    size_t used = 0;
                    line[0] = 0;
                    for (int x = 0; x < 8; x++) {
                        char label[16], cell[24];
                        snprintf(label, sizeof label, "%s", text_keys[y][x]);
                        if (uppercase && strlen(label) == 1 &&
                            label[0] >= 'a' && label[0] <= 'z')
                            label[0] = (char)(label[0] - 'a' + 'A');
                        snprintf(cell, sizeof cell, "%s[%-5.5s]",
                                 x ? " " : "  ", label);
                        size_t n = strlen(cell);
                        if (used + n >= sizeof line) break;
                        memcpy(line + used, cell, n + 1);
                        used += n;
                    }
                    box_row(8 + y, NULL, "%s", line);
                    if (y == key_y) {
                        char selected[24], label[16];
                        snprintf(label, sizeof label, "%s", text_keys[y][key_x]);
                        if (uppercase && strlen(label) == 1 &&
                            label[0] >= 'a' && label[0] <= 'z')
                            label[0] = (char)(label[0] - 'a' + 'A');
                        snprintf(selected, sizeof selected, "[%s]", label);
                        put(8 + y, 4 + key_x * 8, ACC, selected);
                    }
                }
                box_rule(box_bot - 2);
                box_row(box_bot - 1, MUT, "  Arrows move around keys; +/- moves the text cursor.");
                box_rule(box_bot);
            }
            if (confirm_exit && !ui_mode_is_modern())
                draw_editor_exit_retro();
            redraw = 0;
        }

        VIDEO_WaitVSync();
        WPAD_ScanPads();
        u32 down = WPAD_ButtonsDown(0);
        WPADData *wpad = WPAD_Data(0);
        pointer_x = wpad ? wpad->ir.x : 0;
        pointer_y = wpad ? wpad->ir.y : 0;
        pointer_valid = ui_mode_is_modern() && wpad && wpad->ir.valid &&
                        pointer_x >= 0 && pointer_x < 640 &&
                        pointer_y >= 0 && pointer_y < 480;
        if (pointer_valid != last_pointer_valid ||
            (pointer_valid && (pointer_x != last_pointer_x ||
                               pointer_y != last_pointer_y)))
            redraw = 1;
        last_pointer_valid = pointer_valid;
        last_pointer_x = pointer_x;
        last_pointer_y = pointer_y;
        if (pointer_valid && !confirm_exit) {
            int px = pointer_x - 38;
            int py = pointer_y - 152;
            int cell_x = px / 71, cell_y = py / 36;
            int in_cell = px >= 0 && py >= 0 && cell_x < 8 && cell_y < 7 &&
                          px % 71 < 65 && py % 36 < 29;
            if ((down & WPAD_BUTTON_A) && in_cell) {
                key_x = cell_x;
                key_y = cell_y;
            } else if ((down & WPAD_BUTTON_A) && pointer_y >= 60 &&
                pointer_y < 100 && pointer_x >= 24 && pointer_x < 614) {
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
                   now_us() - last_activity_us >=
                     (s64)sleep_minutes * 60000000) {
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
            if (down & WPAD_BUTTON_HOME) {
                confirm_exit = 0;
            } else if (down & WPAD_BUTTON_A) {
                if (!pointer_valid) {
                    snprintf(value, cap, "%s", edit);
                    return 1;
                }
                if (pointer_y >= 254 && pointer_y < 296 &&
                    pointer_x >= 160 && pointer_x < 300) {
                    snprintf(value, cap, "%s", edit);
                    return 1;
                }
                if (pointer_y >= 254 && pointer_y < 296 &&
                    pointer_x >= 340 && pointer_x < 480)
                    return 0;
            } else if (down & WPAD_BUTTON_B) {
                return 0;
            }
            continue;
        }
        if (down & WPAD_BUTTON_HOME) {
            confirm_exit = 1;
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
            const char *key = text_keys[key_y][key_x];
            size_t n = strlen(edit), add = 0;
            if (!strcmp(key, "SAVE")) {
                snprintf(value, cap, "%s", edit);
                return 1;
            }
            if (!strcmp(key, "SHIFT")) {
                uppercase = !uppercase;
            } else if (!strcmp(key, "DEL")) {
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
                    if (uppercase && add == 1 &&
                        key[0] >= 'a' && key[0] <= 'z') {
                        memmove(edit + cursor + 1, edit + cursor,
                                n - cursor + 1);
                        edit[cursor++] = (char)(key[0] - 'a' + 'A');
                    } else {
                        memmove(edit + cursor + add, edit + cursor,
                                n - cursor + 1);
                        memcpy(edit + cursor, key, add);
                        cursor += add;
                    }
                }
            }
        }
        log_pump();
    }
}