# WiiSpin

![alt text](icon/wiispin.svg)

**A Sendspin player for the Nintendo Wii.** Homebrew C on libogc — turns a Wii into a
clock-synced multi-room speaker, with a spectrum on the TV and the disc-slot LED
pulsing on the beat.

PCM 48 kHz / 16-bit · mono or stereo · roles: `player@v1`, `metadata@v1`,
`visualizer@v1`, `controller@v1`, `artwork@v1`

> **AI-generated code, tested by me.** The code here was written with AI assistance,
> then reviewed, built and run on two real Wiis by me (Theo). It is not certified,
> audited, or official anything — use it at your own risk.
>
> **Not tested on Wii U (vWii).** It might work, it might not.
>
> **Dolphin should run it**, but there's no slot LED in an emulator — and if you're
> already on a PC, you're better off running an
> [official Sendspin client](https://github.com/Sendspin) natively on your own OS.

### On-screen interface

Modern mode is the default: a GX-rendered player screen with blurred album art,
playback status and controls. Choose **Retro** in **B → Appearance** to use the
original text-console interface. This is a Retro-mode character mock-up, not a
screenshot:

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
  +/- volume   1 mute   B menu   HOME menu
```

## What it does

- Encrypted Sendspin connection (Noise `KKpsk2_25519_ChaChaPoly_SHA256` inside plain `ws://`).
- Sample-accurate playback via raw AI DMA, scheduled against a Kalman clock filter (offset + drift).
- Modern GX interface with selectable Retro mode, colour themes and blurred album artwork.
- Now playing: title / artist / album, live position bar, group and playback state.
- UI-based configuration, playback controls, and screen sleep without editing `config.txt`.
- 26-bin mel spectrum, loudness bar, beat indicator, dominant-frequency readout.
- Disc-slot LED beat lighting with tempo learning, so it peaks *on* the beat.
- Six-digit pairing code (CPace255 PAKE), saved to SD.
- A setup prompt for the Sendspin WebSocket URL and automatic reconnect.
- Rotating SD log with a 1 Hz heartbeat for debugging.

## What you need

- A Wii that runs homebrew, a FAT32 SD card, a Wiimote, stereo audio out.
- Music Assistant with the Sendspin provider on, or any Sendspin server on port **8927**, path **`/sendspin`**.
- 2.4 GHz Wi-Fi on the same LAN.

## Install

```text
sd:/apps/WiiSpin/boot.dol      <- the built DOL, renamed
sd:/apps/WiiSpin/icon.png      <- optional (Homebrew Channel)
sd:/apps/WiiSpin/meta.xml      <- optional
```

Launch from the Homebrew Channel. `config.txt`, `identity.json` and `log.txt` are
created automatically. First boot: SD → config → entropy → identity → audio DMA →
DHCP → enter the server URL in Setup → connect.

## config.txt

Settings can be changed from the on-screen setup menu; editing this file is
optional. Changes made in the UI are saved to this file automatically.

| Key | Default | Meaning |
|---|---|---|
| `server_url` | *(empty)* | Sendspin WebSocket URL, e.g. `ws://192.168.1.50:8927/sendspin`; enter it in Setup |
| `player_name` | `Wii Player` | Name shown in Music Assistant |
| `allow_unpaired` | `1` | `0` = require pairing before playback |
| `auto_reconnect` | `1` | Reconnect after a drop |
| `latency_us` | `4000` | Wii DAC/DMA trim, 0–20000 µs |
| `buffer_ms` | `3000` | Playback buffer, 500–10000 ms. Bigger = survives longer Wi-Fi drops. Reconnect after changing |
| `ui_mode` | `modern` | `modern` GX interface \| `retro` text-console interface |
| `ui_theme` | `green` | `green` \| `amber` \| `blue` \| `mono` |
| `viz_color` | `1` | Colour bars, `0` = plain ASCII |
| `disc_light` | `1` | Beat-pulse the slot LED |
| `screen_sleep_min` | `5` | Black the display after inactivity; `0` disables sleep. Adjust in **B → Appearance** |

## Controls

| Button | Player screen | In the menu |
|---|---|---|
| **+ / −** | Volume ±5 % | same |
| **1** | Mute | same |
| **A / B** | Modern: A clicks a control/menu or activates focus; B opens Setup. Retro: B opens Setup; A has no player-screen action | A = action/toggle, B = back |
| **D-pad ↑ / ↓** | Modern: move focus to Menu / controls; Retro: no player-screen action | Move cursor |
| **D-pad ← / →** | Modern: move focus between controls; Retro: no player-screen action | Adjust values (`< >` rows) |
| **HOME** | Open muted exit menu | Open muted exit menu |

In the HOME menu, **A** confirms exit to the Wii Menu; **B** resumes playback.
The client sends `client/goodbye` with reason `shutdown` before closing an
active session. In the text editor, **HOME** opens Save/Discard; **A** saves,
**B** discards, and **HOME** again returns to editing.
While a pairing code is on screen, only volume, mute, **A/B** (cancel) and HOME do anything.

Menu pages: **Server & connection** (server URL and player name editors,
unpaired/reconnect toggles, credential, roles, IP, reconnect) ·
**Playback controls** (play/pause, stop, previous/next, relative seek, group
volume/mute, repeat, shuffle, switch group when supported by the server) ·
**Pairing** · **Audio & sync** (volume, mute, output delay, Wii latency, clock) ·
**Appearance** (modern/retro mode, theme, spectrum colour, LED, screen sleep,
LED self-test) · **Diagnostics** (+ write stats to log).

Screen sleep only blacks the video output; audio and networking continue. Any
Wiimote button wakes the display. Text settings use the on-screen keyboard:
select a key with the pointer in Modern mode, or use the arrow keys in either
mode, then press **A**. **+ / −** move the caret, **B** deletes before it, and
**HOME** opens Save/Discard. The Modern keyboard puts a 3×3 number pad on the
right; the Retro keyboard uses the same layout with arrow-key selection. A
blank server URL starts as `ws://****:8927/sendspin`; delete the four `*`
characters and enter the Music Assistant server IP. On the Modern player,
arrow keys move focus between the transport buttons and Menu; **A** activates
the focused item.

Artwork uses the Sendspin `artwork@v1` role. The client requests a 128×128 PNG
album image, decodes it on the main thread, and blurs a small preview for the
background. Missing or unsupported artwork falls back to black.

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
| `audio drop CAPACITY` | Lower MA's send-ahead or raise `buffer_ms`; the default 3000 ms buffer holds about 563 KiB of stereo PCM |
| `identity.json write FAILED` | SD full or write-protected — pairing won't survive reboot |
| `disc led: Dolphin detected` | Expected in an emulator |

## Build

Install devkitPro, then:

```sh
pacman -S wii-dev      # devkitPPC + libogc + libfat + wiiuse
sh scripts/fetch-deps.sh
make                   # creates wiispin.dol; copy it to sd:/apps/WiiSpin/boot.dol
```

The clean checkout does not contain `third_party/`; `fetch-deps.sh` downloads
the required source files before building. GitHub Actions uses the same script
and the pinned devkitPPC container described in `.github/workflows/build.yml`.
`sh scripts/run-tests.sh` runs the host-side pairing tests (it also fetches the
dependencies if needed). SHA-512 is in-tree (`src/hash512.c`).

## Limits

- Client-initiated only — the Wii doesn't advertise itself or listen for servers.
- PCM 48 kHz / 16-bit only. No Opus, FLAC or resampling.
- No source or colour roles. Album artwork is supported for the blurred Modern
  background; source-image selection and colour roles are not implemented.
- `ws://` only — that's the spec; Noise inside provides the encryption.
- Untested on Wii U. No slot LED in Dolphin.
- Keys are seeded from VSync jitter — fine for a LAN music player, **not** a certified CSPRNG.
- `identity.json` holds your private key and pairing secrets. Back it up; deleting it means re-pairing.

---

Current version: **1.8.0** — the number on the player screen, and what the Wii reports
to Music Assistant as `software_version`.

## Licence

WiiSpin is MIT licensed — see [LICENSE](LICENSE).

### Third-party components

| Component | Licence |
|---|---|
| [Monocypher](https://github.com/LoupVaillant/Monocypher/tree/0d85f98c9d9b0227e42cf795cb527dff372b40a4) — X25519, ChaCha20-Poly1305 | CC0-1.0 OR BSD-2-Clause |
| [cJSON](https://github.com/DaveGamble/cJSON/tree/acc76239bee01d8e9c858ae2cab296704e52d916) — JSON | MIT |
| [crypto-algorithms](https://github.com/B-Con/crypto-algorithms/tree/cfbde48414baacf51fc7c74f275190881f037d32) — SHA-1, SHA-256 | Public domain |
| `hash512.c` — SHA-512 / HMAC-SHA-512, written in-tree | MIT (this repo) |
| [devkitPPC / libogc / libfat / wiiuse](https://devkitpro.org/) | See each project's licence |

The full cJSON MIT notice and third-party revision details are in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The release package includes
that notice file.

### Sendspin

The [Sendspin protocol](https://www.sendspin-audio.com/build/spec/) is by the Open Home
Foundation; the specification is licensed under the Community Specification License 1.0.
"Sendspin" is a trademark of the Open Home Foundation — implementing the protocol grants
no right to use the name or logo on commercial products.

Not affiliated with Nintendo, the Open Home Foundation, or Music Assistant.