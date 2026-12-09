#include "settings.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

/* One table drives parsing, saving and (from batch 2) the menu, so a knob is
 * defined once. names == NULL means a 0/1 toggle. Theme entries reuse the
 * existing UI_THEME_* integer values so batch 2 can hand them straight to
 * ui_set_theme(); migration seeds them from the legacy ui_theme below. */

static const char* const theme_names[SETTINGS_THEME_COUNT] = {
    "green", "amber", "blue", "mono", "cyan", "purple", "rose", "auto"};
static const char* const bg_names[] = {"art_blur", "art_dim", "solid", "off"};
static const char* const panel_names[] = {"light", "normal", "heavy"};
static const char* const mspec_names[] = {"bars", "mirrored", "fat",
                                          "dots", "peaks",    "off"};
static const char* const rspec_names[] = {"ascii", "blocks", "colour", "peaks",
                                          "off"};
static const char* const fall_names[] = {"slow", "normal", "fast"};
static const char* const ledbr_names[] = {"25", "50", "75", "100"};
static const char* const ledd_names[] = {"short", "normal", "long"};
static const char* const leds_names[] = {"beat", "peak"};
static const char* const osd_names[] = {"1", "2", "3", "5"};
static const char* const saver_names[] = {"now_playing", "black"};

#define OFF(f) offsetof(ui_settings_t, f)
typedef struct {
  const char* key;
  size_t off;
  const char* const* names; /* NULL = boolean */
  int n;
} setting_t;

static const setting_t registry[] = {
    {"modern_theme", OFF(m_theme), theme_names, SETTINGS_THEME_COUNT},
    {"modern_background", OFF(m_background), bg_names, BG_COUNT},
    {"modern_panel", OFF(m_panel), panel_names, PANEL_COUNT},
    {"modern_spectrum", OFF(m_spectrum), mspec_names, MSPEC_COUNT},
    {"modern_peak_caps", OFF(m_peak_caps), NULL, 0},
    {"modern_peak_fall", OFF(m_peak_fall), fall_names, FALL_COUNT},
    {"modern_show_album", OFF(m_show_album), NULL, 0},
    {"modern_show_info", OFF(m_show_info), NULL, 0},
    {"retro_theme", OFF(r_theme), theme_names, SETTINGS_THEME_COUNT},
    {"retro_spectrum", OFF(r_spectrum), rspec_names, RSPEC_COUNT},
    {"retro_show_level", OFF(r_show_level), NULL, 0},
    {"retro_show_beat", OFF(r_show_beat), NULL, 0},
    {"retro_show_album", OFF(r_show_album), NULL, 0},
    {"led_brightness", OFF(led_brightness), ledbr_names, LEDB_COUNT},
    {"led_decay", OFF(led_decay), ledd_names, LEDD_COUNT},
    {"led_source", OFF(led_source), leds_names, LEDS_COUNT},
    {"osd_seconds", OFF(osd_seconds), osd_names, OSD_COUNT},
    {"saver_style", OFF(saver_style), saver_names, SAVER_COUNT},
};

/* Which keys were present in the file, so finalize can seed the rest from
 * the legacy values. */
static u8 seen[ARRAY_SIZE(registry)];

static int parse_value(const char* v, const char* const* names, int n,
                       int cur) {
  if (!names) { /* boolean */
    if (!strcmp(v, "1") || !strcmp(v, "on") || !strcmp(v, "true")) return 1;
    if (!strcmp(v, "0") || !strcmp(v, "off") || !strcmp(v, "false")) return 0;
    return cur;
  }
  for (int i = 0; i < n; i++)
    if (!strcmp(v, names[i])) return i;
  char* end;
  long x = strtol(v, &end, 10); /* tolerate a bare index */
  if (end != v && *end == 0 && x >= 0 && x < n) return (int)x;
  return cur;
}

void settings_defaults(ui_settings_t* s) {
  s->m_theme = 0; /* seeded from ui_theme in finalize */
  s->m_background = BG_ART_BLUR;
  s->m_panel = PANEL_NORMAL;
  s->m_spectrum = MSPEC_BARS;
  s->m_peak_caps = 1;
  s->m_peak_fall = FALL_NORMAL;
  s->m_show_album = 1;
  s->m_show_info = 1;
  s->r_theme = 0;               /* seeded from ui_theme in finalize */
  s->r_spectrum = RSPEC_COLOUR; /* seeded from viz_color in finalize */
  s->r_show_level = 1;
  s->r_show_beat = 1;
  s->r_show_album = 1;
  s->led_brightness = LEDB_100;
  s->led_decay = LEDD_NORMAL;
  s->led_source = LEDS_BEAT;
  s->osd_seconds = OSD_2S;
  s->saver_style = SAVER_NOW_PLAYING;
  memset(seen, 0, sizeof seen);
}

int settings_try_parse(const char* k, const char* v, ui_settings_t* s) {
  for (size_t i = 0; i < ARRAY_SIZE(registry); i++) {
    if (strcmp(k, registry[i].key) != 0) continue;
    int* f = (int*)((char*)s + registry[i].off);
    *f = parse_value(v, registry[i].names, registry[i].n, *f);
    seen[i] = 1;
    return 1;
  }
  return 0;
}

void settings_finalize_load(ui_settings_t* s, int legacy_theme,
                            int legacy_viz_color) {
  for (size_t i = 0; i < ARRAY_SIZE(registry); i++) {
    if (seen[i]) continue;
    if (!strcmp(registry[i].key, "modern_theme"))
      s->m_theme = legacy_theme;
    else if (!strcmp(registry[i].key, "retro_theme"))
      s->r_theme = legacy_theme;
    else if (!strcmp(registry[i].key, "retro_spectrum"))
      s->r_spectrum = legacy_viz_color ? RSPEC_COLOUR : RSPEC_ASCII;
  }
}

int settings_save(const ui_settings_t* s, FILE* f) {
  for (size_t i = 0; i < ARRAY_SIZE(registry); i++) {
    int v = *(const int*)((const char*)s + registry[i].off);
    if (registry[i].names) {
      if (v < 0 || v >= registry[i].n) v = 0;
      if (fprintf(f, "%s=%s\n", registry[i].key, registry[i].names[v]) < 0)
        return -1;
    } else {
      if (fprintf(f, "%s=%d\n", registry[i].key, v ? 1 : 0) < 0) return -1;
    }
  }
  return ferror(f) ? -1 : 0;
}

int settings_led_percent(int idx) {
  static const int pct[LEDB_COUNT] = {25, 50, 75, 100};
  return (idx >= 0 && idx < LEDB_COUNT) ? pct[idx] : 100;
}

int settings_decay_percent(int idx) {
  static const int pct[LEDD_COUNT] = {60, 100, 160};
  return (idx >= 0 && idx < LEDD_COUNT) ? pct[idx] : 100;
}

int settings_osd_seconds(int idx) {
  static const int secs[OSD_COUNT] = {1, 2, 3, 5};
  return (idx >= 0 && idx < OSD_COUNT) ? secs[idx] : 2;
}

void settings_format_value(int id, int value, char* out, size_t cap) {
  switch (id) {
    case SET_M_THEME:
    case SET_R_THEME:
      snprintf(out, cap, "%s", ui_theme_name(value));
      break;
    case SET_LED_BRIGHTNESS:
      snprintf(out, cap, "%d%%", settings_led_percent(value));
      break;
    case SET_LED_DECAY:
      snprintf(out, cap, "%s",
               value == LEDD_SHORT  ? "short"
               : value == LEDD_LONG ? "long"
                                    : "normal");
      break;
    case SET_OSD_SECONDS:
      snprintf(out, cap, "%d s", settings_osd_seconds(value));
      break;
    case SET_VIZ_COLOR:
      snprintf(out, cap, "%s", value ? "colour" : "plain ASCII");
      break;
    case SET_DISC_LIGHT:
      snprintf(out, cap, "%s", value ? "on" : "off");
      break;
    case SET_M_SPECTRUM: {
      static const char* n[] = {"bars", "mirrored", "fat",
                                "dots", "peaks",    "off"};
      snprintf(out, cap, "%s",
               (value >= 0 && value < MSPEC_COUNT) ? n[value] : "?");
      break;
    }
    case SET_M_BACKGROUND: {
      static const char* n[] = {"art blur", "art dim", "solid", "off"};
      snprintf(out, cap, "%s",
               (value >= 0 && value < BG_COUNT) ? n[value] : "?");
      break;
    }
    case SET_M_PANEL: {
      static const char* n[] = {"light", "normal", "heavy"};
      snprintf(out, cap, "%s",
               (value >= 0 && value < PANEL_COUNT) ? n[value] : "?");
      break;
    }
    case SET_SAVER_STYLE:
      snprintf(out, cap, "%s", value == SAVER_BLACK ? "black" : "now playing");
      break;
    case SET_LED_SOURCE:
      snprintf(out, cap, "%s", value == LEDS_PEAK ? "peak" : "beat");
      break;
    case SET_R_SPECTRUM: {
      static const char* n[] = {"ascii", "blocks", "colour", "peaks", "off"};
      snprintf(out, cap, "%s",
               (value >= 0 && value < RSPEC_COUNT) ? n[value] : "?");
      break;
    }
    case SET_M_PEAK_FALL: {
      static const char* n[] = {"slow", "normal", "fast"};
      snprintf(out, cap, "%s",
               (value >= 0 && value < FALL_COUNT) ? n[value] : "?");
      break;
    }
    case SET_M_PEAK_CAPS:
    case SET_M_SHOW_ALBUM:
    case SET_M_SHOW_INFO:
    case SET_R_SHOW_LEVEL:
    case SET_R_SHOW_BEAT:
    case SET_R_SHOW_ALBUM:
      snprintf(out, cap, "%s", value ? "on" : "off");
      break;
    default:
      snprintf(out, cap, "?");
      break;
  }
}

int settings_detect_modern_preset(const ui_settings_t* s) {
  if (s->m_background == BG_ART_BLUR && s->m_panel == PANEL_NORMAL &&
      s->m_spectrum == MSPEC_BARS && s->m_peak_caps == 1 &&
      s->m_peak_fall == FALL_NORMAL && s->m_show_info == 1 &&
      s->m_show_album == 1)
    return PRESET_SHOWCASE;
  if (s->m_background == BG_ART_DIM && s->m_panel == PANEL_HEAVY &&
      s->m_spectrum == MSPEC_DOTS && s->m_peak_caps == 0 &&
      s->m_peak_fall == FALL_SLOW && s->m_show_info == 1 &&
      s->m_show_album == 1)
    return PRESET_CALM;
  if (s->m_background == BG_SOLID && s->m_panel == PANEL_NORMAL &&
      s->m_spectrum == MSPEC_OFF && s->m_peak_caps == 0 &&
      s->m_peak_fall == FALL_NORMAL && s->m_show_info == 0 &&
      s->m_show_album == 0)
    return PRESET_MINIMAL;
  return PRESET_CUSTOM;
}

void settings_apply_modern_preset(ui_settings_t* s, int preset) {
  switch (preset) {
    case PRESET_SHOWCASE:
      s->m_background = BG_ART_BLUR;
      s->m_panel = PANEL_NORMAL;
      s->m_spectrum = MSPEC_BARS;
      s->m_peak_caps = 1;
      s->m_peak_fall = FALL_NORMAL;
      s->m_show_info = 1;
      s->m_show_album = 1;
      break;
    case PRESET_CALM:
      s->m_background = BG_ART_DIM;
      s->m_panel = PANEL_HEAVY;
      s->m_spectrum = MSPEC_DOTS;
      s->m_peak_caps = 0;
      s->m_peak_fall = FALL_SLOW;
      s->m_show_info = 1;
      s->m_show_album = 1;
      break;
    case PRESET_MINIMAL:
      s->m_background = BG_SOLID;
      s->m_panel = PANEL_NORMAL;
      s->m_spectrum = MSPEC_OFF;
      s->m_peak_caps = 0;
      s->m_peak_fall = FALL_NORMAL;
      s->m_show_info = 0;
      s->m_show_album = 0;
      break;
  }
}

int settings_detect_retro_preset(const ui_settings_t* s) {
  if (s->r_show_level == 1 && s->r_show_beat == 1 && s->r_show_album == 1)
    return PRESET_SHOWCASE;
  if (s->r_show_level == 0 && s->r_show_beat == 1 && s->r_show_album == 1)
    return PRESET_CALM;
  if (s->r_show_level == 0 && s->r_show_beat == 0 && s->r_show_album == 0)
    return PRESET_MINIMAL;
  return PRESET_CUSTOM;
}

void settings_apply_retro_preset(ui_settings_t* s, int preset) {
  switch (preset) {
    case PRESET_SHOWCASE:
      s->r_show_level = 1;
      s->r_show_beat = 1;
      s->r_show_album = 1;
      break;
    case PRESET_CALM:
      s->r_show_level = 0;
      s->r_show_beat = 1;
      s->r_show_album = 1;
      break;
    case PRESET_MINIMAL:
      s->r_show_level = 0;
      s->r_show_beat = 0;
      s->r_show_album = 0;
      break;
  }
}