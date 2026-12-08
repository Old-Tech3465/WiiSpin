# AGENTS.md — guidance for AI coding assistants

Read this before changing anything. This project has already been through a long
debugging session on real hardware; most of the rules below exist because
breaking them caused a specific, reproduced failure.

## What this is

A Sendspin multiroom-audio client for the Nintendo Wii, in C99 against libogc /
devkitPPC. It is homebrew, not a hosted application: there is no OS, no libc
entropy pool, no MMU protection, and a fixed memory map.

Repo: `Old-Tech3465/Wii-Sendspin-Client`.

## Build and verification

There is **no local toolchain assumption** — CI is the source of
truth. Every push builds in `devkitpro/devkitppc:20261102` via
`.github/workflows/build.yml`, which runs:

```bash
sh scripts/fetch-deps.sh    # cJSON, Monocypher, SHA-1/256, stb_image into third_party/
make -j"$(nproc)"           # -> wiispin.dol, packaged as dist/apps/WiiSpin/
```

The artifact is `WiiSpin-hbc`. **The build must stay warning-free.** A new
warning is a regression, not noise.

## Threading model

| Context | Stack | What runs there | Rules |
|---|---|---|---|
| Main thread | libogc default | console + GX UI, Wiimote, `disc_led_tick()`, `log_pump()` | 60 Hz, paced by `VIDEO_WaitVSync()` |
| Net thread (LWP, prio 65) | 128 KB static, canary `0x5A` | WebSocket, Noise, protocol state machine | Only caller of `send_json()` / `noise_seal()` |
| Audio AI DMA IRQ | n/a | `fill_block()` every 2 ms | **No stdio, no malloc, no SD, no blocking.** `log_event()` only |
| LED PWM thread (LWP, prio 60) | 8 KB static, canary `0x5A` | GPIO bit store + `usleep` | Stoppable, joined on shutdown |

Both LWP stacks are canary-checked and their high-water marks are logged. If you
add a large local array to the net thread, you will overflow it — use a `static`
buffer instead (see postmortems).

## Invariants — do not break these

1. **`now_us()` / `now_ns()` only.** `ticks_to_nanosecs()` overflows on the Wii
   epoch (2000-01-01). `common.h` deliberately uses `ticks_to_microsecs`.
2. **Never call stdio, malloc, or SD I/O from an interrupt handler.** The audio
   IRQ posts integers to a ring via `log_event()`; `log_pump()` on the main
   thread formats them.
3. **`IRQ_Disable()` / `IRQ_Restore()` from `<irq.h>`.** Not `_CPU_ISR_Disable`.
4. **`audio.c` is verified on two consoles.** Treat it as load-bearing. Do not
   refactor it to satisfy a style preference. Any change needs a hardware retest
   of sync and underrun counters.
5. **The LED is never driven from the audio IRQ**, and `disc_led_*()` is a
   main-thread-only API.
6. **Large buffers are `static`, not stack.** `tx_ct[65536]` in `sendspin.c` and
   `pt[65535]` in `noise.c` are static for a reason.
7. **The Wiimote has no `3` button.** wiiuse defines `WPAD_BUTTON_1` and
   `WPAD_BUTTON_2` only. Multi-button actions use `WPAD_ButtonsHeld()` combined
   with `WPAD_ButtonsDown()`, and must clear the swallowed bits before the plain
   handlers run.
8. **No on-screen beat counter.** It was removed deliberately as debug-only
   clutter. `viz.c`'s `beat_count` stays — it is the monotonic edge detector that
   drives the LED, not a display. Do not re-add a counter to the UI.
9. **`disc_led.c` owns exactly one worker thread**, created at most once per
   start, stopped and joined on shutdown with the GPIO pin forced low.
10. **The long pairing token is hidden from the UI.** `identity_token()` and the
    `pairing_psk` flow remain in the backend (`identity.c`, `sendspin.c`) for
    protocol completeness, but the UI (`ui.c`) deliberately only exposes the
    six-digit dynamic code. Do not re-add the "Show the long pairing token" row
    to the setup menu.
11. **Modern UI geometry has one source of truth.** Every widget rect is a
    `PL_*` / `MENU_*` constant in `ui.c`, and the hit test reads the same
    constant via `player_ctrl_rect()` / `in_menu_button()` / `menu_row_at()`.
    Never hand-write a coordinate in both a draw call and a hit test — that is
    exactly how the seek band ended up swallowing transport clicks.
12. **Focus follows the last input device.** `nav_mode` is `NAV_POINTER` while
    the pointer moves, `NAV_DPAD` after a d-pad press, `NAV_NONE` when the
    pointer leaves without a d-pad press. The accent ring is drawn **only** in
    `NAV_DPAD`. A press on empty space must not fall through to a transport
    command.
13. **VI geometry is raster-bounded.** `viXOrigin + viWidth <= 720`, and vertical
    travel stays inside the blanking margin. Out-of-raster values stop the VI
    producing a retrace, which hangs `VIDEO_WaitVSync()` forever. `display_clamp()`
    normalises operator intent only; `display_apply()` enforces the hardware limit.
    Never fold the hardware clamp back into the stored setting.
14. **Pointer pose is read inside the draw call.** `ui_edit_text()` and
    `display_calibrate()` run their own loops and never call `ui_input()`, so any
    pose flag cached by a caller freezes on entry.
15. **Panel opacity lives in `PANEL_NOW_*` / `PANEL_MENU_*`.** One definition of
    `gx_glass_panel_a`. Tune the four preset constants, not per-call literals.

## Hardware facts confirmed on real consoles

- Tested on **two real Wiis** and **verified in Dolphin** (playback, clock sync,
  metadata, artwork, Modern and Retro UI). **Not tested on Wii U (vWii)** — it may
  work, but the slot LED is absent. Dolphin has no slot LED either; it is detected
  by opening `/dev/dolphin`, and `disc_led_available()` returns 0 there.
- Dolphin is a valid test target for protocol and UI work. It is **not** a valid
  target for LED behaviour, and its host networking adds jitter the Wii does not
  see — judge buffer health by `underrun`, not by `gap`.
- **Disc-slot LED = bit 5 of `0xCD0000C0`** (uncached PPC mirror of the Hollywood
  GPIO output register `0x0D0000C0`). Single 32-bit read-modify-write, IRQ-guarded,
  touching only bit 5. Verified working.
- It is a **binary output**. Brightness requires software PWM; there is no
  brightness register.
- No slot LED on Wii Mini, vWii, or Dolphin.
- Audio is **48 kHz / 16-bit** via raw AI DMA (`AUDIO_Init`,
  `AUDIO_SetDSPSampleRate`, `AUDIO_RegisterDMACallback`, `AUDIO_InitDMA`,
  `AUDIO_StartDMA`). **`AESND_*` does not link** in this toolchain.
- Server selection is manual: enter the Sendspin WebSocket URL in Setup.

## Postmortems — failures that already happened

Do not reintroduce any of these.

| Symptom | Cause | Fix |
|---|---|---|
| `multiple definition of 'main'` | `main.c` contents pasted into `audio.c` | One `main()` only; verify with `grep -c "^int main" src/*.c` |
| DSI crash, `DAR=0x4A5982xx` | 64 KB stack frame in `send_json()` overflowed the net thread into neighbouring `.bss` | `static u8 tx_ct[65536]` |
| `undefined reference to AESND_Init` | aesndlib is not available | raw AI DMA backend |
| `ld: unrecognised emulation mode: hard-float` | host `ld` used instead of the cross driver | `export LD := $(CC)` in the Makefile |
| `implicit declaration of _CPU_ISR_Disable` | wrong API | `IRQ_Disable` / `IRQ_Restore` |
| `'WPAD_BUTTON_3' undeclared` | invented constant | Wiimote has 1 and 2 only |
| LED compiled to stubs while the banner said "BUILT IN" | relative `$(wildcard ...)` re-evaluated in the `build/` sub-make, where it fails; `CFLAGS`/`LIBS` are not exported between passes | derive `ROOT` from `$(firstword $(MAKEFILE_LIST))` **before** `include wii_rules` (after the include, `lastword` is `base_rules`) |
| Library present locally but never in CI | files lived under gitignored `third_party/` | tracked location, or fetch in CI |
| `Exception (Program)`, `PC 8009A004`, `CTR=0`, `Thrd != main` | 2007 `libwiilight.a` (devkitPPC r15) spawns an LWP thread that dies on a null indirect call; no stop export | replaced with in-tree direct GPIO |
| LED solid on, never faded, stayed lit after stop | ~80 `SetLevel`/`TurnOn` calls per second raced libwiilight's PWM thread and latched the pin | our own PWM thread with a fixed 1 ms tick |
| `-Wformat-truncation` in `position_line` | unbounded `%s` fields into an 80-byte buffer | clamped minutes + `%.7s`/`%.16s` precisions |
| `noise_seal` could overflow its static plaintext | unbounded `len` | `if (len > sizeof pt - 1) return 0;` |
| Visualizer frames silently discarded | `late` counter existed but was never displayed | surfaced on the Setup page, stats dump and heartbeat |
| Transport buttons drawn on top of the seek bar; server name under MENU | Modern player coordinates were hand-written per call with no shared grid | `PL_*` layout constants; draw and hit test read the same values |
| Clicking a transport button started a seek drag | seek hit band overlapped the button circles and was tested first | seek band ends above the transport row; rects match what is drawn |
| A on empty screen space toggled play/pause | `ui_input` fell through to `activate_dash_control(dash_focus)` when nothing was hit | pointer press on empty space returns without a command |
| Focus ring stuck on a button while pointing | `focused = dash_focus == i` drawn unconditionally | `nav_mode` gates the ring; pointer movement hides it |
| Skip icons had the bar on the wrong side | `previous ? cx + 9 : cx - 10` | previous `<`, next `>` |
| Pointer-only users could not change any value | value rows responded to Left/Right only | clickable `-` / `+` steppers on every value row |
| GX panel cost ~900 `GX_Begin`/`End` per frame | rounded rects emitted one primitive per scanline | one batched primitive per rect/circle/gradient; glyph metrics cached at init |
| Calibration trapped the operator and the picture stopped updating | `viXOrigin + viWidth` exceeded the 720-sample line, so the VI stopped retracing and `VIDEO_WaitVSync()` hung | `x` bounded by `720 - w`; escape checked before any geometry work |
| Width stepper rewrote the horizontal setting; `+` was a no-op | `display_clamp()` folded the hardware clamp back into `cur` | clamp intent only; apply the raster limit in `display_apply()` |
| Every calibration click exited the screen | `down` kept `WPAD_BUTTON_A` after a stepper hit, so the save-and-exit branch fired | consume A, re-arm only on a SAVE hit |
| Keyboard pointer stuck in grip pose | pose flag set by `ui_input()`, which the editor loop never calls | read `WPAD_ButtonsHeld()` inside `ui_draw_pointer()` |
| Boot video-geometry line missing from `log.txt` | `log_printf()` ran before `log_open()`, so `mu_ready == 0` dropped it | log it after `log_open()` |
| `redefinition of gx_glass_panel_a` | an older panel body was left in place when the preset version was added | one definition; `grep -c` it |

## Style and delivery conventions

- **C99**, `-g -O2 -Wall`, no exceptions, no new warnings.
- Prefer bounded `snprintf` with explicit precisions so GCC can prove the output
  fits.
- **Deliver whole files with changes, not fragments or diffs.** Partial edits
  have been misapplied repeatedly in this repo. If a change is genuinely small,
  give exact find/replace anchors *and* a `grep` check.
- **Explain what you are doing and why.** Note anything not verified on hardware.
- Do not add a dependency without either fetching it in `scripts/fetch-deps.sh`
  or vendoring the source into `src/`. Do not commit prebuilt `.a` files.
- Make a small git comment with every file change batch.

## Adding or changing a feature

1. Make the change; keep the build warning-free.
2. Give the user a `grep`-based sanity check for the specific edit.
3. State the expected log lines and the on-screen state.
4. Ask for `sd:/apps/WiiSpin/log.txt` (and `log.1.txt`) after the hardware
   test. The heartbeat carries `rx / late / gap / und / dma / heap / stk / dly /
   viz / vizlate / led`, which is usually enough to diagnose without guessing.
5. Only then commit. and add the change to CHANGELOG.md if the latest version
   has a release date, Don't add anything to it make a new version with release
   date set to unreleased.

## Things that are NOT verified

Be explicit about these rather than asserting they work:

- Anything not yet run on a real Wii by the user.
- Behaviour on **Wii U (vWii)**. It is explicitly untested; assume no slot LED
  and potentially different memory map/timing quirks.
- Exact `usleep` granularity on libogc — the PWM carrier is nominally ~125 Hz but
  scheduler overshoot may lower it. If low brightness flickers, reduce
  `PWM_STEPS`.
- Tempo prediction across abrupt tempo changes: the EMA needs a beat or two to
  catch up, and the ±35 % gate plus one-beat-only rule limits the damage to a
  single slightly-early pulse.
- `color@v1` with servers that emit sparse palettes (e.g. only `primary`, no
  `accent` or `on_dark`). The client falls back through `accent → primary →
  green` and logs the received `have` bitmask, but the visual quality of a
  palette missing the contrast-guaranteed fields has not been hardware-tested
  against a real Sendspin server that omits them.