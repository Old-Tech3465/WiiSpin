#ifndef SENDSPIN_H
#define SENDSPIN_H
#include "common.h"
#include "identity.h"
#include "ws.h"
#include "noise.h"
#include "timefilter.h"
#include "pairing.h"

enum { SS_CONNECTING, SS_HANDSHAKE, SS_CONNECTED, SS_READY, SS_DONE, SS_FAILED };

typedef struct {
    char title[96], artist[96], album[96];
    int year, track;
    s64 local_ts_us;
    s64 progress_ms, duration_ms;
    int speed;
    int has_progress;
    int valid;
} meta_t;

typedef struct {
    /* config */
    char url[256], name[64];
    int allow_unpaired;
    identity_t *id;

    /* shared with UI */
    volatile int state, thread_done, stop_req;
    volatile int volume, muted, output_delay_ms;
    volatile int clock_synced, player_active, meta_active, viz_role;
    volatile int clock_needed;
    volatile s64 clock_offset_us, clock_error_us, clock_drift_ppm;
    volatile u32 rx_chunks, drop_late, drop_ahead, drop_order, drop_cap;
    volatile u32 status_seq, meta_seq;
    volatile int cmd_volume, cmd_mute, cmd_delay;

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
    u8 server_pub[32]; char server_id[44];
    timefilter_t tf;
    int sent_hello, first_activation, awaiting_activate;
    s64 outstanding_tx, best_off, best_err, best_t, next_burst_us;
    int burst_n, have_best;
    int stream_active, stream_ch; s64 last_ts;

    /* pending_psk is staged by either pairing flow and persisted only when the
     * server acknowledges. pairing_pending/deadline drive the pairing_psk
     * attempt timeout; the dynamic flow owns its own timeouts in pairing.c. */
    u8 pending_psk[32]; int psk_staged;
    int pairing_pending; s64 pairing_deadline; int pairing_index;
    int id_dirty; s64 id_save_due_us;   /* debounced identity.json writes */

    u8 frag[WS_MAX_MSG]; u32 frag_len; int frag_type, frag_inflight;
    u8 scratch[WS_MAX_MSG];
} sendspin_t;

void *sendspin_thread(void *arg);
s64 sendspin_position_ms(const sendspin_t *ss);
#endif