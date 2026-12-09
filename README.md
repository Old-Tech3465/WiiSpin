# WiiSpin

![WiiSpin](images/wiispin.svg)

**A Sendspin player for the Nintendo Wii.** Homebrew C on libogc — turns a Wii into a
clock-synced multi-room speaker, with a spectrum on the TV and the disc-slot LED
pulsing on the beat.

PCM 48 kHz / 16-bit · mono or stereo · roles: `player@v1`, `metadata@v1`,
`visualizer@v1`, `controller@v1`, `artwork@v1`, `color@v1`

> **AI-generated code, tested by me.** The code here was written with AI assistance,
> then reviewed, built and run on two real Wiis and in Dolphin by me. It is not
> certified, audited, or official anything — use it at your own risk.
>
> **Not tested on Wii U (vWii).** It might work, it might not.
>
> **Dolphin is verified working** — playback, sync, metadata, artwork and the
> Modern UI all run correctly in the emulator. There is no slot LED there, and
> the emulator's host networking can add jitter that real hardware does not see.
> If you are already on a PC, an
> [official Sendspin client](https://github.com/Sendspin) will still serve you
> better natively; Dolphin is for development and testing.

### On-screen interface

Modern mode is the default: a GX-rendered player screen with blurred album art,
playback status, transport controls and a draggable seek bar. Everything is
driven by the Wiimote pointer or the D-pad. Choose **Retro** in
**B → Appearance → UI mode** for the original text-console interface.

The pointer has three poses: **pointing** when idle, a **closed grip** while you
hold **A**, and an **open palm** over something draggable like the playback bar.
It rotates with the remote and mirrors near the screen edges.

**This is a Modern-mode screenshot:**

![Modern-mode](images/Modern-now-playing.png)


**This is a Retro-mode character mock-up, not a screenshot:**

```text
  WiiSpin 1.8.0                                           [B] Menu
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
  B setup   HOME exit menu   Use Setup > Playback Controls
```



## What it does

- Encrypted Sendspin connection (Noise `KKpsk2_25519_ChaChaPoly_SHA256` inside plain `ws://`).
- Sample-accurate playback via raw AI DMA, scheduled against a Kalman clock filter (offset + drift).
- Modern GX interface with selectable Retro mode, seven colour themes plus an **auto theme** that derives the accent from the album artwork via `color@v1`, and blurred album artwork.
- Now playing: title / artist / album, live position bar, group and playback state.
- Playback controls and a draggable seek bar, gated by what the server advertises.
- **Adjustable playback buffer** so short Wi-Fi dropouts are absorbed instead of heard.
- **Screen calibration** for TVs that overscan — a full-edge test pattern you adjust until it fits.
- Every setting changeable on screen; no text-file editing needed.
- 26-bin mel spectrum, loudness bar, beat indicator, dominant-frequency readout.
- Disc-slot LED beat lighting with tempo learning, so it peaks *on* the beat.
- Six-digit pairing code (CPace255 PAKE), saved to SD.
- Screen sleep with a drifting, beat-flashing Now Playing screensaver in
  Modern mode (Retro blanks); playback is never interrupted.
- Rotating SD log with a 1 Hz heartbeat for debugging.

## What you need

- A Wii that runs homebrew, a FAT32 SD card, a Wiimote, stereo audio out.
- Music Assistant with the Sendspin provider on, or any Sendspin server on port **8927**, path **`/sendspin`**.
- 2.4 GHz Wi-Fi with WPA2 or older, on the same LAN.

## Install

```text
sd:/apps/WiiSpin/boot.dol      <- the built DOL, renamed
sd:/apps/WiiSpin/icon.png      <- optional (Homebrew Channel)
sd:/apps/WiiSpin/meta.xml      <- optional
```

Or unzip the release archive straight onto the SD card — it already has the
`apps/WiiSpin/` layout.

Launch from the Homebrew Channel. `config.txt`, `identity.json` and `log.txt` are
created automatically. First boot: SD → config → entropy → identity → audio DMA →
DHCP → enter the server URL in Setup → connect.

## First-run setup

1. **B → Server & connection → Server URL.** The keyboard prefills
   `ws://****:8927/sendspin`; replace the four `*` with your server's IP.
2. **B → Pairing → Open pairing window**, then pair in Music Assistant (below).
3. **B → Appearance → Screen calibration** if your TV cuts off the edges.
4. **B → Audio & sync** to align the Wii with your other speakers.

## config.txt

Settings can be changed from the on-screen setup menu; editing this file is
optional. Changes made in the UI are saved here automatically.

| Key | Default | Meaning |
|---|---|---|
| `server_url` | *(empty)* | Sendspin WebSocket URL, e.g. `ws://192.168.1.50:8927/sendspin`; enter it in Setup |
| `player_name` | `Wii Player` | Name shown in Music Assistant |
| `allow_unpaired` | `1` | `0` = require pairing before playback |
| `auto_reconnect` | `1` | Reconnect after a drop |
| `latency_us` | `4000` | Wii DAC/DMA trim, 0–20000 µs |
| `buffer_ms` | `3000` | Playback buffer, 500–10000 ms. Bigger = survives longer Wi-Fi drops. Changing it reconnects automatically ~2 s after you stop adjusting, so the new capacity is advertised |
| `ui_mode` | `modern` | `modern` GX interface \| `retro` text-console interface |
| `ui_theme` | `green` | `green` \| `amber` \| `blue` \| `mono` \| `cyan` \| `purple` \| `rose` \| `auto` (album-derived via `color@v1`) |
| `viz_color` | `1` | Retro spectrum colour, `0` = plain ASCII |
| `disc_light` | `1` | Beat-pulse the slot LED |
| `led_brightness` | `100` | LED PWM duty cap: `25` \| `50` \| `75` \| `100` |
| `led_decay` | `100` | LED fade-out scale: `60` (short) \| `100` (normal) \| `160` (long) |
| `osd_seconds` | `2` | Volume/mute/delay chip duration: `1` \| `2` \| `3` \| `5` |
| `modern_spectrum` | `0` | Modern spectrum style: `0` bars \| `1` mirrored \| `2` fat \| `3` dots \| `4` peaks \| `5` off |
| `modern_background` | `0` | Background: `0` art blur \| `1` art dim \| `2` solid \| `3` off |
| `modern_panel` | `1` | Panel opacity: `0` light \| `1` normal \| `2` heavy |
| `modern_peak_caps` | `1` | Peak caps on spectrum bars, `0` = off |
| `modern_peak_fall` | `1` | Peak-cap fall speed: `0` slow \| `1` normal \| `2` fast |
| `modern_show_album` | `1` | Album row on Now Playing card, `0` = hidden |
| `modern_show_info` | `1` | Artist row on Now Playing card, `0` = hidden |
| `retro_show_level` | `1` | Retro loudness/peak row, `0` = hidden |
| `retro_show_beat` | `1` | Retro beat indicator, `0` = hidden |
| `retro_show_album` | `1` | Retro album row, `0` = hidden |
| `led_source` | `beat` | Disc LED trigger: `beat` (tempo grid) \| `peak` (energy onsets) |
| `retro_spectrum` | `colour` | Retro spectrum style: `ascii` \| `blocks` \| `colour` \| `peaks` \| `off` |
| `saver_style` | `now_playing` | Screensaver when sleeping (Modern): `now_playing` \| `black` |
| `screen_sleep_min` | `5` | Black the display after inactivity; `0` disables sleep |
| `saver_style` | `now_playing` | Screensaver when sleeping (Modern): `now_playing` \| `black` |
| `disp_width` | `0` | TV geometry trim, −60…60. Set by Screen calibration |
| `disp_shift_x` | `0` | Horizontal picture shift, −40…40. Set by Screen calibration |
| `disp_shift_y` | `0` | Vertical picture shift, −24…24. Set by Screen calibration |

## Controls

| Button | Player screen | In the menu |
|---|---|---|
| **+ / −** | Volume ±5 % | same |
| **1** | Mute | same |
| **A** | Modern: click a control, or activate the D-pad focus | Select / toggle |
| **B** | Open Setup | Back one level |
| **D-pad ↑ ↓** | Modern: move focus between Menu and the transport row | Move cursor |
| **D-pad ← →** | Modern: move focus between transport buttons | Adjust a value, or press the on-screen `-` / `+` |
| **Point + hold A** | Drag the playback bar to seek (when supported) | Click any row or stepper |
| **HOME** | Exit menu | Exit menu |

Focus follows whichever you used last. Pointing highlights only what is under the
pointer; pressing a D-pad direction reveals the navigation ring; moving the pointer
off screen clears the highlight. Pressing **A** on empty space does nothing.

In the exit menu, **arrows** choose between **RESUME** and **EXIT**, **A** confirms
and **B** resumes. **EXIT returns to the Homebrew Channel.** The client sends
`client/goodbye` with reason `shutdown` before closing an active session.

In the text editor, **arrows** move around the keys, **A** types, **+ / −** move the
caret, **B** deletes before it, and **HOME** opens Save/Discard (arrows choose,
**A** confirms, **HOME** returns to editing). Pointing at the value line places the
insertion cursor directly.

While a pairing code is on screen, only volume, mute, **A/B** (cancel) and HOME do
anything.

Menu pages: **Server & connection** · **Playback controls** · **Pairing** ·
**Audio & sync** (volume, mute, output delay, Wii latency, buffer, clock) ·
**Appearance** (routes to Modern or Retro settings, with sub-pages for
Background & panel, Now Playing card, and Spectrum in Modern; LED brightness
and decay, OSD duration, screen sleep, LED self-test, screen calibration) ·
**Diagnostics** (+ write stats to log).

Screen sleep only blacks the video output; audio and networking continue. Any
Wiimote button wakes the display.

Artwork uses the Sendspin `artwork@v1` role. The client requests a 128×128 PNG
album image and decodes it on the main thread: a crisp thumbnail in the Now
Playing card and a blurred preview for the background. Missing or unsupported
artwork shows a Wii-disc placeholder. When the album changes and the server
sends no new artwork, the old cover clears after a short grace period.

## Screen calibration

The Wii has no HDMI and no EDID, so it **cannot ask your TV how big its visible
area is**. Calibration is manual, like the Wii Menu's own screen adjustment.

**B → Appearance → Screen calibration** (Modern UI only) draws a border flush to
the raster edge, corner brackets, rulers, a centre crosshair, the 4:3 window and a
title-safe box. Whatever your TV cuts off disappears.

- **D-pad ← →** width, **↑ ↓** vertical position, **+ / −** horizontal position.
- Or point at the on-screen `-` / `+` steppers.
- **A** or **SAVE** keeps it, **B** / **HOME** / **CANCEL** reverts, **1** or
  **RESET** zeroes it.

Only VI scan-out registers move; the framebuffer size is untouched, so rendering
quality is unchanged. The panel header shows the effective `VI …` geometry, and
travel stops at the raster limit rather than letting the picture break.

If your TV has a "Just Scan" / "Screen Fit" / "1:1 pixel" picture mode, try that
first — it may need no calibration at all.

## Pairing

1. On the Wii: **B → Pairing → Open pairing window**.
2. In Music Assistant: **Pair device → pairing code**.
3. The TV shows six big digits — type them into Music Assistant.
4. On success the code clears and the pairing is written to `identity.json`.

The window stays open 5 minutes, each attempt lasts 2 minutes, and 20 failed codes
lock the window until you reopen it. Output is muted and the LED is dark while the
window is open. Up to 5 pairings are kept.

## Getting the sync right

Both knobs make the Wii sound **earlier** when you increase them:

- **Output delay** (Audio & sync, ±10 ms) — coarse alignment with your other speakers. Reported to MA.
- **Wii latency** (±250 µs) — fine trim for the Wii's own DAC/DMA. Leave at 4 ms unless chasing sub-10 ms.

Wii behind the others → raise output delay. Wii ahead → lower it, or delay the other player in MA.

For dropouts rather than sync, raise **Buffer**. Reconnect afterwards so the server
is told the new capacity.

## Troubleshooting

`sd:/apps/WiiSpin/log.txt` has everything. **Diagnostics → Write stats to log.txt** dumps a snapshot.

| Log line | Fix |
|---|---|
| `Network init failed` | Wii Wi-Fi settings; **A** retries |
| `Set server URL in Setup` | Open **Server & connection → Server URL** and enter the server's `ws://` URL |
| `Connection failed` | Check the URL is `ws://` and the path is `/sendspin` |
| `Noise handshake failed` | Stale pairing — re-pair |
| `Server picked an unsupported format` | Force PCM 48 kHz 16-bit for this player in MA |
| `audio drop LATE` / `starvation` | Wi-Fi latency or clock drift; check the `clock:` line |
| `audio drop CAPACITY` | A burst during a buffer down-sweep is expected until the automatic reconnect re-advertises capacity. If it persists afterwards, raise `buffer_ms` or lower MA's send-ahead; 3000 ms holds about 563 KiB of stereo PCM |
| `identity.json write FAILED` | SD full or write-protected — pairing won't survive reboot |
| `disc led: Dolphin detected` | Expected in an emulator |
| `Calibration needs the Modern UI` | Switch UI mode to Modern first |
| `art=0/1` in the heartbeat | Artwork role active but no texture decoded; check the `artwork:` lines |

## Builds

GitHub Actions runs the host checks and Wii build, then uploads the Homebrew
Channel package as the `WiiSpin-hbc` workflow artifact. Releases are opt-in.

## Limits

- Client-initiated only — the Wii doesn't advertise itself or listen for servers.
- PCM 48 kHz / 16-bit only. No Opus, FLAC or resampling.
- No source role. Album artwork is supported for the blurred Modern background
  and the crisp Now Playing thumbnail; source-image selection is not
  implemented. `color@v1` is implemented — the auto theme follows the album
  palette when the server activates the role, and falls back to green
  otherwise.
- `ws://` only — that's the spec; Noise inside provides the encryption.
- Screen calibration is manual; the console cannot detect the display.
- Untested on Wii U. No slot LED in Dolphin or on Wii Mini.
- Dolphin is verified for playback and UI, but its slot LED is absent by design
  and its networking is the host's, not the Wii's.
- Keys are seeded from VSync jitter — fine for a LAN music player, **not** a certified CSPRNG.
- `identity.json` holds your private key and pairing secrets. Back it up; deleting it means re-pairing.

---

Current version: **1.10.2** — the number on the player screen, and what the Wii reports
to Music Assistant as `software_version`.

## Licence

WiiSpin is MIT licensed — see [LICENSE](LICENSE).

### Third-party components

| Component | Licence |
|---|---|
| [Monocypher](https://github.com/LoupVaillant/Monocypher/tree/0d85f98c9d9b0227e42cf795cb527dff372b40a4) — X25519, ChaCha20-Poly1305 | CC0-1.0 OR BSD-2-Clause |
| [cJSON](https://github.com/DaveGamble/cJSON/tree/acc76239bee01d8e9c858ae2cab296704e52d916) — JSON | MIT |
| [crypto-algorithms](https://github.com/B-Con/crypto-algorithms/tree/cfbde48414baacf51fc7c74f275190881f037d32) — SHA-1, SHA-256 | Public domain |
| [stb_image](https://github.com/nothings/stb/tree/6b5799bae8a1fe3792691ef4b72ae26434c3e799) — JPEG/PNG decode | MIT (option used) |
| `hash512.c` — SHA-512 / HMAC-SHA-512, written in-tree | MIT (this repo) |
| [devkitPPC / libogc / libfat / wiiuse](https://devkitpro.org/) | See each project's licence |

The full notices and third-party revision details are in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The release package includes
that notice file.

### Sendspin

The [Sendspin protocol](https://www.sendspin-audio.com/build/spec/) is by the Open Home
Foundation; the specification is licensed under the Community Specification License 1.0.
"Sendspin" is a trademark of the Open Home Foundation — implementing the protocol grants
no right to use the name or logo on commercial products.

Not affiliated with Nintendo, the Open Home Foundation, or Music Assistant.
