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
enum { LEDB_25, LEDB_50, LEDB_75, LEDB_100, LEDB_COUNT };
enum { LEDD_SHORT, LEDD_NORMAL, LEDD_LONG, LEDD_COUNT };
enum { LEDS_BEAT, LEDS_PEAK, LEDS_COUNT };
enum { OSD_1S, OSD_2S, OSD_3S, OSD_5S, OSD_COUNT };

#define SETTINGS_THEME_COUNT 7 /* must match UI_THEME_COUNT */

typedef struct {
  /* Modern  (modern_* keys) */
  int m_theme, m_background, m_panel, m_spectrum;
  int m_peak_caps, m_peak_fall, m_show_album, m_show_info;
  /* Retro   (retro_* keys) */
  int r_theme, r_spectrum, r_show_level, r_show_beat, r_show_album;
  /* Shared */
  int led_brightness, led_decay, led_source, osd_seconds;
} ui_settings_t;

void settings_defaults(ui_settings_t* s);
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