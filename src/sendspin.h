#ifndef SENDSPIN_H
#define SENDSPIN_H
#include "common.h"
#include "identity.h"
#include "noise.h"
#include "pairing.h"
#include "timefilter.h"
#include "ws.h"

/* color@v1 palette. Colours are 0xRRGGBBAA; `have` marks which fields the
 * server actually sent (every field but timestamp is optional). */
enum {
  SS_COL_BG_DARK = 1u << 0,
  SS_COL_BG_LIGHT = 1u << 1,
  SS_COL_PRIMARY = 1u << 2,
  SS_COL_ACCENT = 1u << 3,
  SS_COL_ON_DARK = 1u << 4,
  SS_COL_ON_LIGHT = 1u << 5
};
typedef struct {
  u32 bg_dark, bg_light, primary, accent, on_dark, on_light;
  u32 have;
  s64 local_ts_us;
  int valid;
} color_t;

enum {
  SS_CONNECTING,
  SS_HANDSHAKE,
  SS_CONNECTED,
  SS_READY,
  SS_DONE,
  SS_FAILED
};

enum {
  SS_CTL_PLAY = 1,
  SS_CTL_PAUSE,
  SS_CTL_STOP,
  SS_CTL_NEXT,
  SS_CTL_PREVIOUS,
  SS_CTL_VOLUME,
  SS_CTL_MUTE,
  SS_CTL_REPEAT_OFF,
  SS_CTL_REPEAT_ONE,
  SS_CTL_REPEAT_ALL,
  SS_CTL_SHUFFLE,
  SS_CTL_UNSHUFFLE,
  SS_CTL_SWITCH,
  SS_CTL_SEEK,
  SS_CTL_SEEK_RELATIVE
};

#define SS_CTL_MASK(cmd) (1u << ((cmd) - 1))

#define SS_ART_CHANNELS 4
#define SS_ART_BUFFER_COUNT 2
#define SS_ART_MAX_IMAGE (128 * 1024)
#define SS_ART_MAX_MESSAGE 65519

typedef struct {
  char title[96], artist[96], album[96];
  int year, track;
  s64 local_ts_us;
  s64 progress_ms, duration_ms;
  int speed;
  int has_progress;
  int valid;
} meta_t;

/* color@v1 palette. Colours are 0xRRGGBBAA; `have` marks which fields the
 * server actually sent (all are optional). */
enum {
  SS_COL_BG_DARK = 1u << 0,
  SS_COL_BG_LIGHT = 1u << 1,
  SS_COL_PRIMARY = 1u << 2,
  SS_COL_ACCENT = 1u << 3,
  SS_COL_ON_DARK = 1u << 4,
  SS_COL_ON_LIGHT = 1u << 5
};
typedef struct {
  u32 bg_dark, bg_light, primary, accent, on_dark, on_light;
  u32 have;
  s64 local_ts_us;
  int valid;
} color_t;

typedef struct {
  volatile int state;
  int channel;
  s64 local_ts_us;
  u32 len, epoch;
  u8 data[SS_ART_MAX_IMAGE];
} sendspin_art_buffer_t;

typedef struct {
  /* config */
  char url[256], name[64];
  int allow_unpaired;
  identity_t* id;

  /* shared with UI */
  volatile int state, thread_done, stop_req;
  volatile int volume, muted, output_delay_ms;
  volatile int clock_synced, player_active, meta_active, viz_role;
  volatile int controller_role, controller_supported, artwork_role;
  volatile int color_role;
  color_t color_cur, color_pend;
  volatile u32 color_seq; /* bumped on every applied palette, for UI edges */
  volatile int controller_volume, controller_muted;
  volatile int controller_repeat, controller_shuffle;
  volatile s64 controller_seek_max_ms;
  volatile int clock_needed;
  volatile s64 clock_offset_us, clock_error_us, clock_drift_ppm;
  volatile u32 rx_chunks, drop_late, drop_ahead, drop_order, drop_cap;
  volatile u32 status_seq, meta_seq;
  volatile int cmd_volume, cmd_mute, cmd_delay;
  volatile int cmd_controller, cmd_controller_arg;
  volatile u32 artwork_epoch, artwork_cancel_seq, artwork_clear_seq;
  volatile s64 artwork_clear_at_us;

  /* Pairing gestures: main thread sets, net thread consumes. */
  volatile int cmd_pair_open, cmd_pair_cancel;

  /* Buffer depth changed locally: re-send client/state so the server
   * picks up the new min_buffer_ms without waiting for a volume change. */
  volatile int cmd_state_refresh;

  char status[160], server_name[64], category[8], roles[128];
  char playback_state[24], group_name[64];
  meta_t meta_cur, meta_pend;

  /* Dynamic pairing code. Protocol fields are net-thread only; the UI reads
   * pair.code_packed / pair.ui_window / pair.ui_state, which are single
   * 32-bit volatiles and therefore atomic on PPC32 without a lock. */
  pairing_t pair;
  pairing_host pair_host;

  /* net-thread internals */
  ws_client ws;
  noise_session sess;
  int transport_up, fatal;
  char *client_init_raw, *server_init_raw;
  u8 server_pub[32];
  char server_id[44];
  timefilter_t tf;
  int sent_hello, first_activation, awaiting_activate;
  s64 outstanding_tx, best_off, best_err, best_t, next_burst_us;
  int burst_n, have_best;
  int stream_active, stream_ch;
  s64 last_ts;
  int artwork_inflight, artwork_drop, artwork_slot, artwork_channel;
  u32 artwork_total, artwork_received;
  s64 artwork_local_ts_us;
  sendspin_art_buffer_t artwork_buffers[SS_ART_BUFFER_COUNT];

  /* pending_psk is staged by either pairing flow and persisted only when the
   * server acknowledges. pairing_pending/deadline drive the pairing_psk
   * attempt timeout; the dynamic flow owns its own timeouts in pairing.c. */
  u8 pending_psk[32];
  int psk_staged;
  int pairing_pending;
  s64 pairing_deadline;
  int pairing_index;
  int id_dirty;
  s64 id_save_due_us; /* debounced identity.json writes */

  u8 frag[WS_MAX_MSG];
  u32 frag_len;
  int frag_type, frag_inflight;
  u8 scratch[WS_MAX_MSG];
} sendspin_t;

void* sendspin_thread(void* arg);
s64 sendspin_position_ms(const sendspin_t* ss);
int sendspin_art_take(sendspin_t* ss, int* slot, const u8** data, u32* len,
                      int* channel, s64* local_ts_us);
void sendspin_art_release(sendspin_t* ss, int slot);

void sendspin_color_tick(sendspin_t* ss);
#endif