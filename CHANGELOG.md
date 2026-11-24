# Changelog

## v1.5 — 2026-11-24

Verified on two original Wii consoles, synchronised alongside other Sendspin
players. Supersedes the v1.0 development build.

### Disc-slot LED
- Replaced the prebuilt 2007 `libwiilight.a` with an **in-tree direct-GPIO
  backend**. The slot LED is bit 5 of the Hollywood GPIO output register at
  `0xCD0000C0`; no third-party binary is linked any more.
- The LED now **fades into the beat** rather than snapping on at it. The
  inter-beat interval is learned with an exponential moving average
  (rejecting intervals outside ±35 % so a dropped beat cannot shift the
  tempo), the next beat is predicted, and brightness ramps up over the
  90 ms before it and decays over the 200 ms after — 280 ms on downbeats.
- Only **one** beat is predicted ahead. A prediction that misses by more
  than 140 ms becomes an ordinary decay and disarms; a tempo with no beat
  for 1.5 s is forgotten. It never pulses during silence.
- Brightness is software PWM (8 steps × 1 ms, ~125 Hz carrier) on our own
  LWP thread with an explicit 8 KB canary-checked stack, stopped and joined
  on exit with the pin forced low.
- Removed the on-screen beat counter, which was debug-only.

### Fixes
- libwiilight detection was silently lost in the `build/` sub-make because
  the wildcard path was relative, so the LED compiled to stubs while the
  build banner claimed it was built in. All detection is gone now.
- The visualizer `late` counter is shown on the Setup page, in the stats
  dump and in the heartbeat, so silently discarded frames are visible.
- Warning-free build: bounded `snprintf` precisions in `position_line`,
  split misleading-indentation statements in `noise.c`, length guard in
  `noise_seal`.
- Reported `software_version` is now 1.5 (was hardcoded 1.0).

### Packaging
- Homebrew Channel metadata bumped to 1.5 with the current control scheme.
- `disc_light` defaults to 1.
- The release zip includes `README.md` alongside `boot.dol`, `meta.xml`
  and `config.txt`.

### Known limitations
- 48 kHz / 16-bit analog output only; the server resamples.
- No controllable slot LED on Wii Mini, vWii or Dolphin.
- UDP `sendto` fails on this libogc build (`errno=22`), so discovery falls
  back to a TCP probe of port 8927 — port and path assumed to be the spec
  defaults.
- Keys are seeded from timebase jitter across VSyncs. Adequate for a LAN
  player, not a certified CSPRNG.
- ~16 W idle. Not a 24/7 appliance.