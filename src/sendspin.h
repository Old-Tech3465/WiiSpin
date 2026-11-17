#ifndef SENDSPIN_H
#define SENDSPIN_H
#include "common.h"
#include "identity.h"
#include "ws.h"
#include "noise.h"
#include "timefilter.h"

enum { SS_CONNECTING, SS_HANDSHAKE, SS_CONNECTED, SS_READY, SS_DONE, SS_FAILED };

typedef struct {
  char title[96], artist[96], album[96];
  int year, track;
  s64 local_ts_us;        /* when this metadata takes effect, local clock */
  s64 progress_ms;        /* position at local_ts_us */
  s64 duration_ms;        /* 0 = unknown / live */
  int speed;              /* playback speed x1000 (0 = paused) */
  int has_progress;
  int valid;
} meta_t;

typedef struct {
  /* config (set by main before spawn) */
  char url[256], name[64];
  int allow_unpaired;
  identity_t *id;
  /* shared with UI */
  volatile int state, thread_done, stop_req;
  volatile int volume, muted, output_delay_ms;
  volatile int clock_synced, player_active, meta_active, clock_needed;
  volatile s64 clock_offset_us, clock_error_us, clock_drift_ppm;
  volatile u32 rx_chunks, drop_late, drop_ahead, drop_order, drop_cap;
  volatile u32 status_seq, meta_seq;
  volatile int cmd_volume, cmd_mute, cmd_delay;   /* -1 = none */
  char status[160], server_name[64], category[8], roles[128];
  char playback_state[24], group_name[64];
  meta_t meta_cur, meta_pend;
  /* net-thread internals */
  ws_client ws;
  noise_session sess;
  int transport_up, fatal;
  char *client_init_raw, *server_init_raw;
  u8 server_pub[32]; char server_id[44];
  timefilter_t tf;
  int sent_hello, first_activation, awaiting_activate;
  s64 outstanding_tx, best_off, best_err, best_t, next_burst_us;
  int burst_n, have_best;
  int stream_active, stream_ch; s64 last_ts;
  u8 pending_psk[32]; int pairing_pending; s64 pairing_deadline; int pairing_index;
  u8 frag[WS_MAX_MSG]; u32 frag_len; int frag_type, frag_inflight;
  u8 scratch[WS_MAX_MSG];
} sendspin_t;

void *sendspin_thread(void *arg);
/* Live track position in ms, or -1 when there is no timeline. */
s64 sendspin_position_ms(const sendspin_t *ss);
#endif