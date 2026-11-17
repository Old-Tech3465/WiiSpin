# Sendspin Wii Player

A [Sendspin](https://www.sendspin-audio.com/) client for the **Nintendo Wii**,
written in C against libogc. Turns a 2006 games console into a sample-accurate
multiroom audio endpoint for [Music Assistant](https://www.music-assistant.io/) —
with the album's track info and a live spectrum analyser on your TV.

Verified on two consoles, synchronised alongside two other speakers.

```
  SENDSPIN  Wii Player 1.0                          [B] Setup & Stats
  ------------------------------------------------------------------------
  NOW PLAYING
    Title     Watermark
    Artist    Enya
    Album     Only Time: The Collection
    Position  0:41 / 2:26  [#####---------------]

    Server    Music Assistant        State  playing
    Status    Playing PCM 16-bit / 48000 Hz / stereo
    Vol  55%      Delay 0 ms  Buf 169 kB  Clk ok

    SPECTRUM  26 bins / 30 Hz  (downbeats)
                                  --  ##       ##
                        --  ##   ##  ##   ##  ##
        ##  ##  ##  ##  ##  ##   ##  ##   ##  ##
    ##  ##  ##  ##  ##  ##  ##   ##  ##   ##  ##  ##

 LOUD [############--------]  BEAT *B  PEAK [**   ]    220 Hz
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
| **Discovery** | mDNS `_sendspin-server._tcp.local` (legacy unicast queries) |
| **Control** | Volume / mute / output delay from Music Assistant *and* the Wiimote |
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
4. It finds your server by mDNS and appears in Music Assistant as `Wii Player`.

To pair properly, press **B** and copy the `SP:0…` token into Music Assistant's
Sendspin pairing screen. With `allow_unpaired=1` it plays without pairing too.

## Configuration — `SD:/apps/sendspin-wii/config.txt`

| Key | Default | Meaning |
|---|---|---|
| `server_url` | `auto` | `auto` = mDNS discovery, or a fixed `ws://host:port/path` |
| `fallback_url` | `ws://10.0.0.100:8927/sendspin` | Used when mDNS finds nothing |
| `player_name` | `Wii Player` | Name shown in Music Assistant |
| `allow_unpaired` | `1` | Accept playback without a long-term pairing |
| `auto_reconnect` | `1` | Retry with exponential backoff (1 s → 60 s) |
| `latency_us` | `4000` | Wii DAC/DMA compensation. **`0` makes MA's delay slider the total delay** |
| `viz_color` | `1` | ANSI colour bars; set `0` for plain ASCII |

Volume, mute and output delay live in `identity.json` alongside the device keys.

## Controls (Wiimote)

| Button | Action |
|---|---|
| **+ / −** | Volume ±5 % |
| **1** | Mute toggle |
| **2** | Write a stats snapshot to the log |
| **A** | Reconnect now (re-runs mDNS) |
| **B** | Switch Player ↔ Setup & Diagnostics |
| **D-pad ← / →** | Output delay ∓/±10 ms (reported back to MA) |
| **D-pad ↑ / ↓** | Wii hardware latency ±250 µs (saved to config) |
| **HOME** | Exit to the Homebrew Channel |

## Calibrating sync

1. Group the Wii with another player and play something with a sharp beat.
2. Use **Music Assistant's delay slider** — changes re-time the buffered audio
   immediately.
3. Fine-tune with **D-pad ↑/↓** (250 µs steps); the value persists.
4. Or set `latency_us=0` and do everything from MA with no hidden offset.

## How it works

- **Clock**: bursts of 8 `client/time` probes every 10 s feed a Kalman filter
  tracking offset and drift, ported from the reference Android client.
- **Scheduling**: the playback timeline is anchored to the *first chunk's*
  timestamp and held until the wall clock reaches it. Each 2 ms DMA block is
  filled frame-by-frame: late frames are dropped, early gaps padded — the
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
- mDNS uses legacy unicast queries; if your network blocks them, set a fixed
  `server_url`.

## Building

CI builds every push with the official devkitPro container:

```yaml
container: devkitpro/devkitppc:20261102
```

Locally, with [devkitPro](https://devkitpro.org/wiki/Getting_Started) installed:

```bash
sh scripts/fetch-deps.sh   # cJSON, Monocypher, SHA-256/SHA-1
make                     # -> sendspin-wii.dol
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
src/mdns.c        legacy-unicast mDNS discovery
src/timefilter.c  Kalman offset/drift filter
src/identity.c    keys, pairings, persisted player state
src/log.c         rotating SD logger, IRQ-safe event ring
```

## Credits & licences

- Protocol: [Sendspin](https://www.sendspin-audio.com/build/spec/) — Open Home Foundation
- [Monocypher](https://monocypher.org/) — CC0 / BSD-2-Clause
- [cJSON](https://github.com/DaveGamble/cJSON) — MIT
- SHA-256/SHA-1 by Brad Conte — public domain
- [devkitPro / libogc](https://github.com/devkitPro/libogc) — zlib-style

Not affiliated with Nintendo or the Open Home Foundation. "Wii" is a trademark
of Nintendo; "Sendspin" is a trademark of the Open Home Foundation.