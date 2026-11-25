#include "f25519.h"

typedef u32 fe[8];

/* p - 2 = 2^255 - 21, little endian. Fermat inversion exponent. */
static const u8 EXP_INV[32] = {
  0xEB,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
  0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
  0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
  0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x7F
};

/* (p - 1) / 2 = 2^254 - 10, little endian. Legendre exponent. */
static const u8 EXP_LEGENDRE[32] = {
  0xF6,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
  0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
  0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
  0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x3F
};

static const fe FE_ZERO = {0,0,0,0,0,0,0,0};
static const fe FE_ONE  = {1,0,0,0,0,0,0,0};
static const fe FE_A    = {486662,0,0,0,0,0,0,0};
static const fe FE_A2   = {243331,0,0,0,0,0,0,0};   /* A / 2, exact */

static void fe_copy(fe r, const fe a) {
  for (int i = 0; i < 8; i++) r[i] = a[i];
}

/* r holds a value below 2^256. Reduce it into [0, p). */
static void fe_canon(fe r) {
  /* Fold bit 255 down twice: 2^255 == 19 (mod p). */
  for (int pass = 0; pass < 2; pass++) {
    u32 hi = r[7] >> 31;
    r[7] &= 0x7FFFFFFFu;
    u64 c = 19u * hi;
    for (int i = 0; i < 8; i++) {
      u64 cur = (u64)r[i] + c;
      r[i] = (u32)cur;
      c = cur >> 32;
    }
  }
  /* r < 2^255. Subtract p exactly when r >= p, i.e. when r + 19 >= 2^255. */
  fe t;
  u64 c = 19;
  for (int i = 0; i < 8; i++) {
    u64 cur = (u64)r[i] + c;
    t[i] = (u32)cur;
    c = cur >> 32;
  }
  u32 ge = (t[7] >> 31) & 1u;
  t[7] &= 0x7FFFFFFFu;
  u32 mask = (u32)0 - ge;
  for (int i = 0; i < 8; i++) r[i] = (r[i] & ~mask) | (t[i] & mask);
}

static void fe_frombytes(fe r, const u8 b[32]) {
  for (int i = 0; i < 8; i++) {
    r[i] = (u32)b[4*i] | ((u32)b[4*i+1] << 8) |
           ((u32)b[4*i+2] << 16) | ((u32)b[4*i+3] << 24);
  }
  r[7] &= 0x7FFFFFFFu;      /* 255-bit field: ignore the unused top bit */
  fe_canon(r);
}

static void fe_tobytes(u8 b[32], const fe a) {
  fe t;
  fe_copy(t, a);
  fe_canon(t);
  for (int i = 0; i < 8; i++) {
    b[4*i]   = (u8)t[i];
    b[4*i+1] = (u8)(t[i] >> 8);
    b[4*i+2] = (u8)(t[i] >> 16);
    b[4*i+3] = (u8)(t[i] >> 24);
  }
}

static void fe_add(fe r, const fe a, const fe b) {
  fe t;
  u64 c = 0;
  for (int i = 0; i < 8; i++) {
    u64 cur = (u64)a[i] + b[i] + c;
    t[i] = (u32)cur;
    c = cur >> 32;
  }
  /* c is 0 or 1 and stands for 2^256 == 38 (mod p). */
  c *= 38u;
  for (int i = 0; i < 8; i++) {
    u64 cur = (u64)t[i] + c;
    t[i] = (u32)cur;
    c = cur >> 32;
  }
  fe_canon(t);
  fe_copy(r, t);
}

static void fe_sub(fe r, const fe a, const fe b) {
  static const fe P = {
    0xFFFFFFEDu,0xFFFFFFFFu,0xFFFFFFFFu,0xFFFFFFFFu,
    0xFFFFFFFFu,0xFFFFFFFFu,0xFFFFFFFFu,0x7FFFFFFFu
  };
  fe t;
  s64 borrow = 0;
  for (int i = 0; i < 8; i++) {
    s64 cur = (s64)a[i] - (s64)b[i] - borrow;
    t[i] = (u32)cur;
    borrow = (cur < 0) ? 1 : 0;
  }
  if (borrow) {
    u64 c = 0;
    for (int i = 0; i < 8; i++) {
      u64 cur = (u64)t[i] + P[i] + c;
      t[i] = (u32)cur;
      c = cur >> 32;
    }
  }
  fe_canon(t);
  fe_copy(r, t);
}

static void fe_mul(fe r, const fe a, const fe b) {
  u64 t[16];
  for (int i = 0; i < 16; i++) t[i] = 0;

  /* Schoolbook. Each accumulator stays below 2^32, and the running
   * sum fits u64 exactly: (2^32-1)^2 + 2*(2^32-1) = 2^64 - 1. */
  for (int i = 0; i < 8; i++) {
    u64 carry = 0;
    for (int j = 0; j < 8; j++) {
      u64 cur = t[i+j] + (u64)a[i] * b[j] + carry;
      t[i+j] = cur & 0xFFFFFFFFu;
      carry = cur >> 32;
    }
    t[i+8] = carry;
  }

  /* Fold the high half: 2^256 == 38 (mod p). */
  fe lo;
  u64 c = 0;
  for (int i = 0; i < 8; i++) {
    u64 cur = t[i] + 38u * t[i+8] + c;
    lo[i] = (u32)cur;
    c = cur >> 32;
  }
  /* Three fixed passes drain the remaining carry; after the third it is 0. */
  for (int pass = 0; pass < 3; pass++) {
    u64 add = 38u * c;
    c = 0;
    for (int i = 0; i < 8; i++) {
      u64 cur = (u64)lo[i] + add;
      lo[i] = (u32)cur;
      add = cur >> 32;
    }
    c = add;
  }
  fe_canon(lo);
  fe_copy(r, lo);
}

/* r = a when cond is 1, unchanged when cond is 0. */
static void fe_cmov(fe r, const fe a, u32 cond) {
  u32 mask = (u32)0 - (cond & 1u);
  for (int i = 0; i < 8; i++) r[i] = (r[i] & ~mask) | (a[i] & mask);
}

/* Fixed 256-step square-and-multiply; the multiply always happens and is
 * selected conditionally, so the exponent is not leaked through timing. */
static void fe_pow(fe r, const fe a, const u8 exp[32]) {
  fe acc;
  fe_copy(acc, FE_ONE);
  for (int i = 255; i >= 0; i--) {
    fe_mul(acc, acc, acc);
    fe t;
    fe_mul(t, acc, a);
    fe_cmov(acc, t, (u32)((exp[i >> 3] >> (i & 7)) & 1u));
  }
  fe_copy(r, acc);
}

void f25519_elligator2(u8 out[32], const u8 repr[32]) {
  fe r, r2, two_r2, denom, inv, v, v2, v3, av2, rhs, eps, t1, ome, t2, x;

  fe_frombytes(r, repr);
  fe_mul(r2, r, r);
  fe_add(two_r2, r2, r2);              /* Z = 2 */
  fe_add(denom, FE_ONE, two_r2);

  fe_pow(inv, denom, EXP_INV);         /* inv0: maps 0 to 0 */
  fe_mul(v, FE_A, inv);
  fe_sub(v, FE_ZERO, v);               /* v = -A / (1 + 2r^2) */

  fe_mul(v2, v, v);
  fe_mul(v3, v2, v);
  fe_mul(av2, FE_A, v2);
  fe_add(rhs, v3, av2);
  fe_add(rhs, rhs, v);                 /* v^3 + A v^2 + v */

  fe_pow(eps, rhs, EXP_LEGENDRE);      /* 1, p-1 or 0 */

  fe_mul(t1, eps, v);
  fe_sub(ome, FE_ONE, eps);
  fe_mul(t2, ome, FE_A2);
  fe_sub(x, t1, t2);                   /* eps*v - (1-eps)*A/2 */

  fe_tobytes(out, x);
}