#ifndef SETTINGS_H
#define SETTINGS_H
#include <stdio.h>

#include "common.h"

/* Track A UI customization registry (v1.10.0). Batch 1 added the inert
 * registry; batch 2 wires the shared LED/OSD knobs to real effects. The
 * per-mode appearance blocks are stored but not rendered yet. */

/* Value enums - keep in sync with the name tables in settings.c. */
enum { BG_ART_BLUR, BG_ART_DIM, BG_SOLID, BG_OFF, BG_COUNT };
enum { PANEL_LIGHT, PANEL_NORMAL, PANEL_HEAVY, PANEL_COUNT };
enum {
  MSPEC_BARS,
  MSPEC_MIRRORED,
  MSPEC_FAT,
  MSPEC_DOTS,
  MSPEC_PEAKS,
  MSPEC_OFF,
  MSPEC_COUNT
};
enum {
  RSPEC_ASCII,
  RSPEC_BLOCKS,
  RSPEC_COLOUR,
  RSPEC_PEAKS,
  RSPEC_OFF,
  RSPEC_COUNT
};
enum { FALL_SLOW, FALL_NORMAL, FALL_FAST, FALL_COUNT };
enum { SAVER_NOW_PLAYING = 0, SAVER_BLACK, SAVER_COUNT };
enum { LEDB_25, LEDB_50, LEDB_75, LEDB_100, LEDB_COUNT };
enum { LEDD_SHORT, LEDD_NORMAL, LEDD_LONG, LEDD_COUNT };
enum { LEDS_BEAT, LEDS_PEAK, LEDS_COUNT };
enum { OSD_1S, OSD_2S, OSD_3S, OSD_5S, OSD_COUNT };

#define SETTINGS_THEME_COUNT 8 /* must match UI_THEME_COUNT */

typedef struct {
  /* Modern  (modern_* keys) */
  int m_theme, m_background, m_panel, m_spectrum;
  int m_peak_caps, m_peak_fall, m_show_album, m_show_info;
  /* Retro   (retro_* keys) */
  int r_theme, r_spectrum, r_show_level, r_show_beat, r_show_album;
  /* Shared */
  int led_brightness, led_decay, led_source, osd_seconds;
  int saver_style;
} ui_settings_t;

/* Registry IDs. SET_NONE = 0 so missing designated initializers in the page
 * tables safely fall back to "not a registry setting". IDs >= 100 are
 * pseudo-settings for legacy config keys that haven't moved to the registry
 * yet; main.c handles them in the same switch as the real ones. */
enum {
  SET_NONE = 0,
  SET_M_THEME,
  SET_M_BACKGROUND,
  SET_M_PANEL,
  SET_M_SPECTRUM,
  SET_M_PEAK_CAPS,
  SET_M_PEAK_FALL,
  SET_M_SHOW_ALBUM,
  SET_M_SHOW_INFO,
  SET_R_THEME,
  SET_R_SPECTRUM,
  SET_R_SHOW_LEVEL,
  SET_R_SHOW_BEAT,
  SET_R_SHOW_ALBUM,
  SET_LED_BRIGHTNESS,
  SET_LED_DECAY,
  SET_LED_SOURCE,
  SET_OSD_SECONDS,
  SET_VIZ_COLOR = 100,
  SET_DISC_LIGHT = 101,
  SET_M_PRESET = 102,
  SET_R_PRESET = 103,
  SET_SAVER_STYLE = 104,
  SET_COUNT = 105
};

/* Appearance presets. PRESET_CUSTOM is not a stored state; it is returned by
 * the detect functions when the current knobs do not exactly match any of the
 * three curated layouts. */
#define PRESET_CUSTOM -1
#define PRESET_SHOWCASE 0
#define PRESET_CALM 1
#define PRESET_MINIMAL 2
#define PRESET_COUNT 3

int settings_detect_modern_preset(const ui_settings_t* s);
void settings_apply_modern_preset(ui_settings_t* s, int preset);
int settings_detect_retro_preset(const ui_settings_t* s);
void settings_apply_retro_preset(ui_settings_t* s, int preset);

void settings_defaults(ui_settings_t* s);
/* Format the human-readable value for any registry or pseudo-setting. Used by
 * both the menu row formatters and the OSD chip so a knob's text can never
 * disagree between the two. */
void settings_format_value(int id, int value, char* out, size_t cap);
int settings_try_parse(const char* k, const char* v, ui_settings_t* s);
void settings_finalize_load(ui_settings_t* s, int legacy_theme,
                            int legacy_viz_color);
int settings_save(const ui_settings_t* s, FILE* f);

/* Enum index -> physical value. Out-of-range indices fall back to the
 * default so a hand-edited config can never produce a silly duty or delay. */
int settings_led_percent(int idx);   /* LEDB_* -> 25/50/75/100 */
int settings_decay_percent(int idx); /* LEDD_* -> 60/100/160   */
int settings_osd_seconds(int idx);   /* OSD_*  -> 1/2/3/5      */

#endif