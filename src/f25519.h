#ifndef F25519_H
#define F25519_H

#include "common.h"

/* Arithmetic in GF(2^255 - 19), used only by the CPace Elligator2 generator
 * map. Eight 32-bit limbs, little endian. PPC32 has no __int128, so every
 * product is accumulated in u64.
 *
 * This runs once per pairing round, never on the audio path. */

/* Elligator2 (Z=2, A=486662, B=1) to a Curve25519 u-coordinate.
 * repr is a 32-byte little-endian representative; bit 255 is ignored. */
void f25519_elligator2(u8 out[32], const u8 repr[32]);

#endif