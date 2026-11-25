#include "pairing.h"
#include "b64.h"

#define B64_32 48
#define B64_48 72
#define B64_64 96

static s64 now(pairing_t *p) { return p->h->now_us(p->h->ctx); }

static void emit(pairing_t *p, const char *msg) { p->h->emit(p->h->ctx, msg); }
static void status(pairing_t *p, const char *msg) { p->h->status(p->h->ctx, msg); }

static void publish_code(pairing_t *p) {
  u32 v = 1u << 24;
  for (int i = 0; i < 6; i++) {
    u32 d = (u32)(p->digits[i] - '0');
    v |= d << (20 - 4 * i);
  }
  p->code_packed = v;
}

static void clear_code(pairing_t *p) { p->code_packed = 0; }

static void set_state(pairing_t *p, int s) {
  p->state = s;
  p->ui_state = s;
}

static void clear_attempt(pairing_t *p) {
  set_state(p, PAIR_IDLE);
  p->round = 0;
  p->failed_rounds = 0;
  p->finalize_sent = 0;
  p->attempt_deadline = 0;
  memset(p->nonce_a, 0, sizeof p->nonce_a);
  memset(p->nonce_b, 0, sizeof p->nonce_b);
  memset(p->sid, 0, sizeof p->sid);
  memset(p->digits, 0, sizeof p->digits);
  memset(&p->cpace, 0, sizeof p->cpace);
  clear_code(p);
}

static void close_window(pairing_t *p) {
  p->window_open = 0;
  p->ui_window = 0;
  p->window_deadline = 0;
  p->pending_index = -1;
}

void pairing_init(pairing_t *p, const pairing_host *h) {
  memset(p, 0, sizeof *p);
  p->h = h;
  p->pending_index = -1;
}

void pairing_reset(pairing_t *p) {
  const pairing_host *h = p->h;
  pairing_init(p, h);
}

/* ---- gestures ---- */

static void start_attempt(pairing_t *p, int index) {
  char commit_b64[B64_32];
  u8 commit[32];

  p->pairing_index = index;
  p->round = 1;
  p->failed_rounds = 0;
  p->finalize_sent = 0;
  clear_code(p);
  memset(p->nonce_a, 0, sizeof p->nonce_a);

  p->h->rand(p->h->ctx, p->nonce_b, 32);
  paircode_commit(commit, p->nonce_b);
  b64url_encode(commit, 32, commit_b64);

  set_state(p, PAIR_WAIT_SERVER_INIT);
  if (p->h->send_init(p->h->ctx, index, commit_b64) < 0) {
    clear_attempt(p);
    status(p, "Could not start pairing");
    return;
  }
  p->attempt_deadline = now(p) + PAIR_ATTEMPT_US;
  status(p, "Pairing started; waiting for Music Assistant...");
  emit(p, "Started pairing attempt; committed to nonce_B");
}

void pairing_open_window(pairing_t *p) {
  p->window_open = 1;
  p->ui_window = 1;
  p->window_exhausted = 0;
  p->failed_rounds = 0;
  p->window_deadline = now(p) + PAIR_WINDOW_US;
  emit(p, "Pairing window open for 5 minutes");
  if (p->pending_index >= 0) {
    int index = p->pending_index;
    p->pending_index = -1;
    start_attempt(p, index);
  } else {
    status(p, "Window open. In Music Assistant choose Pair device, then code.");
  }
}

void pairing_cancel(pairing_t *p) {
  int started = p->state != PAIR_IDLE;
  int finalized = p->finalize_sent;
  if (started && !finalized) p->h->send_abort(p->h->ctx, "user_cancelled");
  close_window(p);
  clear_attempt(p);
  if (started && finalized) status(p, "Pairing already finalized; letting it finish");
  else status(p, "Pairing cancelled on the player");
  emit(p, "Pairing cancelled on the player");
}

/* ---- protocol ---- */

void pairing_on_activation(pairing_t *p, int index) {
  if (p->window_open && !p->window_exhausted) {
    start_attempt(p, index);
    return;
  }
  p->pending_index = index;
  p->h->send_pending(p->h->ctx, index, PAIR_PENDING_MSG);
  if (p->window_exhausted) {
    status(p, "Too many failed codes. Press Start pairing to reset.");
  } else {
    status(p, "Music Assistant wants to pair. Press Start pairing.");
  }
  emit(p, "Pairing activation received; awaiting the local gesture");
}

void pairing_on_pairing_ended(pairing_t *p) {
  p->pending_index = -1;
  if (p->state != PAIR_IDLE) clear_attempt(p);
}

static int decode_field(const char *b64, u8 *out, size_t want) {
  size_t n = 0;
  if (!b64 || !b64[0]) return -1;
  if (b64url_decode(b64, out, want, &n) < 0 || n != want) return -1;
  return 0;
}

void pairing_on_server_init(pairing_t *p, const char *nonce_a_b64) {
  u8 h[32], scalar[32];
  char msg[96];

  if (p->state != PAIR_WAIT_SERVER_INIT) {
    emit(p, "Ignored server/pair-init outside a pairing round");
    return;
  }
  p->h->handshake_hash(p->h->ctx, h);

  if (p->round == 1) {
    if (decode_field(nonce_a_b64, p->nonce_a, 32) < 0) {
      emit(p, "First server/pair-init is missing a valid nonce_A");
      p->h->send_abort(p->h->ctx, "attempt_timeout");
      clear_attempt(p);
      return;
    }
    paircode_digits(p->digits, h, p->nonce_a, p->nonce_b);
    publish_code(p);
  } else if (nonce_a_b64 && nonce_a_b64[0]) {
    emit(p, "server/pair-init carried nonce_A after the first round");
    p->h->send_abort(p->h->ctx, "attempt_timeout");
    clear_attempt(p);
    return;
  }

  paircode_sid(p->sid, h, (u32)p->pairing_index, (u32)p->round);
  p->h->rand(p->h->ctx, scalar, 32);
  if (cpace_start(&p->cpace, 0, (const u8 *)p->digits, 6, NULL, 0,
                  p->sid, PAIRCODE_SID_BYTES, (const u8 *)"client", 6,
                  scalar) < 0) {
    emit(p, "CPace generator rejected; pairing round aborted");
    p->h->send_abort(p->h->ctx, "attempt_timeout");
    clear_attempt(p);
    return;
  }
  set_state(p, PAIR_WAIT_SERVER_AUTH);
  snprintf(msg, sizeof msg, "Enter code %.3s-%.3s in Music Assistant",
           p->digits, p->digits + 3);
  status(p, msg);
  emit(p, msg);
}

void pairing_on_server_auth(pairing_t *p, const char *pake_msg_1_b64) {
  u8 peer[32];
  char share_b64[B64_32];

  if (p->state != PAIR_WAIT_SERVER_AUTH) {
    emit(p, "Ignored server/pair-auth outside a pairing round");
    return;
  }
  if (decode_field(pake_msg_1_b64, peer, 32) < 0) {
    emit(p, "server/pair-auth has no valid pake_msg_1");
    p->h->send_abort(p->h->ctx, "attempt_timeout");
    clear_attempt(p);
    return;
  }
  /* Reply first: derive() consumes the scalar even when it fails. */
  b64url_encode(p->cpace.share, 32, share_b64);
  if (p->h->send_auth(p->h->ctx, share_b64) < 0) {
    clear_attempt(p);
    return;
  }
  if (cpace_derive(&p->cpace, peer, (const u8 *)"server", 6) < 0) {
    emit(p, "Server CPace share rejected (low-order point)");
    p->h->send_abort(p->h->ctx, "attempt_timeout");
    clear_attempt(p);
    return;
  }
  set_state(p, PAIR_WAIT_SERVER_CONFIRM);
  status(p, "Checking the code with Music Assistant...");
}

void pairing_on_server_confirm(pairing_t *p, const char *server_kc_b64) {
  u8 tag[64], isk[64], key[32], wrapped[48], psk[32];
  char kc_b64[B64_64], wn_b64[B64_48], wp_b64[B64_48], psk_b64[B64_32];
  char msg[96];

  if (p->state != PAIR_WAIT_SERVER_CONFIRM) {
    emit(p, "Ignored server/pair-confirm outside a pairing round");
    return;
  }
  if (decode_field(server_kc_b64, tag, 64) < 0) {
    emit(p, "server/pair-confirm has no valid server_kc");
    p->h->send_abort(p->h->ctx, "attempt_timeout");
    clear_attempt(p);
    return;
  }

  if (!cpace_verify(&p->cpace, tag)) {
    p->failed_rounds++;
    if (p->failed_rounds >= PAIRCODE_ROUND_LIMIT) {
      p->h->send_abort(p->h->ctx, "pairing_code_mismatch");
      p->window_exhausted = 1;
      clear_attempt(p);
      status(p, "Pairing failed: too many attempts. Press Start pairing.");
      emit(p, "Pairing failed: round limit reached");
      return;
    }
    snprintf(msg, sizeof msg, "Code did not match. Enter %.3s-%.3s again.",
             p->digits, p->digits + 3);
    status(p, msg);
    emit(p, msg);
    p->round++;
    set_state(p, PAIR_WAIT_SERVER_INIT);
    p->h->send_retry(p->h->ctx);
    return;
  }

  if (cpace_isk(&p->cpace, isk) < 0) { clear_attempt(p); return; }

  paircode_wrap_key(key, PAIRCODE_NONCE_WRAP_LABEL, p->sid,
                    PAIRCODE_SID_BYTES, isk);
  paircode_wrap(key, p->nonce_b, wrapped);
  b64url_encode(wrapped, 48, wn_b64);
  cpace_tag(&p->cpace, tag);
  b64url_encode(tag, 64, kc_b64);
  if (p->h->send_confirm(p->h->ctx, kc_b64, wn_b64) < 0) {
    clear_attempt(p);
    return;
  }

  p->h->rand(p->h->ctx, psk, 32);
  paircode_wrap_key(key, PAIRCODE_PSK_WRAP_LABEL, p->sid,
                    PAIRCODE_SID_BYTES, isk);
  paircode_wrap(key, psk, wrapped);
  b64url_encode(wrapped, 48, wp_b64);
  b64url_encode(psk, 32, psk_b64);
  p->h->stage_psk(p->h->ctx, psk_b64);
  if (p->h->send_finalize(p->h->ctx, wp_b64) < 0) {
    clear_attempt(p);
    return;
  }
  p->finalize_sent = 1;
  set_state(p, PAIR_WAIT_SERVER_FINALIZE);
  clear_code(p);
  status(p, "Code accepted; saving the pairing...");
  emit(p, "Pairing code accepted; sent the new server credential");
}

void pairing_on_finalize_ack(pairing_t *p) {
  close_window(p);
  clear_attempt(p);
  emit(p, "Pairing complete; the code is no longer needed");
}

void pairing_on_abort(pairing_t *p, const char *reason) {
  char msg[96];
  clear_attempt(p);
  snprintf(msg, sizeof msg, "Pairing ended by the server: %.48s",
           reason ? reason : "no reason");
  status(p, msg);
  emit(p, msg);
}

void pairing_tick(pairing_t *p) {
  s64 t = now(p);
  if (p->window_open && t >= p->window_deadline) {
    close_window(p);
    if (!p->finalize_sent) clear_attempt(p);
    status(p, "Pairing window closed");
    emit(p, "Pairing window closed");
  }
  if (p->state != PAIR_IDLE && !p->finalize_sent &&
      p->attempt_deadline && t >= p->attempt_deadline) {
    p->h->send_abort(p->h->ctx, "attempt_timeout");
    clear_attempt(p);
    status(p, "Pairing attempt timed out");
    emit(p, "Pairing attempt timed out");
  }
}

void pairing_format_code(u32 packed, char out[8]) {
  if (!(packed & (1u << 24))) { out[0] = 0; return; }
  for (int i = 0; i < 3; i++)
    out[i] = (char)('0' + ((packed >> (20 - 4 * i)) & 0xF));
  out[3] = '-';
  for (int i = 3; i < 6; i++)
    out[i + 1] = (char)('0' + ((packed >> (20 - 4 * i)) & 0xF));
  out[7] = 0;
}