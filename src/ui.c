/* Console UI: player screen, a boxed setup menu and the pairing-code screen.
 *
 * Main-thread only, paced by VIDEO_WaitVSync() in main.c. This file draws and
 * interprets buttons; it performs no protocol, SD or LED side effects. Those
 * belong to main.c, which acts on the bits ui_input() returns.
 *
 * Only ASCII and SGR colour codes are used: the libogc console font has no
 * box-drawing glyphs, so frames are built from '+', '-' and '|'.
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

enum {
    PAGE_ROOT = 0,
    PAGE_SERVER,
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
static int viz_color = 1;
static int menu_open, page, sel;
static u32 spin;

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

void ui_clear(void) { printf("\x1b[2J"); }

void ui_boot(int r, const char *fmt, ...) {
    char buf[200];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    row(r, "  %s", buf);
}

void ui_search(s64 elapsed_us) {
    rowc(4, ACC, "  Searching for a Sendspin server %c  (%lld s)",
         "|/-\\"[spin++ & 3], (long long)(elapsed_us / 1000000));
    row(5, "  A = skip searching    HOME = exit");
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
    case UI_THEME_BLUE:  ACC = "\x1b[96m"; DIM = "\x1b[36m"; break;
    case UI_THEME_MONO:  ACC = "\x1b[97m"; DIM = "\x1b[37m"; break;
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
    default:             return "green";
    }
}

int ui_theme_parse(const char *n) {
    if (!n) return UI_THEME_GREEN;
    if (!strcasecmp(n, "amber") || !strcasecmp(n, "orange")) return UI_THEME_AMBER;
    if (!strcasecmp(n, "blue"))  return UI_THEME_BLUE;
    if (!strcasecmp(n, "mono") || !strcasecmp(n, "white")) return UI_THEME_MONO;
    return UI_THEME_GREEN;
}

void ui_set_viz_color(int on) { viz_color = on ? 1 : 0; }

void ui_init(int t, int vc) {
    measure();
    ui_set_theme(t);
    viz_color = vc ? 1 : 0;
    menu_open = page = sel = 0;
}

void ui_close_menu(void) { menu_open = 0; page = PAGE_ROOT; sel = 0; }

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
    rowc(24, MUT, "  +/- volume   1 mute   B menu   HOME exit");
}

/* ---- menu ---- */
static int page_rows(int p) {
    switch (p) {
    case PAGE_ROOT:       return 5;
    case PAGE_SERVER:     return 6;
    case PAGE_PAIRING:    return 3;   /* state, gesture, client ID */
    case PAGE_AUDIO:      return 6;
    case PAGE_APPEARANCE: return 4;
    default:              return 6;   /* PAGE_DIAG */
    }
}

static const char *page_title(int p) {
    switch (p) {
    case PAGE_SERVER:     return "SERVER & CONNECTION";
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
    if (p == PAGE_APPEARANCE) return i == 0 || i == 1 || i == 2;
    return 0;
}

static int row_is_action(int p, int i) {
    if (p == PAGE_ROOT) return 1;
    if (p == PAGE_SERVER) return i == 5;
    if (p == PAGE_PAIRING) return i == 1;
    if (p == PAGE_AUDIO) return i == 1;
    if (p == PAGE_APPEARANCE) return i == 3;
    if (p == PAGE_DIAG) return i == 5;
    return 0;
}

static void page_text(int p, int i, const ui_view_t *v, char *out, size_t cap) {
    const sendspin_t *ss = v->ss;
    s64 err = ss->clock_error_us;
    if (err < 0) err = 0;

    if (p == PAGE_ROOT) {
        static const char *items[5] = {
            "Server & connection", "Pairing", "Audio & sync",
            "Appearance", "Diagnostics"
        };
        snprintf(out, cap, "%s", items[i]);
        return;
    }

    if (p == PAGE_SERVER) {
        switch (i) {
        case 0: snprintf(out, cap, "URL          %.58s", dash(v->url)); break;
        case 1: snprintf(out, cap, "Discovery    %.58s", dash(v->discovery)); break;
        case 2: snprintf(out, cap, "Credential   %-8s  Paired %d",
                         ss->category, v->id->npairings); break;
        case 3: snprintf(out, cap, "Roles        %.58s", ss->roles); break;
        case 4: snprintf(out, cap, "IP address   %s", dash(v->ip)); break;
        default: snprintf(out, cap, "Reconnect now"); break;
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
        case 0: snprintf(out, cap, "Colour theme %s", ui_theme_name(theme)); break;
        case 1: snprintf(out, cap, "Spectrum     %s",
                         viz_color ? "colour" : "plain ASCII"); break;
        case 2: snprintf(out, cap, "Disc-slot LED %s", led_state()); break;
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
    } else if (page == PAGE_APPEARANCE) {
        if (r_info1 > last && r_info1 <= content_last)
            box_row(r_info1, MUT, "  Themes: green, amber, blue, mono.");
        if (r_info2 > last && r_info2 <= content_last)
            box_row(r_info2, MUT, "  Saved to config.txt as ui_theme.");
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
        box_row(bot - 1, MUT, "  Up/Down move   A select   B player   HOME exit");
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
    box_row(bot - 1, MUT, "  B cancels pairing   +/- volume   HOME exit");
    box_rule(bot);
}

void ui_draw(const ui_view_t *v) {
    char code[8];
    pairing_format_code(v->ss->pair.code_packed, code);
    if (code[0]) { draw_code(v, code); return; }
    if (menu_open) draw_menu(v);
    else draw_player(v);
}

void ui_draw_live(const viz_view_t *v, u32 code_packed) {
    if (menu_open || (code_packed & (1u << 24))) return;
    if (!v->active) return;
    draw_spectrum(v);
    draw_level(v);
}

/* ---- input ---- */
u32 ui_input(u32 down, u32 code_packed) {
    u32 a = UI_NONE;
    if (!down) return a;
    if (down & WPAD_BUTTON_HOME) return UI_EXIT;
    if (down & WPAD_BUTTON_PLUS)  a |= UI_VOL_UP;
    if (down & WPAD_BUTTON_MINUS) a |= UI_VOL_DOWN;
    if (down & WPAD_BUTTON_1)     a |= UI_MUTE;

    /* A live code owns the screen: only cancel is meaningful. */
    if (code_packed & (1u << 24)) {
        if (down & (WPAD_BUTTON_A | WPAD_BUTTON_B)) a |= UI_PAIR_TOGGLE | UI_DIRTY;
        return a;
    }

    if (!menu_open) {
        if (down & (WPAD_BUTTON_A | WPAD_BUTTON_B)) {
            menu_open = 1; page = PAGE_ROOT; sel = 0;
            a |= UI_DIRTY;
        }
        return a;
    }

    int n = page_rows(page);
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
            } else if (page == PAGE_APPEARANCE) {
                if (sel == 0) a |= right ? UI_THEME_NEXT : UI_THEME_PREV;
                else if (sel == 1) a |= UI_VIZ_TOGGLE;
                else a |= UI_LED_TOGGLE;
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
        if (page == PAGE_SERVER)  a |= UI_RECONNECT;
        else if (page == PAGE_PAIRING) a |= UI_PAIR_TOGGLE;
        else if (page == PAGE_AUDIO)   a |= UI_MUTE;
        else if (page == PAGE_APPEARANCE) a |= UI_LED_TEST;
        else if (page == PAGE_DIAG)    a |= UI_STATS;
    }
    return a;
}