/* Host-side known-answer tests for the pairing crypto.
 *
 * Vectors are transcribed from the working SendspinLegacy Android client
 * (ProtocolEncodingTest.java), which is verified against Music Assistant.
 * Nothing here runs on the Wii; CI gates on it before the DOL is built. */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "cpace.h"
#include "paircode.h"
#include "hash512.h"
#include "crypto.h"

static int failures;
static int checks;

static void ok(int cond, const char *name) {
  checks++;
  if (cond) {
    printf("  ok   %s\n", name);
  } else {
    printf("  FAIL %s\n", name);
    failures++;
  }
}

static size_t unhex(const char *s, u8 *out, size_t cap) {
  size_t n = strlen(s) / 2;
  if (n > cap) { printf("vector too long\n"); exit(2); }
  for (size_t i = 0; i < n; i++) {
    unsigned v;
    sscanf(s + 2 * i, "%2x", &v);
    out[i] = (u8)v;
  }
  return n;
}

static void hex(const u8 *p, size_t n, char *out) {
  static const char D[] = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) {
    out[2*i]   = D[p[i] >> 4];
    out[2*i+1] = D[p[i] & 15];
  }
  out[2*n] = 0;
}

static void eq_hex(const u8 *p, size_t n, const char *want, const char *name) {
  char got[512];
  hex(p, n, got);
  if (strcmp(got, want)) {
    printf("       want %s\n       got  %s\n", want, got);
    ok(0, name);
  } else {
    ok(1, name);
  }
}

static void ramp(u8 *p, size_t n, u8 start) {
  for (size_t i = 0; i < n; i++) p[i] = (u8)(start + i);
}

/* ---- scalars shared by the CPace vectors ---- */
#define SCALAR_A "21B4F4BD9E64ED355C3EB676A28EBEDAF6D8F17BDC365995B319097153044080"
#define SCALAR_B "848B0779FF415F0AF4EA14DF9DD1D3C29AC41D836C7808896C4EBA19C51AC40A"

static void test_sha512(void) {
  u8 d[64];
  printf("SHA-512 / HMAC-SHA-512\n");
  hash512((const u8*)"abc", 3, d);
  eq_hex(d, 64,
    "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
    "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
    "SHA-512(\"abc\")");

  hmac_sha512((const u8*)"Jefe", 4,
              (const u8*)"what do ya want for nothing?", 28, d);
  eq_hex(d, 64,
    "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea250554"
    "9758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737",
    "HMAC-SHA-512 RFC 4231 case 2");
}

static void test_draft_kat(void) {
  u8 prs[16], ci[64], sid[64], ya[32], yb[32], ada[8], adb[8];
  size_t prs_n = unhex("50617373776F7264", prs, sizeof prs);
  size_t ci_n  = unhex("0B415F696E69746961746F720B425F726573706F6E646572", ci, sizeof ci);
  size_t sid_n = unhex("7E4B4791D6A8EF019B936C79FB7F2C57", sid, sizeof sid);
  size_t ada_n = unhex("414461", ada, sizeof ada);
  size_t adb_n = unhex("414462", adb, sizeof adb);
  unhex(SCALAR_A, ya, 32);
  unhex(SCALAR_B, yb, 32);

  cpace_session a, b;
  printf("CPace draft-21 G_25519 known answer\n");
  ok(cpace_start(&a, 1, prs, prs_n, ci, ci_n, sid, sid_n, ada, ada_n, ya) == 0,
     "initiator start");
  ok(cpace_start(&b, 0, prs, prs_n, ci, ci_n, sid, sid_n, adb, adb_n, yb) == 0,
     "responder start");

  eq_hex(a.share, 32,
    "1d13c89278cdadd826f6d8d7f887701430f8380ddc17611cdd6dc989ce0c9f32", "Ya");
  eq_hex(b.share, 32,
    "248cccf6d5cdc3646f0ad593f9e6cef4e69d4945f8372e623512ecea32185623", "Yb");

  ok(cpace_derive(&a, b.share, adb, adb_n) == 0, "initiator derive");
  ok(cpace_derive(&b, a.share, ada, ada_n) == 0, "responder derive");

  const char *isk =
    "6e19b875f7a561d6b3ca3dbb9ef42ac55de3e717881018204b8922b4d5e53bb2"
    "aa82c300bea7b65d2b671da71922ddf6472301b79bc270adfa8bf413285f2263";
  u8 ia[64], ib[64], ta[64], tb[64];
  cpace_isk(&a, ia);
  cpace_isk(&b, ib);
  eq_hex(ia, 64, isk, "initiator ISK");
  eq_hex(ib, 64, isk, "responder ISK");

  cpace_tag(&a, ta);
  cpace_tag(&b, tb);
  ok(cpace_verify(&a, tb) == 1, "initiator verifies Tb");
  ok(cpace_verify(&b, ta) == 1, "responder verifies Ta");
}

static void test_sendspin_round(void) {
  u8 h[32], sid[61], ya[32], yb[32];
  ramp(h, 32, 0);
  paircode_sid(sid, h, 1, 1);
  unhex(SCALAR_A, ya, 32);
  unhex(SCALAR_B, yb, 32);

  const u8 *server = (const u8*)"server";
  const u8 *client = (const u8*)"client";
  const u8 *prs    = (const u8*)"123456";

  printf("CPace Sendspin round (sid = pakeSid(00..1f, 1, 1))\n");
  eq_hex(sid, 61,
    "73656e647370696e2d706169722d70616b652d7631000102030405060708090a0b0c0d0e0f"
    "101112131415161718191a1b1c1d1e1f0000000100000001", "sid bytes");

  cpace_session a, b;
  cpace_start(&a, 1, prs, 6, NULL, 0, sid, 61, server, 6, ya);
  cpace_start(&b, 0, prs, 6, NULL, 0, sid, 61, client, 6, yb);

  eq_hex(a.share, 32,
    "f9d7b986ca6fba456802afcc8eba9e61bb6c00a81c9a8948b3a5ddb2da438230", "Ya");
  eq_hex(b.share, 32,
    "c8e8d78dd4d9700b09762303033d1818a41202b5f4a706252ea995b50d50e80e", "Yb");

  cpace_derive(&a, b.share, client, 6);
  cpace_derive(&b, a.share, server, 6);

  u8 isk[64], ta[64], tb[64];
  cpace_isk(&b, isk);
  eq_hex(isk, 64,
    "e492325f6c8a1b24de08438823df454031a2a34254ed8e5306dbbb62845085f5"
    "1aede23f8960d16e199d0c58e83aeb683714dfb4bc8e7f4a0fcb0899afa8ba6a", "ISK");

  cpace_tag(&a, ta);
  cpace_tag(&b, tb);
  eq_hex(ta, 64,
    "f49341debb25a00e3e3ca4c1646c7a4e502c9e82f0d8ba62fedb717fdab7634f"
    "b8fb7c226eccfa26492829284d701d4e7fb0aeaf5b71006229009a1ab2a79e15", "Ta");
  eq_hex(tb, 64,
    "28f6b770963badae78f4e84187c40c1c65098d037a7762f11bdb76f0928c13f0"
    "7ba6a259da61da8bf7e3c25a6c8a2bd374c1b9219e70e44dca67a88a01f53b9a", "Tb");

  ok(cpace_verify(&b, ta) == 1, "responder verifies Ta");
  ok(cpace_verify(&a, tb) == 1, "initiator verifies Tb");

  /* A responder using the wrong code must not verify the server's tag. */
  cpace_session w;
  cpace_start(&w, 0, (const u8*)"654321", 6, NULL, 0, sid, 61, client, 6, yb);
  cpace_derive(&w, a.share, server, 6);
  ok(cpace_verify(&w, ta) == 0, "wrong code rejected");
}

static void test_long_sid(void) {
  u8 sid[200], ya[32], yb[32];
  memset(sid, 0x5A, sizeof sid);
  unhex(SCALAR_A, ya, 32);
  unhex(SCALAR_B, yb, 32);

  printf("CPace long sid (multi-byte LEB128 prefixes)\n");
  cpace_session a, b;
  cpace_start(&a, 1, (const u8*)"123456", 6, NULL, 0, sid, sizeof sid,
              (const u8*)"server", 6, ya);
  cpace_start(&b, 0, (const u8*)"123456", 6, NULL, 0, sid, sizeof sid,
              (const u8*)"client", 6, yb);
  cpace_derive(&a, b.share, (const u8*)"client", 6);
  cpace_derive(&b, a.share, (const u8*)"server", 6);

  u8 isk[64], ta[64];
  cpace_isk(&b, isk);
  eq_hex(isk, 64,
    "99a468a786e73fa30408a460c8e03b294268ab34c9916f42e60f44041ec186a"
    "1be078284a3975b05fedc90ca4ee42eb16bd05dbeb6997da66a9213db4e7f965b",
    "ISK with 200-byte sid");
  cpace_tag(&b, ta);
  ok(cpace_verify(&a, ta) == 1, "initiator verifies");
}

static void test_rejections(void) {
  u8 sid[61], h[32], scalar[32], zero[32];
  ramp(h, 32, 0);
  ramp(scalar, 32, 7);
  memset(zero, 0, sizeof zero);
  paircode_sid(sid, h, 1, 1);

  printf("CPace rejection paths\n");
  cpace_session b;
  cpace_start(&b, 0, (const u8*)"123456", 6, NULL, 0, sid, 61,
              (const u8*)"client", 6, scalar);
  ok(cpace_derive(&b, zero, (const u8*)"server", 6) < 0,
     "low-order peer share rejected");

  cpace_session r;
  cpace_start(&r, 0, (const u8*)"123456", 6, NULL, 0, sid, 61,
              (const u8*)"same", 4, scalar);
  ok(cpace_derive(&r, r.share, (const u8*)"same", 4) == 0, "reflection derive");
  u8 t[64];
  cpace_tag(&r, t);
  ok(cpace_verify(&r, t) == 0, "reflection rejected");
}

static void test_paircode(void) {
  u8 h[32], na[32], nb[32], commit[32], sid[61];
  ramp(h, 32, 0);
  ramp(na, 32, 0);
  ramp(nb, 32, 32);

  printf("Pairing code derivation and wrapping\n");
  char digits[7];
  paircode_digits(digits, h, na, nb);
  ok(!strcmp(digits, "575840"), "six digits = 575840");

  paircode_commit(commit, nb);
  eq_hex(commit, 32,
    "61412db5f73a8110347d5df6d156121a37b3b23c35198c6e875dcf586b8ba6e5",
    "commit_B");

  paircode_sid(sid, h, 1, 1);
  u8 isk[64];
  unhex("e492325f6c8a1b24de08438823df454031a2a34254ed8e5306dbbb62845085f5"
        "1aede23f8960d16e199d0c58e83aeb683714dfb4bc8e7f4a0fcb0899afa8ba6a",
        isk, 64);

  u8 pk[32], nk[32];
  paircode_wrap_key(pk, PAIRCODE_PSK_WRAP_LABEL, sid, 61, isk);
  paircode_wrap_key(nk, PAIRCODE_NONCE_WRAP_LABEL, sid, 61, isk);
  eq_hex(pk, 32,
    "a881638030d08c8adb4525e1b019e86622c2d41a434624de9bce8fc1c6591688",
    "psk wrap key");
  eq_hex(nk, 32,
    "97a4e5a81490ee53e18606e9418fb59f956a5258b69fe71f772cb72a7283a8df",
    "nonce wrap key");

  u8 psk[32], wrapped[48], back[32];
  ramp(psk, 32, 0);
  ok(paircode_wrap(pk, psk, wrapped) == 48, "wrap returns 48 bytes");
  eq_hex(wrapped, 48,
    "c153661737235b0a7ce3c0b8bf58c25bec53e3199ccf2ad856d34b720cc0661e"
    "d6f4775856d0d1d88b47c883dae47c19", "wrapped psk");
  ok(paircode_unwrap(pk, wrapped, back) == 0 && !memcmp(back, psk, 32),
     "unwrap round trip");

  wrapped[47] ^= 1;
  ok(paircode_unwrap(pk, wrapped, back) < 0, "tampered wrap rejected");
}

int main(void) {
  test_sha512();
  test_draft_kat();
  test_sendspin_round();
  test_long_sid();
  test_rejections();
  test_paircode();
  printf("\n%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}