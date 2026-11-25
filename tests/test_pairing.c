/* Host-side flow tests for the dynamic pairing state machine.
 * The "server" here is a real CPace initiator session, so the client's
 * confirmation tag, wrapped nonce and wrapped PSK are all verified with the
 * same crypto Music Assistant uses. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "pairing.h"
#include "b64.h"
#include "cpace.h"
#include "paircode.h"

static int checks, failures;
static void ok(int cond, const char *name) {
  checks++;
  printf(cond ? "  ok   %s\n" : "  FAIL %s\n", name);
  if (!cond) failures++;
}

/* ---- fake host ---- */
static s64 fake_now;
static u8 next_rand_fill;
static u8 hs_hash[32];

static int sent_pending, sent_init, sent_auth, sent_confirm, sent_finalize;
static int sent_retry, sent_abort;
static char last_commit[64], last_share[64], last_kc[128], last_wn[128];
static char last_wp[128], last_psk[64], last_abort[64];
static char last_status[160];

static s64 h_now(void *c) { (void)c; return fake_now; }
static void h_rand(void *c, u8 *o, size_t n) {
  (void)c;
  for (size_t i = 0; i < n; i++) o[i] = (u8)(next_rand_fill + i);
}
static void h_hash(void *c, u8 o[32]) { (void)c; memcpy(o, hs_hash, 32); }
static void h_emit(void *c, const char *m) { (void)c; (void)m; }
static void h_status(void *c, const char *m) {
  (void)c; snprintf(last_status, sizeof last_status, "%s", m);
}
static void h_stage(void *c, const char *p) {
  (void)c; snprintf(last_psk, sizeof last_psk, "%s", p);
}
static int h_pending(void *c, int i, const char *m) {
  (void)c; (void)i; (void)m; sent_pending++; return 0;
}
static int h_init(void *c, int i, const char *cb) {
  (void)c; (void)i; sent_init++;
  snprintf(last_commit, sizeof last_commit, "%s", cb); return 0;
}
static int h_auth(void *c, const char *s) {
  (void)c; sent_auth++;
  snprintf(last_share, sizeof last_share, "%s", s); return 0;
}
static int h_confirm(void *c, const char *k, const char *w) {
  (void)c; sent_confirm++;
  snprintf(last_kc, sizeof last_kc, "%s", k);
  snprintf(last_wn, sizeof last_wn, "%s", w); return 0;
}
static int h_finalize(void *c, const char *w) {
  (void)c; sent_finalize++;
  snprintf(last_wp, sizeof last_wp, "%s", w); return 0;
}
static int h_retry(void *c) { (void)c; sent_retry++; return 0; }
static int h_abort(void *c, const char *r) {
  (void)c; sent_abort++;
  snprintf(last_abort, sizeof last_abort, "%s", r); return 0;
}

static const pairing_host HOST = {
  NULL, h_now, h_rand, h_hash,
  h_pending, h_init, h_auth, h_confirm, h_finalize, h_retry, h_abort,
  h_stage, h_emit, h_status
};

static void reset_host(void) {
  sent_pending = sent_init = sent_auth = sent_confirm = 0;
  sent_finalize = sent_retry = sent_abort = 0;
  last_commit[0] = last_share[0] = last_kc[0] = last_wn[0] = 0;
  last_wp[0] = last_psk[0] = last_abort[0] = last_status[0] = 0;
}

static size_t unb64(const char *s, u8 *out, size_t cap) {
  size_t n = 0;
  if (b64url_decode(s, out, cap, &n) < 0) { printf("bad b64\n"); exit(2); }
  return n;
}

/* ---- tests ---- */

static void test_gesture_gating(void) {
  pairing_t p;
  printf("Gesture gating\n");
  reset_host();
  fake_now = 1000000;
  pairing_init(&p, &HOST);

  pairing_on_activation(&p, 1);
  ok(sent_pending == 1 && sent_init == 0, "activation without a window sends pending");
  ok(p.state == PAIR_IDLE, "no attempt starts before the gesture");

  pairing_open_window(&p);
  ok(sent_init == 1 && p.state == PAIR_WAIT_SERVER_INIT,
     "gesture releases client/pair-init");
  ok(p.pairing_index == 1, "pairing_index is the activation index");
}

static void test_window_expiry(void) {
  pairing_t p;
  printf("Window and attempt timeouts\n");
  reset_host();
  fake_now = 0;
  pairing_init(&p, &HOST);
  pairing_open_window(&p);
  ok(p.ui_window == 1, "window open");
  fake_now = PAIR_WINDOW_US + 1;
  pairing_tick(&p);
  ok(p.ui_window == 0 && p.state == PAIR_IDLE, "window closes after 5 minutes");

  reset_host();
  fake_now = 0;
  pairing_reset(&p);
  pairing_open_window(&p);
  pairing_on_activation(&p, 1);
  fake_now = PAIR_ATTEMPT_US + 1;
  pairing_tick(&p);
  ok(sent_abort == 1 && !strcmp(last_abort, "attempt_timeout"),
     "attempt times out after 2 minutes");
  ok(p.state == PAIR_IDLE, "attempt cleared on timeout");
}

static void test_commit_and_code_vectors(void) {
  pairing_t p;
  u8 commit[32];
  char code[8];
  printf("Commitment and six-digit code\n");
  reset_host();
  fake_now = 0;
  for (int i = 0; i < 32; i++) hs_hash[i] = (u8)i;
  next_rand_fill = 32;                     /* nonce_B = 20..3f */
  pairing_init(&p, &HOST);
  pairing_open_window(&p);
  pairing_on_activation(&p, 1);

  unb64(last_commit, commit, sizeof commit);
  {
    u8 want[32], nb[32];
    for (int i = 0; i < 32; i++) nb[i] = (u8)(i + 32);
    paircode_commit(want, nb);
    ok(!memcmp(commit, want, 32), "commit_B matches the reference vector");
  }

  {
    char na[48];
    u8 nonce_a[32];
    for (int i = 0; i < 32; i++) nonce_a[i] = (u8)i;
    b64url_encode(nonce_a, 32, na);
    next_rand_fill = 7;                    /* CPace scalar, any value */
    pairing_on_server_init(&p, na);
  }
  pairing_format_code(p.code_packed, code);
  ok(!strcmp(code, "575-840"), "derived code is 575-840");
  ok(p.state == PAIR_WAIT_SERVER_AUTH, "round advances to wait-auth");
}

/* Full round: the client's tag, wrapped nonce and wrapped PSK are all checked
 * by a real CPace initiator using the same digits. */
static void test_full_round(void) {
  pairing_t p;
  cpace_session server;
  u8 nonce_a[32], scalar[32], peer[32], isk[64], key[32], opened[32];
  u8 kc[64], wn[48], wp[48], psk[32], commit[32];
  char na[48], ya[48], kc_b64[96];
  char code[8];

  printf("Full round against a real CPace server\n");
  reset_host();
  fake_now = 0;
  for (int i = 0; i < 32; i++) hs_hash[i] = (u8)i;
  for (int i = 0; i < 32; i++) nonce_a[i] = (u8)i;
  for (int i = 0; i < 32; i++) scalar[i] = (u8)(0x40 + i);
  b64url_encode(nonce_a, 32, na);

  next_rand_fill = 32;                     /* nonce_B */
  pairing_init(&p, &HOST);
  pairing_open_window(&p);
  pairing_on_activation(&p, 1);
  next_rand_fill = 7;                      /* client CPace scalar */
  pairing_on_server_init(&p, na);
  pairing_format_code(p.code_packed, code);
  ok(!strcmp(code, "575-840"), "code shown to the operator");

  /* Server derives the same code from (h, nonce_A, nonce_B) and starts CPace. */
  {
    char digits[7];
    u8 nb[32];
    for (int i = 0; i < 32; i++) nb[i] = (u8)(i + 32);
    paircode_digits(digits, hs_hash, nonce_a, nb);
    ok(!strcmp(digits, "575840"), "server derives the same digits");
    {
      u8 sid[PAIRCODE_SID_BYTES];
      paircode_sid(sid, hs_hash, 1, 1);
      ok(cpace_start(&server, 1, (const u8 *)digits, 6, NULL, 0,
                     sid, PAIRCODE_SID_BYTES, (const u8 *)"server", 6,
                     scalar) == 0, "server CPace start");
      b64url_encode(server.share, 32, ya);
    }
  }

  pairing_on_server_auth(&p, ya);
  ok(sent_auth == 1 && p.state == PAIR_WAIT_SERVER_CONFIRM,
     "client replies with pake_msg_2");
  unb64(last_share, peer, sizeof peer);
  ok(cpace_derive(&server, peer, (const u8 *)"client", 6) == 0,
     "server derives from the client share");
  cpace_tag(&server, kc);
  b64url_encode(kc, 64, kc_b64);

  next_rand_fill = 0xA0;                   /* new long-term PSK */
  pairing_on_server_confirm(&p, kc_b64);
  ok(sent_confirm == 1 && sent_finalize == 1, "confirm + finalize back-to-back");
  ok(p.state == PAIR_WAIT_SERVER_FINALIZE, "waiting for server/pair-finalize");
  ok(p.code_packed == 0, "code cleared once accepted");

  /* Server verifies the client's MCF tag. */
  ok(unb64(last_kc, kc, sizeof kc) == 64, "client_kc is 64 bytes");
  ok(cpace_verify(&server, kc) == 1, "server verifies client_kc");

  /* Server unwraps nonce_B and checks the commitment opening. */
  cpace_isk(&server, isk);
  ok(unb64(last_wn, wn, sizeof wn) == 48, "wrapped_nonce_B is 48 bytes");
  paircode_wrap_key(key, PAIRCODE_NONCE_WRAP_LABEL, p.sid,
                    PAIRCODE_SID_BYTES, isk);
  ok(paircode_unwrap(key, wn, opened) == 0, "wrapped_nonce_B unwraps");
  paircode_commit(commit, opened);
  {
    u8 sent_commit[32];
    unb64(last_commit, sent_commit, sizeof sent_commit);
    ok(!memcmp(commit, sent_commit, 32), "nonce_B matches commit_B");
  }

  /* Server unwraps the new long-term PSK and compares to what we staged. */
  ok(unb64(last_wp, wp, sizeof wp) == 48, "wrapped_psk is 48 bytes");
  paircode_wrap_key(key, PAIRCODE_PSK_WRAP_LABEL, p.sid,
                    PAIRCODE_SID_BYTES, isk);
  ok(paircode_unwrap(key, wp, psk) == 0, "wrapped_psk unwraps");
  {
    u8 staged[32];
    unb64(last_psk, staged, sizeof staged);
    ok(!memcmp(psk, staged, 32), "staged PSK equals the wrapped PSK");
  }

  pairing_on_finalize_ack(&p);
  ok(p.state == PAIR_IDLE && p.ui_window == 0, "ack closes window and attempt");
}

static void test_wrong_code_retries_then_aborts(void) {
  pairing_t p;
  cpace_session bad;
  u8 nonce_a[32], scalar[32], peer[32], kc[64], sid[PAIRCODE_SID_BYTES];
  char na[48], ya[48], kc_b64[96];
  char code[8];

  printf("Wrong code: retry, same code, then round limit\n");
  reset_host();
  fake_now = 0;
  memset(hs_hash, 0, 32);
  memset(nonce_a, 0, 32);
  for (int i = 0; i < 32; i++) scalar[i] = (u8)(0x40 + i);
  b64url_encode(nonce_a, 32, na);
  paircode_sid(sid, hs_hash, 1, 1);

  next_rand_fill = 32;
  pairing_init(&p, &HOST);
  pairing_open_window(&p);
  pairing_on_activation(&p, 1);
  next_rand_fill = 7;
  pairing_on_server_init(&p, na);
  pairing_format_code(p.code_packed, code);

  /* Server uses the WRONG digits: its tag must not verify. */
  cpace_start(&bad, 1, (const u8 *)"654321", 6, NULL, 0, sid,
              PAIRCODE_SID_BYTES, (const u8 *)"server", 6, scalar);
  b64url_encode(bad.share, 32, ya);
  pairing_on_server_auth(&p, ya);
  unb64(last_share, peer, sizeof peer);
  cpace_derive(&bad, peer, (const u8 *)"client", 6);
  cpace_tag(&bad, kc);
  b64url_encode(kc, 64, kc_b64);

  pairing_on_server_confirm(&p, kc_b64);
  ok(sent_retry == 1 && sent_abort == 0, "wrong code sends client/pair-retry");
  ok(p.round == 2 && p.state == PAIR_WAIT_SERVER_INIT, "round advances");
  {
    char again[8];
    pairing_format_code(p.code_packed, again);
    ok(!strcmp(again, code), "the displayed code is unchanged across rounds");
  }

  /* Retry round must NOT carry nonce_A. */
  pairing_on_server_init(&p, na);
  ok(sent_abort == 1, "nonce_A on a retry round is rejected");

  /* Drive to the round limit. */
  reset_host();
  fake_now = 0;
  next_rand_fill = 32;
  pairing_reset(&p);
  pairing_open_window(&p);
  pairing_on_activation(&p, 1);
  for (int r = 0; r < PAIRCODE_ROUND_LIMIT; r++) {
    char yar[48], kcr[96];
    u8 pr[32], kr[64], sr[PAIRCODE_SID_BYTES];
    cpace_session s;
    paircode_sid(sr, hs_hash, 1, (u32)(r + 1));
    next_rand_fill = 7;
    pairing_on_server_init(&p, r == 0 ? na : NULL);
    cpace_start(&s, 1, (const u8 *)"654321", 6, NULL, 0, sr,
                PAIRCODE_SID_BYTES, (const u8 *)"server", 6, scalar);
    b64url_encode(s.share, 32, yar);
    pairing_on_server_auth(&p, yar);
    unb64(last_share, pr, sizeof pr);
    cpace_derive(&s, pr, (const u8 *)"client", 6);
    cpace_tag(&s, kr);
    b64url_encode(kr, 64, kcr);
    pairing_on_server_confirm(&p, kcr);
  }
  ok(sent_abort == 1 && !strcmp(last_abort, "pairing_code_mismatch"),
     "round limit aborts with pairing_code_mismatch");
  ok(p.window_exhausted == 1 && p.state == PAIR_IDLE, "window exhausted");

  reset_host();
  pairing_on_activation(&p, 2);
  ok(sent_pending == 1 && sent_init == 0, "exhausted window admits no attempt");
}

static void test_cancel(void) {
  pairing_t p;
  printf("Operator cancel\n");
  reset_host();
  fake_now = 0;
  next_rand_fill = 32;
  pairing_init(&p, &HOST);
  pairing_open_window(&p);
  pairing_on_activation(&p, 1);
  pairing_cancel(&p);
  ok(sent_abort == 1 && !strcmp(last_abort, "user_cancelled"),
     "cancel sends user_cancelled");
  ok(p.state == PAIR_IDLE && p.ui_window == 0, "cancel closes the window");
}

int main(void) {
  test_gesture_gating();
  test_window_expiry();
  test_commit_and_code_vectors();
  test_full_round();
  test_wrong_code_retries_then_aborts();
  test_cancel();
  printf("\n%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}