# Sendspin Wii Player

A [Sendspin](https://www.sendspin-audio.com/) client for the **Nintendo Wii**,
written in C against libogc. Turns a 2006 games console into a sample-accurate
multiroom audio endpoint for [Music Assistant](https://www.music-assistant.io/) —
with track info and a live spectrum analyser on your TV.

Verified on two consoles, synchronised alongside two other speakers.

```
  SENDSPIN  Wii Player 1.4                              [B] Setup
  ------------------------------------------------------------------------
  NOW PLAYING
    Title     Orinoco Flow (Sail Away)
    Artist    Enya
    Album     Only Time: The Collection
    Position  1:23 / 4:28 [#####-----------]

    Server    Music Assistant          State  playing
    Group     Living Room
    Vol  55%      Delay 1310 ms   Buf 169 kB   Clk ok
    Playing PCM 16-bit / 48000 Hz / stereo

  SPECTRUM 26 bins/30 Hz  beats 412  disc LED off
                                  --  ##       ##
                        --  ##   ##  ##   ##  ##
                --  ##  ##  ##   ##  ##   ##  ##
        ##  ##  ##  ##  ##  ##   ##  ##   ##  ##
    ##  ##  ##  ##  ##  ##  ##   ##  ##   ##  ##  ##
    ##  ##  ##  ##  ##  ##  ##   ##  ##   ##  ##  ##
    ##  ##  ##  ##  ##  ##  ##   ##  ##   ##  ##  ##
 LOUD [############--------]  BEAT *B  PEAK [**   ]    220 Hz
  +/- vol  1 mute  2 stats  B+2 LED  +&- test  A recon  HOME exit
```

## Features

| | |
|---|---|
| **Transport** | Hand-written RFC 6455 WebSocket client over libogc BSD sockets |
| **Encryption** | Noise `KKpsk2_25519_ChaChaPoly_SHA256` (client is the responder) |
| **Pairing** | `SP:0…` token, long-term PSKs persisted on SD, key rotation |
| **Audio** | Raw AI DMA double buffer, 48 kHz / 16-bit, mono or stereo |
| **Sync** | Two-state Kalman clock filter (offset + drift), per-frame gating |
| **Roles** | `player@v1`, `metadata@v1`, `visualizer@v1` |
| **Discovery** | mDNS, falling back to a TCP probe of port 8927 |
| **Control** | Volume / mute / output delay from Music Assistant *and* the Wiimote |
| **Disc LED** | Optional beat-synced slot-light pulsing via libwiilight |
| **Diagnostics** | Rotating SD log, 1 Hz heartbeat, heap + stack high-water marks |

## Requirements

- A Wii with the **Homebrew Channel** installed
- An **SD card** (FAT32)
- **2.4 GHz Wi-Fi, WPA2 or older** — the Wii cannot do 5 GHz or WPA3.
  Configure the connection in the Wii system menu first; libogc uses it.
- A Sendspin server, e.g. Music Assistant with the Sendspin provider enabled

## Install

1. Download `sendspin-wii-v1.0.zip` from [Releases](../../releases).
2. Extract to the **root** of your SD card so you get:
   ```
   SD:/apps/sendspin-wii/boot.dol
   SD:/apps/sendspin-wii/meta.xml
   SD:/apps/sendspin-wii/config.txt
   ```
3. Launch **Sendspin Wii Player** from the Homebrew Channel.
4. It finds your server and appears in Music Assistant as `Wii Player`.

To pair properly, press **B** and copy the `SP:0…` token into Music Assistant's
Sendspin pairing screen. With `allow_unpaired=1` it plays without pairing too.

## Configuration — `SD:/apps/sendspin-wii/config.txt`

| Key | Default | Meaning |
|---|---|---|
| `server_url` | `auto` | `auto` = discovery, or a fixed `ws://host:port/path` |
| `fallback_url` | `ws://10.0.0.100:8927/sendspin` | Used when discovery finds nothing; its host is also the discovery hint |
| `player_name` | `Wii Player` | Name shown in Music Assistant |
| `allow_unpaired` | `1` | Accept playback without a long-term pairing |
| `auto_reconnect` | `1` | Retry with exponential backoff (1 s → 60 s) |
| `latency_us` | `4000` | Wii DAC/DMA compensation. **`0` makes MA's delay slider the total delay** |
| `viz_color` | `1` | ANSI colour bars; set `0` for plain ASCII |
| `disc_light` | `0` | Pulse the disc-slot LED on the beat. See below |

Volume, mute and output delay live in `identity.json` alongside the device keys.

## Controls (Wiimote)

| Button | Action |
|---|---|
| **+ / −** | Volume ±5 % |
| **1** | Mute toggle |
| **2** | Write a stats snapshot to the log |
| **A** | Reconnect now (re-runs discovery) |
| **B** | Switch Player ↔ Setup & Diagnostics |
| **Hold B, tap 2** | Disc-slot LED beat pulsing on/off (saved to config) |
| **Hold +, tap −** | Disc-slot LED self-test: 1 s full brightness |
| **D-pad ← / →** | Output delay ∓/±10 ms (reported back to MA) |
| **D-pad ↑ / ↓** | Wii hardware latency ±250 µs (saved to config) |
| **HOME** | Exit to the Homebrew Channel |

## Calibrating sync

1. Group the Wii with another player and play something with a sharp beat.
2. Use **Music Assistant's delay slider** — changes re-time the buffered audio
   immediately.
3. Fine-tune with **D-pad ↑/↓** (250 µs steps); the value persists.
4. Or set `latency_us=0` and do everything from MA with no hidden offset.

## Disc-slot LED (optional)

The blue slot light can pulse on the beat: 170/255 brightness on normal beats,
255/255 on downbeats, fading over 200 ms. It uses
[libwiilight](https://wiibrew.org/wiki/Libwiilight) by Cboomf (Beta 1), based on
Bool's wiilight demo.

**It is off by default, deliberately.** The prebuilt `libwiilight.a` was
compiled in 2007 with devkitPPC release 15 (GCC 4.2.3). Its symbol table shows
it calls `LWP_CreateThread` and `nanosleep`, and exports no way to stop that
thread. The stack size is baked into the binary and unknown. So:

- `WIILIGHT_Init()` is only called when you opt in, and is idempotent — the
  worker thread can never be started twice.
- Enable it with **hold B, tap 2**, or set `disc_light=1`.
- Verify with **hold +, tap −** before playing music. The log records
  `SetLevel(255) -> N, GetLevel() = N`, so a dark LED is diagnosable.
- All LED calls run on the main thread. They go through IOS IPC and may block,
  so they are never made from the audio DMA interrupt.

Not available on Wii Mini, vWii or Dolphin — no controllable slot LED.

### Enabling it in your own build

Commit these two files (they are **not** fetched by `fetch-deps.sh`):

```
vendor/wiilight/wiilight.h
vendor/wiilight/libwiilight.a
```

`make wiilight-status` reports detection. A local devkitPro install
(`libogc/include/wiilight.h` + `libogc/lib/wii/libwiilight.a`) also works.
Without either, the project still builds and the LED code compiles to stubs.

## How it works

- **Clock**: bursts of 8 `client/time` probes every 10 s feed a Kalman filter
  tracking offset and drift, ported from the reference Android client.
- **Scheduling**: the playback timeline is anchored to the *first chunk's*
  timestamp and **held until the wall clock reaches it**. Each 2 ms DMA block
  is filled frame-by-frame: late frames dropped, early gaps padded — the
  spec's sample deletion/insertion strategy.
- **Visualizer**: the server does the FFT and sends spectrum/loudness/beat/peak
  frames timestamped in its clock domain; the Wii releases them through the
  same filter, so the bars move with what you actually hear.
- **Threading**: audio runs in the AI DMA interrupt, the protocol on an LWP
  thread with a 128 KB stack (canary-checked), the UI on the main thread. The
  IRQ never calls stdio or malloc — it posts binary events to a ring.

## Known limitations

- **48 kHz only.** That is the Wii's native DAC rate; the server resamples.
- **Analog output only** (RCA/component). Fine into an amp, not audiophile.
- **~16 W idle** — a Pi Zero uses ~1 W. Not a 24/7 appliance.
- **No CSPRNG.** Homebrew has no OS entropy source, so keys are seeded from
  timebase jitter across VSyncs. Adequate for a LAN player, not bank-grade.
- **Discovery**: libogc rejects UDP `sendto` on this build (`errno=22`), so
  mDNS falls back to a TCP probe of port 8927 — the hint host first, then a
  paced /24 sweep. Port and path are assumed to be the spec defaults.

## Building

CI builds every push with the official devkitPro container:

```yaml
container: devkitpro/devkitppc:20261102
```

Locally, with [devkitPro](https://devkitpro.org/wiki/Getting_Started) installed:

```bash
sh scripts/fetch-deps.sh   # cJSON, Monocypher, SHA-256/SHA-1
make wiilight-status       # is the disc LED available?
make                       # -> sendspin-wii.dol
```

Tag a release to produce the SD-ready zip:

```bash
git tag v1.0 && git push origin v1.0
```

## Source layout

```
src/main.c        console UI, Wiimote, reconnect, discovery
src/sendspin.c    protocol state machine (init/hello/activate/stream/pairing)
src/noise.c       Noise KKpsk2 responder + transport ciphers
src/crypto.c      HMAC/HKDF, RFC 8439 AEAD, jitter-seeded DRBG
src/ws.c          RFC 6455 WebSocket client
src/audio.c       AI DMA backend, chunk ring, timeline gating
src/viz.c         visualizer frame ring, peak hold, flashes
src/disc_led.c    libwiilight wrapper, beat envelope, self-test
src/mdns.c        mDNS + TCP discovery
src/timefilter.c  Kalman offset/drift filter
src/identity.c    keys, pairings, persisted player state
src/log.c         rotating SD logger, IRQ-safe event ring
vendor/wiilight/  prebuilt libwiilight (committed, optional)
```

## Credits & licences

- Protocol: [Sendspin](https://www.sendspin-audio.com/build/spec/) — Open Home Foundation
- [Monocypher](https://monocypher.org/) — CC0 / BSD-2-Clause
- [cJSON](https://github.com/DaveGamble/cJSON) — MIT
- SHA-256/SHA-1 by Brad Conte — public domain
- [libwiilight](https://wiibrew.org/wiki/Libwiilight) by Cboomf, from Bool's wiilight demo
- [devkitPro / libogc](https://github.com/devkitPro/libogc) — zlib-style

Not affiliated with Nintendo or the Open Home Foundation. "Wii" is a trademark
of Nintendo; "Sendspin" is a trademark of the Open Home Foundation.
