#ifndef PAIRING_H
#define PAIRING_H

#include "common.h"
#include "cpace.h"
#include "paircode.h"

/* Sendspin Dynamic Pairing Code flow: the gesture-gated pairing window, the
 * six-digit code, and the CPace rounds that authenticate it.
 *
 * Ported from the working SendspinLegacy Android client. The attempt is
 * SERVER-initiated: the operator picks "Pair device -> pairing code" in Music
 * Assistant, the server sends a pairing server/activate, and only then does
 * the local gesture release client/pair-init.
 *
 * Threading: every function here is NET-THREAD ONLY. The main thread reads
 * the UI snapshot words (code_packed / ui_state / ui_window) directly; each is
 * a single 32-bit volatile, so those reads are atomic on PPC32 with no lock.
 * The gesture arrives as a request flag consumed by the net thread.
 *
 * No JSON, no sockets, no threads: the host supplies send callbacks, a clock
 * and an RNG, so the whole flow is unit testable on the host. */

#define PAIR_WINDOW_US  (5LL * 60 * 1000000)
#define PAIR_ATTEMPT_US (2LL * 60 * 1000000)
#define PAIR_PENDING_MSG "Tap Start pairing on the player to show its code"

enum {
  PAIR_IDLE = 0,
  PAIR_WAIT_SERVER_INIT,
  PAIR_WAIT_SERVER_AUTH,
  PAIR_WAIT_SERVER_CONFIRM,
  PAIR_WAIT_SERVER_FINALIZE
};

typedef struct {
  void *ctx;
  s64  (*now_us)(void *ctx);
  void (*rand)(void *ctx, u8 *out, size_t n);
  void (*handshake_hash)(void *ctx, u8 out[32]);

  /* Each returns 0 on success. The host owns the JSON envelope. */
  int (*send_pending)(void *ctx, int index, const char *message);
  int (*send_init)(void *ctx, int index, const char *commit_b64);
  int (*send_auth)(void *ctx, const char *share_b64);
  int (*send_confirm)(void *ctx, const char *kc_b64, const char *wrapped_nonce_b64);
  int (*send_finalize)(void *ctx, const char *wrapped_psk_b64);
  int (*send_retry)(void *ctx);
  int (*send_abort)(void *ctx, const char *reason);

  void (*stage_psk)(void *ctx, const char *psk_b64);
  void (*emit)(void *ctx, const char *msg);
  void (*status)(void *ctx, const char *msg);
} pairing_host;

typedef struct {
  const pairing_host *h;

  int state;
  int pairing_index, round, failed_rounds;
  int pending_index;                 /* -1 = no activation waiting */
  int window_open, window_exhausted;
  int finalize_sent;
  s64 window_deadline, attempt_deadline;

  u8 nonce_b[32], nonce_a[32];
  u8 sid[PAIRCODE_SID_BYTES];
  char digits[7];
  cpace_session cpace;

  /* UI snapshot. Single-word volatiles: atomic on PPC32, lock-free reads. */
  volatile u32 code_packed;          /* bit 24 valid, then six BCD nibbles */
  volatile int ui_state;
  volatile int ui_window;
} pairing_t;

void pairing_init(pairing_t *p, const pairing_host *h);
void pairing_reset(pairing_t *p);    /* new connection */

/* Operator gestures (net thread, from a request flag set by the UI). */
void pairing_open_window(pairing_t *p);
void pairing_cancel(pairing_t *p);

/* Protocol. nonce_a_b64 is NULL on a retry round (spec: first round only). */
void pairing_on_activation(pairing_t *p, int index);
void pairing_on_pairing_ended(pairing_t *p);
void pairing_on_server_init(pairing_t *p, const char *nonce_a_b64);
void pairing_on_server_auth(pairing_t *p, const char *pake_msg_1_b64);
void pairing_on_server_confirm(pairing_t *p, const char *server_kc_b64);
void pairing_on_finalize_ack(pairing_t *p);
void pairing_on_abort(pairing_t *p, const char *reason);

/* Deadline checks; call once per net-loop iteration. */
void pairing_tick(pairing_t *p);

/* UI helpers. format writes "123-456" (8 bytes) or "" when no code is shown. */
void pairing_format_code(u32 packed, char out[8]);
#endif