# Sendspin Wii Player

A [Sendspin](https://www.sendspin-audio.com/) client for the **Nintendo Wii**,
written in C against libogc. Turns a 2006 games console into a sample-accurate
multiroom audio endpoint for [Music Assistant](https://www.music-assistant.io/) —
with track info, a live spectrum analyser on your TV, and a disc-slot light that
fades in time with the music.

Verified on two consoles, synchronised alongside two other speakers.

```
  SENDSPIN  Wii Player 1.6.1                             [B] Menu
  ------------------------------------------------------------------------
  NOW PLAYING
    Title     Orinoco Flow (Sail Away)
    Artist    Enya
    Album     Only Time: The Collection
    Position  1:23 / 4:28 [#####-----------]

    Server    Music Assistant       State  playing
    Group     Living Room
    Vol  55%      Delay 1310 ms   Buf 169 kB   Clk ok
    Playing PCM 16-bit / 48000 Hz / stereo

  SPECTRUM  26 bins / 30 Hz   disc LED on
      ##              ##
      ##      ##      ##      ##
      ##  ##  ##  ##  ##  ##  ##  ##
  ##  ##  ##  ##  ##  ##  ##  ##  ##  ##
  ##  ##  ##  ##  ##  ##  ##  ##  ##  ##  ##
  ##  ##  ##  ##  ##  ##  ##  ##  ##  ##  ##
  ##  ##  ##  ##  ##  ##  ##  ##  ##  ##  ##
 LOUD [############--------]  BEAT *B  PEAK [**   ]    220 Hz
  +/- volume   1 mute   B menu   HOME exit
```

Press **B** for the setup menu:

```
+--------------------------------------------------------------------------+
|  SENDSPIN // SETUP                                                       |
+--------------------------------------------------------------------------+
|                                                                          |
|   > Server & connection                                                  |
|     Pairing                                                              |
|     Audio & sync                                                         |
|     Appearance                                                           |
|     Diagnostics                                                          |
|                                                                          |
|  Server Music Assistant   State playing   Clock ok                       |
|  Vol 55%   Delay 1310 ms   LED on                                        |
|                                                                          |
+--------------------------------------------------------------------------+
|  Up/Down move   A select   B player   HOME exit                          |
+--------------------------------------------------------------------------+
```

## Features

| | |
|---|---|
| **Transport** | Hand-written RFC 6455 WebSocket client over libogc BSD sockets |
| **Encryption** | Noise `KKpsk2_25519_ChaChaPoly_SHA256` (client is the responder) |
| **Pairing** | Six-digit code via CPACE-X25519-SHA512, or the `SP:0…` token; long-term PSKs persisted on SD, key rotation |
| **Audio** | Raw AI DMA double buffer, 48 kHz / 16-bit, mono or stereo |
| **Sync** | Two-state Kalman clock filter (offset + drift), per-frame gating |
| **Roles** | `player@v1`, `metadata@v1`, `visualizer@v1` |
| **Discovery** | mDNS, falling back to a TCP probe of port 8927 |
| **Control** | Volume / mute / output delay from Music Assistant *and* the Wiimote |
| **Interface** | Menu-driven setup, four colour themes, big-digit pairing screen |
| **Disc LED** | Beat-predictive fade, driven by direct GPIO — no third-party blob |
| **Diagnostics** | Rotating SD log, 1 Hz heartbeat, heap + stack high-water marks |

## Requirements

- A Wii with the **Homebrew Channel** installed
- An **SD card** (FAT32)
- **2.4 GHz Wi-Fi, WPA2 or older** — the Wii cannot do 5 GHz or WPA3.
  Configure the connection in the Wii system menu first; libogc uses it.
- A Sendspin server, e.g. Music Assistant with the Sendspin provider enabled

## Install

1. Download `sendspin-wii-v1.6.1.zip` from [Releases](../../releases).
2. Extract to the **root** of your SD card so you get:

```
SD:/apps/sendspin-wii/boot.dol
SD:/apps/sendspin-wii/meta.xml
SD:/apps/sendspin-wii/config.txt
```

3. Launch **Sendspin Wii Player** from the Homebrew Channel.
4. It finds your server and appears in Music Assistant as `Wii Player`.

With `allow_unpaired=1` it plays without pairing too, but pairing is
recommended — see below.

## Pairing

### Six-digit code (recommended)

1. In Music Assistant, choose **Pair device → pairing code** for the Wii.
2. On the Wii press **B**, go to **Pairing**, and select
   **Open pairing window**.
3. Six large digits appear on the TV. Type them into Music Assistant.
4. Done — the Wii is paired and the credential is saved to the SD card.

The code is only revealed after a physical button press on the Wiimote. That
is deliberate: a server can drive this player's display through a role, so it
must not be able to make the Wii show a code the server chose.

The window stays open for five minutes. A wrong code retries with the same
digits, up to 20 attempts. While the window is open the audio is muted and the
disc LED is dark; playback resumes as soon as pairing finishes.

### Long token (fallback)

**B → Pairing → Show the long pairing token** reveals the `SP:0…` token for
60 seconds. Copy it into Music Assistant's Sendspin pairing screen.

Both methods store the same kind of long-term credential. Without pairing,
Sentinel encryption still protects the stream but does not authenticate the
server.

## Configuration — `SD:/apps/sendspin-wii/config.txt`

| Key | Default | Meaning |
|---|---|---|
| `server_url` | `auto` | `auto` = discovery, or a fixed `ws://host:port/path` |
| `fallback_url` | `ws://10.0.0.100:8927/sendspin` | Used when discovery finds nothing; its host is also the discovery hint |
| `player_name` | `Wii Player` | Name shown in Music Assistant |
| `allow_unpaired` | `1` | Accept playback without a long-term pairing |
| `auto_reconnect` | `1` | Retry with exponential backoff (1 s → 60 s) |
| `latency_us` | `4000` | Wii DAC/DMA compensation. **`0` makes MA's delay slider the total delay** |
| `ui_theme` | `green` | `green`, `amber`, `blue` or `mono` — black background, coloured accent |
| `viz_color` | `1` | Colour spectrum bars; set `0` for plain ASCII |
| `disc_light` | `1` | Fade the disc-slot LED in time with the beat |

`latency_us`, `ui_theme`, `viz_color` and `disc_light` are also editable from
the menu. The URLs, `player_name`, `allow_unpaired` and `auto_reconnect` are
file-only.

Volume, mute and output delay live in `identity.json` alongside the device keys.

## Controls (Wiimote)

| Button | Player screen | In the menu |
|---|---|---|
| **+ / −** | Volume ±5 % | Volume ±5 % |
| **1** | Mute toggle | Mute toggle |
| **B** | Open the menu | Back one level |
| **A** | Open the menu | Select the highlighted row |
| **Up / Down** | — | Move the cursor |
| **Left / Right** | — | Change the highlighted value |
| **HOME** | Exit to the Homebrew Channel | Exit |

There are no button combinations. Everything else lives in the menu:

- **Server & connection** — URL, discovery result, credential, roles, IP, reconnect
- **Pairing** — open the window, show the long token, client ID
- **Audio & sync** — volume, mute, output delay, Wii latency, clock status
- **Appearance** — colour theme, spectrum colour, disc LED on/off, LED self-test
- **Diagnostics** — audio and visualizer counters, heap and stack, write stats to the log

While a pairing code is on screen, only volume, mute, **B** (cancel pairing)
and **HOME** do anything.

## Calibrating sync

1. Group the Wii with another player and play something with a sharp beat.
2. Use **Music Assistant's delay slider** — changes re-time the buffered audio
   immediately.
3. Fine-tune under **B → Audio & sync → Wii latency** (250 µs steps); the value
   persists.
4. Or set `latency_us=0` and do everything from MA with no hidden offset.

## Disc-slot LED

The blue slot light **fades up into each beat and down afterwards**, so the
brightness peak lands on the beat rather than lagging behind it.

### How it drives the hardware

The slot LED is **bit 5 of the Hollywood GPIO output register at `0xCD0000C0`**
(the uncached PPC mirror of `0x0D0000C0`). It is a plain binary output — there is
no brightness register. `disc_led.c` does a single interrupt-guarded
read-modify-write of that one bit; every other GPIO is preserved.

Brightness comes from software PWM in a small worker thread we own:
8 steps × 1 ms = an 8 ms period, so a ~125 Hz carrier with no visible flicker.
The thread has an explicit 8 KB canary-checked stack, is created at most once,
and is **stopped and joined** on exit with the pin forced low.

No third-party library and no prebuilt binary are involved. Earlier revisions
used `libwiilight`; see the note below.

### How it times the fade

`disc_led_beat()` timestamps each beat and learns the inter-beat interval with
an exponential moving average, rejecting intervals outside ±35 % of the current
estimate so one dropped beat cannot shift the tempo by an octave. It then
predicts the **next** beat and:

- ramps 0 → full over the **90 ms before** the predicted beat,
- ramps full → 0 over the **200 ms after** the real beat (280 ms on downbeats).

Only **one** beat is predicted ahead. If the real beat misses the prediction by
more than 140 ms it becomes an ordinary decay and disarms; a tempo with no beat
for 1.5 s is forgotten. It never free-runs during silence.

The fade-in needs two beats to measure the interval, so the **first two beats
after you press play still snap** — from the third onward it anticipates.

### Tuning

All at the top of `src/disc_led.c`:

| Want | Change |
|---|---|
| Longer, softer lead-in | `ATTACK_US 90000` → `150000` |
| Longer tail | `DECAY_US 200000` → `300000` |
| Visible flicker at low brightness | `PWM_STEPS 8` → `4` (250 Hz carrier, 4 levels) |

### Not available everywhere

Wii Mini (top-loader), vWii on Wii U, and Dolphin have no controllable slot LED.
Dolphin is detected via `/dev/dolphin` and the feature reports itself unavailable.

### Why not libwiilight?

Earlier revisions linked [libwiilight](https://wiibrew.org/wiki/Libwiilight) by
Cboomf (based on Bool's wiilight demo). The prebuilt `.a` was compiled in 2007
with devkitPPC release 15; it links against the modern toolchain but its worker
thread dies with a Program exception on startup, and it exports no way to stop
that thread. Its software PWM was also being raced by our fade updates, which
latched the LED solid on.

Reading it — and GlowWii — confirmed the register and bit, which is all we needed
to replace it with ~150 lines we fully control. **No code was copied from either
project**; they are credited as mechanism references only.

## How it works

- **Clock**: bursts of 8 `client/time` probes every 10 s feed a Kalman filter
  tracking offset and drift, ported from the reference Android client.
- **Scheduling**: the playback timeline is anchored to the *first chunk's*
  timestamp and **held until the wall clock reaches it**. Each 2 ms DMA block
  is filled frame-by-frame: late frames dropped, early gaps padded — the
  spec's sample deletion/insertion strategy.
- **Visualizer**: the server does the FFT and sends spectrum/loudness/beat/peak
  frames timestamped in its clock domain; the Wii releases them through the
  same filter, so the bars move with what you actually hear. Beat events also
  feed the LED envelope. The bars repaint at ~20 Hz, independently of the
  slower full-screen redraw.
- **Pairing**: CPACE-X25519-SHA512 proves knowledge of the six-digit code
  without revealing it, and derives a strong shared key. The new long-term
  credential is wrapped under that key and only persisted once the server
  acknowledges it.
- **Threading**: audio runs in the AI DMA interrupt, the protocol on an LWP
  thread with a 128 KB stack, the LED PWM on an LWP thread with an 8 KB stack,
  and the UI on the main thread. Both stacks are canary-checked and reported.
  The IRQ never calls stdio or malloc — it posts binary events to a ring.

## Known limitations

- **48 kHz only.** That is the Wii's native DAC rate; the server resamples.
- **Analog output only** (RCA/component). Fine into an amp, not audiophile.
- **~16 W idle** — a Pi Zero uses ~1 W. Not a 24/7 appliance.
- **No CSPRNG.** Homebrew has no OS entropy source, so keys are seeded from
  timebase jitter across VSyncs. Adequate for a LAN player, not bank-grade.
- **Discovery**: libogc rejects UDP `sendto` on this build (`errno=22`), so
  mDNS falls back to a TCP probe of port 8927 — the hint host first, then a
  paced /24 sweep. Port and path are assumed to be the spec defaults.
- **LED** is unavailable on Wii Mini, vWii and Dolphin.
- **Joining a group can wait before audio starts.** Sendspin uses one
  send-ahead for the whole group, equal to the largest any member requests.
  If another player asks for a big lead the Wii inherits it and holds silence
  until the first chunk's timestamp — playing sooner would be out of sync.
  Solo playback starts immediately. Check the other player's
  `required_lead_time_ms` if the wait is long.

## Building

CI builds every push with the official devkitPro container:

```yaml
container: devkitpro/devkitppc:20261102
```

Two host test suites run first and gate the release: the pairing crypto
known-answer vectors, and a full pairing round against a real CPace initiator.
They need nothing but a C compiler.

Locally, with [devkitPro](https://devkitpro.org/wiki/Getting_Started) installed:

```bash
sh scripts/fetch-deps.sh   # cJSON, Monocypher, SHA-256/SHA-1
sh scripts/run-tests.sh    # host known-answer and pairing flow tests
make                       # -> sendspin-wii.dol
```

Tag a release to produce the SD-ready zip:

```bash
git tag v1.6.1 && git push origin v1.6.1
```

There are no vendored binaries. Everything except the four fetched third-party
sources is in `src/`.

## Source layout

```
src/main.c        Wiimote, reconnect, discovery, side effects
src/ui.c          player screen, setup menu, themes, pairing-code screen
src/sendspin.c    protocol state machine (init/hello/activate/stream/pairing)
src/pairing.c     pairing window, rounds and the six-digit code flow
src/cpace.c       CPACE-X25519-SHA512 (draft-irtf-cfrg-cpace-21)
src/f25519.c      GF(2^255-19) arithmetic and the Elligator2 generator map
src/paircode.c    commitment, code derivation, session id, AEAD wrapping
src/hash512.c     SHA-512 and HMAC-SHA-512, in-tree
src/noise.c       Noise KKpsk2 responder + transport ciphers
src/crypto.c      HMAC/HKDF, RFC 8439 AEAD, jitter-seeded DRBG
src/ws.c          RFC 6455 WebSocket client
src/audio.c       AI DMA backend, chunk ring, timeline gating
src/viz.c         visualizer frame ring, peak hold, beat edge counter
src/disc_led.c    direct-GPIO slot LED, beat prediction, PWM worker
src/mdns.c        mDNS + TCP discovery
src/timefilter.c  Kalman offset/drift filter
src/identity.c    keys, pairings, persisted player state
src/log.c         rotating SD logger, IRQ-safe event ring
tests/            host known-answer and pairing flow tests
AGENTS.md         conventions and gotchas for AI coding assistants
```

## Credits & licences

- Protocol: [Sendspin](https://www.sendspin-audio.com/build/spec/) — Open Home Foundation
- [Monocypher](https://monocypher.org/) — CC0 / BSD-2-Clause
- [cJSON](https://github.com/DaveGamble/cJSON) — MIT
- SHA-256/SHA-1 by Brad Conte — public domain
- SHA-512 / HMAC-SHA-512 implemented in-tree from FIPS 180-4 and RFC 2104
- [devkitPro / libogc](https://github.com/devkitPro/libogc) — zlib-style
- GPIO mechanism references (no code used):
  [libwiilight](https://wiibrew.org/wiki/Libwiilight) by Cboomf / Bool's wiilight
  demo, and GlowWii by larsenv (AGPL-3.0)

Not affiliated with Nintendo or the Open Home Foundation. "Wii" is a trademark
of Nintendo; "Sendspin" is a trademark of the Open Home Foundation.