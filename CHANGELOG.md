# Changelog

## v1.10.2 — 2026-12-09

### Added
- **Retro spectrum charsets** (`retro_spectrum`): `ascii`, `blocks`, `colour`,
  `peaks`, `off`. The console font has no block-drawing glyphs, so the modes
  differ by colour treatment — `blocks` is a flat accent slab, `colour` the
  existing accent-to-dim gradient, `ascii` uncoloured, `peaks` caps only.
  `viz_color` is now a derived mirror of it rather than a separate control.
- **Disc LED source** (`led_source` = `beat` / `peak`). `beat` keeps the
  tempo-learned pulse that peaks on the grid; `peak` fires on live energy
  onsets instead — drum hits, cymbals, attacks — with a shorter decay so fast
  transients stay readable. Peak mode disarms the beat predictor rather than
  feeding it irregular intervals; switching back re-learns the tempo.
- **Album-tinted panels in Auto theme.** When `color@v1` supplies
  `background_dark`, the glass panels take on the album's dark tone instead of
  pure black, so the server's WCAG contrast guarantee applies to the exact
  pixels drawn. Only the hue changes — opacity is untouched — and only while
  the Auto theme is active with a palette present.
- **Screen saver style** (`saver_style` = `now_playing` / `black`). Burn-in-
  wary displays can force a pure-black sleep instead of the drifting Now
  Playing card. Retro always blanks regardless, so the row appears only in the
  Modern Appearance page.

### Notes
- With this release every key in the appearance registry is wired — there are
  no longer any `config.txt` settings that round-trip without an effect.

## v1.10.1 — 2026-12-09

### Added
- **Appearance presets.** One-tap layouts per mode: *Showcase* (the default
  rich look), *Calm* (dimmed art, heavy panels, dot spectrum, slow peak fall)
  and *Minimal* (solid background, spectrum off, metadata rows hidden).
  Presets touch only the active mode's block, never the shared LED/OSD
  settings, and the row flips to *Custom* the moment any knob is changed by
  hand — the state is computed, never stored.
- **Drifting screensaver.** When the screen-sleep timer fires, Modern mode
  shows a dimmed, slowly drifting Now Playing card (album art, title, artist)
  instead of a dead black screen; the drift path takes ~63 minutes to repeat,
  so nothing sits still long enough to burn in. The album art carries a border
  that swells 5→7 px and flares in the theme accent on every *other* beat —
  interpolated fill-ins keep the alternation steady when the server skips one.
  Retro mode still blanks the console, the burn-safe choice for CRT text.

### Fixes
- **Auto theme applies on first load.** Boot seeded the theme from the legacy
  `ui_theme` key, so a saved Auto theme rendered green until toggled once.
  The active mode's own theme is now applied after the mode is finalised.
- The theme rows read **Colour theme** in both modes; the page header already
  says which mode is active.

### Notes
- Still stored but **not wired**: `led_source` (beat vs peak) and the richer
  `retro_spectrum` charsets (`blocks`, `peaks`, `off`). They round-trip
  through `config.txt` but have no effect this version.

## v1.10.0 — 2026-12-08

### Appearance settings

- **One registry drives every knob.** A single table in `settings.c` describes
  each option's config key, storage, values and default, and generates the
  `config.txt` parser, the writer, the menu row and the value text. Adding an
  option is one table entry instead of four hand-edited places, and a knob's
  menu label and its OSD chip can no longer disagree.
- **Modern and Retro keep independent appearance blocks** (`modern_*`,
  `retro_*`), seeded on first load from the previous `ui_theme` / `viz_color`
  so an upgraded config looks exactly as it did before. Each mode remembers
  its own accent colour.
- **Appearance shows only the active mode's options.** Entering it resolves to
  a Modern or Retro page, and the crowded Modern list is split into
  **Background & panel**, **Now Playing card** and **Spectrum** sub-pages.
- **B steps back one level.** Pages carry a parent, so a sub-page returns to
  Appearance instead of jumping all the way to Setup.
- **Page rows are marked with a chevron** in the Modern menu, so "opens a
  page" no longer reads as "toggles a value". Value rows keep their `-` / `+`.
- **The page path lives in the top bar** (`WIISPIN // APPEARANCE // SPECTRUM`).
  The separate title line is gone, which gives one more visible row.

### Album-derived color theming
- **Automatic theme from album art** via the `color@v1` role. When the server
  sends a palette derived from the current track's artwork, the Auto theme
  uses it: the accent color follows the album, and the server guarantees WCAG
  4.5:1 contrast against the background. Switch to Auto in either Modern or
  Retro theme; the seven preset colors stay available for manual override.
- **Palette transitions are smooth.** Scheduled updates cross-fade at the
  announced timestamp instead of snapping, so track changes read as intentional
  shifts rather than jarring jumps.

### Modern interface
- **Spectrum styles** (`modern_spectrum`): `bars`, `mirrored`, `fat`, `dots`,
  `peaks`, `off`. Every style draws inside the existing spectrum rect, so the
  one-layout-grid rule still holds.
- **Peak caps** (`modern_peak_caps`) and **peak fall speed**
  (`modern_peak_fall` = `slow` / `normal` / `fast`).
- **Panel opacity** (`modern_panel` = `light` / `normal` / `heavy`). `normal`
  is the long-standing glass depth, so the default look is unchanged.
- **Background** (`modern_background` = `art_blur` / `art_dim` / `solid` /
  `off`), drawn as a full-screen layer over the existing blurred-art pass so
  the GX artwork pipeline is untouched.
- **Artist row** and **Album row** can be hidden from the Now Playing card.

### Retro interface
- **Level row**, **beat indicator** and **album row** can each be hidden.
- Spectrum colour is unchanged (`viz_color`), now labelled *Retro spectrum*.

### Lighting & feedback
- **Disc LED brightness** (`led_brightness` = 25 / 50 / 75 / 100) caps the
  software-PWM duty for night listening. The fade-in and tempo prediction are
  untouched, so the pulse still peaks on the beat, and the self-test stays at
  full brightness as a wiring check.
- **Disc LED decay length** (`led_decay` = `short` / `normal` / `long`) scales
  the fade-out after each beat.
- **OSD duration** (`osd_seconds` = 1 / 2 / 3 / 5) replaces the hardcoded 2 s
  for volume/mute/delay feedback, in both Modern and Retro.

### Fixes
- **A button pressed to wake the screen no longer acts.** Waking from screen
  sleep consumed the same press as a command, so checking what was playing
  could pause it. The wake press now only wakes; the next press acts normally.
- **Changing UI mode inside Appearance swaps the page immediately**, instead
  of leaving the previous mode's rows on screen until you backed out and
  re-entered.

### Notes
- Every value defaults to the pre-1.10.0 look, and all of it is reachable from
  the couch — no text-file editing needed.
- Four dedicated action bits (`UI_THEME_NEXT/PREV`, `UI_VIZ_TOGGLE`,
  `UI_LED_TOGGLE`) were retired. Value rows now travel through a single
  `UI_SETTING_ADJUST` bit plus `ui_setting_take()`, mirroring the existing
  controller-command path, so new options need no new bit.
- The `color@v1` role is advertised in `client/hello` alongside the existing
  roles. Servers that don't support it silently ignore it; the Auto theme
  falls back to green in that case.
- Stored but **not yet wired**: `led_source` (beat vs peak) and the richer
  `retro_spectrum` charsets (`blocks`, `peaks`, `off`). They round-trip through
  `config.txt` but have no effect this version.
- Presets and a screensaver are planned follow-ups, not part of this release.

## v1.9.1 — 2026-12-07

### Fixes — visualizer & beat lighting
- **`buffer_capacity` is advertised in bytes, as the spec defines.** It was
  derived from `VIZ_RING` as a frame count (127), telling the server it had
  127 *bytes* — two spectrum frames, ~34 ms. The server therefore could not
  send visualizer data ahead of playback and had to omit frames when the
  budget was full. That was the root cause of both the lagging spectrum and
  the missing beats. Now `(VIZ_RING-1) * 10` bytes against a 512-entry ring:
  ~3.6 s of lead at the observed traffic mix, with a hard guarantee that
  outstanding messages can never exceed the ring.
- **The visualizer no longer applies `output_delay_ms`.** Music Assistant
  stamps frames at the group's current playback position, so the second
  shift made every frame read ~1 s late — exactly the configured delay.
  Audio still applies it. Verified at 0 ms and 970 ms.
- **Beat events are no longer lost in the queue.** `viz_tick()` applies every
  due frame instead of stopping at the first future-stamped one, a redundant
  `stream/start` re-announce no longer flushes the queue, and a payload-less
  beat frame is accepted. Every discard path is counted; the heartbeat
  reports `beat=arrived/applied/lost`.
- **The slot LED pulses on every beat.** The decay tail anchors to the moment
  a beat is applied while the fade-in and tempo prediction stay on the
  server's beat grid, and the stale-tempo window scales with the learned
  interval so slow music no longer disarms the prediction.
- **Missed beats are interpolated on a locked grid**, at most one per real-beat
  gap, from real beats only. With the capacity fix this is a rare fallback
  rather than the main path.
- **Visualizer consumed every video field**, and the Modern spectrum sampled
  immediately before drawing at 25/30 Hz idle, closing the lag gap against
  Retro mode.

### Notes
- Verified on a real Wii against Music Assistant over ~15 min: frames arrive
  ahead of their timestamps (no late-arrival logs), `vizlate=0`, `beat_lost=6`
  at track boundaries, 6 fill-ins across 1473 beats (0.4 %), no chunk drops,
  `und=0`, heap and stack flat.

## v1.9.0 — 2026-12-05

### Modern interface
- **Now Playing card.** Album-art thumbnail beside the metadata; a Wii-disc
  placeholder renders when no artwork is available. Title marquee width
  follows the narrower metadata column.
- **Five-slot contextual transport.** Shuffle and repeat join
  previous/play/next. A slot exists only when the server advertises its
  commands, so a small capability mask collapses the row to the classic
  trio. Shuffle and repeat light up in the accent colour when active;
  repeat-one shows a centre bar.
- **Group volume popup.** Clicking the group chip opens a group-master
  slider with pointer drag and d-pad ±5, plus a group mute toggle. Sendspin
  has no per-player volume command, so the popup is deliberately
  group-level only.
- **Status row.** Group name and group volume on the left, playback state
  and local volume on the right. Output delay moved out of the player
  screen (Setup → Audio & sync).
- **Group-volume popup is near-opaque** and suppresses pointer hover on
  everything underneath it; buttons under the dim no longer light up.
- **Redrawn shuffle and repeat glyphs**: 2 px strokes with proper arrowheads
  and a break at the crossing, replacing the 3 px staircase blocks.
- **Group chip hugs its label** instead of spanning a fixed 300 px pill.
- **Transport icons reflect live state.** Shuffle shows straight
  pass-through arrows when off and crossing arrows when on; repeat shows the
  loop plain when off or repeating-all and adds the "1" bar only in
  repeat-one. The glyph no longer previews the command A would send, which
  made it appear one state ahead.

### Fixes
- **Stale album art.** Servers only announce artwork when the album changes,
  not per-track. The client now tracks the album of the resident cover and
  only clears it when the album changes and no new artwork arrives within 3 s.
  Tracks within the same album keep their cover indefinitely.
- **Visualizer frames in groups.** Group mixes can timestamp visualizer
  frames at or behind arrival time, which made every frame "late" and killed
  the spectrum. Mildly stale frames (up to 1.5 s) are now clamped to "now"
  and rendered; only older frames are dropped, and the real lateness is
  logged (throttled) so the slack can be tuned.
- **`stream/end` closes the artwork stream** per artwork@v1: when the server
  ends the artwork role (or omits roles entirely), the resident cover and any
  pending transfer are discarded immediately.

### Notes
- The album-art thumbnail renders from the full-resolution decode as a
  128x128 RGBA8 GX texture with alpha-rounded corners; the blurred
  full-screen background is unchanged.

## v1.8.1 — 2026-12-04
Post-release protocol and interface work. Dolphin is the test target for
everything below; none of it has been re-verified on a real Wii yet.
### Playback and protocol
- **The advertised audio buffer is 90 % of the ring.** Music Assistant fills
  to `buffer_capacity`, not to `min_buffer_ms`, so advertising the whole ring
  aimed the server at ~99 % full and the 13 B/chunk accounting overhead tipped
  `audio_enqueue` into CAPACITY drops. 90 % leaves real headroom at every
  depth; `min_buffer_ms` still asks the server to keep 75 % queued. A 6000 ms
  Dolphin session still took an 8-chunk catch-up burst at 95 % — 300 ms of
  headroom against a ~500 ms burst — which left a 200 ms hole the playhead
  padded 5.6 s later. 90 % doubles the headroom to ~600 ms.
- **The visualizer advertises what it can actually hold.** `buffer_capacity`
  was a hardcoded 4096 while the ring holds `VIZ_RING - 1` = 127 frames, so
  the server was invited to overflow us. It is now derived from `VIZ_RING`.
- `client/hello` carries `client_id`, completing the documented field list.
- A server that accepts the socket but never sends `server/activate` is dropped
  after 30 s instead of holding the session open indefinitely.
- The audio chunk-duration guard no longer ends the session on a legal chunk
  larger than the *typical* 150 ms; the bound is now 1 s.
- The controller command mask, seek maximum, group volume and mute state are
  logged when the server advertises them.
### Modern interface
- **Scrolling title.** A title wider than the track bar holds, drifts left,
  holds at the end and snaps back, clipped to its own band. Time-based, so
  the scroll speed does not change with the redraw rate.
- **Buffered-ahead segment on the progress bar.** The darker accent run after
  the playhead is audio the Wii already holds, so a Wi-Fi stall is visible
  from the couch without opening Diagnostics. Hidden while dragging, because
  the seek preview is not the real playhead.
- Transient volume / mute / delay chip instead of replacing the footer hint.
- **A refused control names itself.** Pressing a greyed-out transport button
  or menu row reports "Next is not available on this server" instead of doing
  nothing silently, and that message outranks a transient chip.
- D-pad focus steps over transport slots the server does not allow, instead
  of parking the accent ring on a dead button.
- The text editor marks clipped text with `<` / `>` markers, and uses the
  pointing pose over the value line. The open palm is for the seek bar only.
- **Setup rows are one table per page.** Kind, action bits, optional handler
  and formatter live in a single `menu_item_t` entry; draw, hit test, d-pad
  and pointer read the same table. Adding an option is one line.
- **Setup pages scroll.** The visible row count is derived from the footer
  geometry, so a long page can no longer overlap the message line. A themed
  scrollbar appears when a page overflows; clicking its track jumps rows.
- **Seek step** option in Playback controls (5 / 10 / 30 / 60 s) drives the
  seek steppers instead of a hardcoded 10 s.
### Fixes
- **The Retro exit dialog no longer flickers.** Its console clear is latched
  once per opening rather than running on every ~4 Hz repaint.
- Boot lines are cached, so the handover to GX repaints all of them instead
  of leaving only the newest line on screen.
- `config.txt` is written through a temporary file with a `config.txt.bak`
  recovery path, and a recovered backup is clamped to the operator-intent
  bounds *before* it is promoted and rewritten.
- Active roles are matched by exact name from the array, not by substring of
  its JSON print (`player@v1` no longer matches `player@v10`).
- Volume / mute / delay / controller / pairing gestures pressed during the
  handshake stay pending until the transport is up instead of being dropped.
- A metadata update with an invalid timestamp no longer blanks Now Playing.
- Removed a dead editor return path in main.c that would have latched mute.
- **Role state survives an activate that omits `active_roles`.** Music
  Assistant sends `server/activate` with `activities:["playback"]` and no
  `active_roles` when playback starts. Deriving the role flags from the
  per-message array zeroed player/metadata/visualizer/controller/artwork on
  that message: audio was dropped as "no stream/clock", the spectrum closed,
  the clock stopped probing and every controller command including seek
  became unavailable. Flags now come from the retained role list; role names
  are still matched exactly.
- A fragment with both the "more" and "end" bits set is rejected as a protocol
  violation.
### Packaging and verification
- CI fails on any new compiler warning. The gate is written in POSIX sh:
  container jobs run under the image's `/bin/sh`, which has no `pipefail`.
- The Homebrew Channel package ships `THIRD_PARTY_NOTICES.md` again.
- README and AGENTS.md record Dolphin as a verified target for playback and
  UI, and explicitly not for LED behaviour or buffer timing.

## v1.8.0 — 2026-12-02

**First public release.** Verified on two original Wii consoles against Music
Assistant, and verified in the Dolphin emulator. Earlier entries below are
pre-release development history.

### Playback and protocol
- Sendspin client over plain `ws://` with Noise `KKpsk2_25519_ChaChaPoly_SHA256`
  inside. Roles: `player@v1`, `metadata@v1`, `visualizer@v1`, `controller@v1`,
  `artwork@v1`.
- Sample-accurate output through raw AI DMA (48 kHz / 16-bit, mono or stereo),
  scheduled against a two-state Kalman clock filter tracking offset and drift.
- **Controllable playback buffer**, 500–10000 ms (default 3000 ms). The arena is
  statically sized at 2 MiB and the setting moves the usable ceiling inside it.
  `min_buffer_ms` is reported at 75 % of the depth so a Wi-Fi blip is absorbed
  instead of heard. Changing it re-anchors the queue; `buffer_capacity` is
  advertised at connect, so a reconnect applies it fully.
- Grouped playback no longer discards audio: the scheduling horizon allows the
  group's send-ahead, and the ring capacity check is the overflow guard.
- Six-digit pairing code (CPACE-X25519-SHA512, draft-irtf-cfrg-cpace-21),
  gesture-gated and commit-and-reveal bound to the Noise handshake. Wrong codes
  retry with the same digits up to 20 rounds; the window lasts five minutes.
- `controller@v1` playback, seek, group volume/mute, repeat, shuffle and
  group-switch, gated by the server's advertised command list.
- Graceful shutdown sends `client/goodbye` reason `shutdown`; `server/unpair`
  removes the record, replies `unpaired` and closes.

### Modern interface
- GX-rendered Modern UI with blurred album artwork behind it, plus the original
  Retro text-console UI. Selectable in **Appearance**, persisted to `config.txt`.
- Seven colour themes: green, amber, blue, mono, cyan, purple, rose.
- **One layout grid.** Every Modern widget rect is a `PL_*` / `MENU_*` constant
  and the hit test reads the same constant. This fixed overlapping transport
  buttons, the server name running under MENU, and the seek band swallowing
  clicks meant for the transport row.
- **Focus follows the last input device.** Pointer movement highlights only what
  is under the pointer; a d-pad press reveals the navigation ring; the pointer
  leaving the screen clears the highlight. A press on empty space no longer
  falls through to a transport command.
- Clickable `-` / `+` steppers on every value row, so a pointer-only user can
  change every setting. **UI mode** is a single-click toggle, not a stepper.
- Dialogs (exit, save/discard) use the same glass panel and button language as
  the rest of the UI, and arrow keys move their selection.
- Panel opacity is two named presets: Now Playing is lighter than Setup so the
  artwork reads through by a controlled amount.
- Draggable seek bar with live preview, transport icons corrected
  (previous `|<`, next `>|`).

### Wii Remote pointer
- Three poses drawn as a two-pass silhouette: **pointing** idle, **closed grip**
  while A is held, **open palm** over the draggable seek bar (not a text field).
- Pose is read live inside the draw call. Caching it in a caller froze the grip
  pose for the whole keyboard session, because the editor and calibration loops
  do not call `ui_input()`.
- Rotates with the remote's roll (`orient.roll`), mirrors near the screen edges
  so it is never clipped, and is lightly low-passed so IR jitter reads as smooth
  motion. Redraws at full rate while pointing.

### Screen calibration
- New **Appearance → Screen calibration** (Modern UI). Full-edge test pattern
  with corner brackets, rulers, centre crosshair, 4:3 window and title-safe box,
  so whatever the TV cuts off is immediately obvious.
- Adjusts VI scan-out width and origin only; `fbWidth`/`efbHeight` are untouched,
  so GX rendering is unaffected. Saved to `config.txt` and applied at boot.
- The Wii has no HDMI/EDID, so this is operator calibration, not detection.
- **Hard raster limits.** `viXOrigin + viWidth` is bounded by 720 and vertical
  travel by the blanking margin. Exceeding them stopped the VI producing a valid
  retrace, which hung `VIDEO_WaitVSync()` and trapped the calibration loop.
- Escape is checked before any geometry work: B, HOME or on-screen CANCEL always
  leave. A belongs to the widget under the pointer and can never fall through to
  SAVE. The readout shows the effective VI geometry.

### Setup and configuration
- Everything is configurable on screen; editing `config.txt` is optional.
- On-screen keyboard for the server URL and player name, with a pointer-placeable
  insertion cursor, QWERTY layout, numeric keypad, and HOME save/discard.
- Automatic server discovery removed: a missing URL opens Setup so the operator
  enters the Sendspin WebSocket URL directly.
- DHCP moved to a monitored worker so the UI and HOME stay responsive; a stalled
  worker times out visibly instead of abandoning a live thread.
- Adjustable screen sleep (0–60 minutes). Only video is blacked; audio and
  networking continue, and any button wakes it.
- **Exit returns to the Homebrew Channel**, launching the HBC title directly so
  it works from a forwarder as well as from HBC, with `exit(0)` as a fallback.

### Disc-slot LED
- In-tree direct GPIO (bit 5 of `0xCD0000C0`); no third-party binary linked.
- Fades *into* the beat: tempo learned with an EMA that rejects wild intervals,
  one beat predicted ahead, 90 ms attack and 200 ms decay (280 ms on downbeats).
- Software PWM on its own canary-checked LWP worker, stopped and joined on exit
  with the pin forced low. Never driven from the audio IRQ.

### Performance
- Rounded rects, circles and gradients each emit **one** GX primitive batch;
  the old per-scanline path cost ~900 `GX_Begin`/`End` calls for a single panel.
- Glyph advances and atlas offsets cached at init, so measuring and drawing text
  never call `SYS_GetFontTexture` per character per frame.

### Diagnostics
- Rotating SD log with a 1 Hz heartbeat carrying
  `rx / late / gap / und / dma / heap / stk / dly / viz / vizlate / led / art`.
- **Diagnostics → Write stats to log.txt** dumps audio, drop, visualizer, heap,
  stack, credential, artwork and theme state in one press.
- Artwork residency (`art_ready`) is reported so a black background can be told
  apart from a missing texture.
- Boot records the framebuffer and untrimmed VI geometry and the console aspect
  ratio; every calibration change logs the resulting geometry.

### Packaging and verification
- Host known-answer tests for SHA-512/HMAC, the CPace draft-21 vector and the
  Sendspin pairing vectors; flow tests driving a full pairing round against a
  real CPace initiator; identity backup-recovery and out-of-range-value tests.
- Third-party sources pinned to immutable commits and SHA-256 verified.
- CI checks that `version.h`, `meta.xml`, README and this file agree, then builds
  the DOL and uploads the Homebrew Channel package as `WiiSpin-hbc`.
- Release zip ships `boot.dol`, `meta.xml`, `config.txt`, `icon.png`, README,
  LICENSE and third-party notices. Releases are opt-in.

### Known limitations
- 48 kHz / 16-bit analogue output only; the server resamples. No Opus or FLAC.
- Client-initiated only: the Wii does not advertise itself or listen for servers.
- No slot LED on Wii Mini, vWii or Dolphin. **Not tested on Wii U (vWii).**
- Dolphin is verified for playback, sync, metadata, artwork and both UIs. Its
  slot LED is absent by design and its networking is the host's, so buffer
  timing there is not representative of real hardware.
- Keys are seeded from timebase jitter across VSyncs — adequate for a LAN player,
  not a certified CSPRNG.
- Joining a group can wait before audio starts: Sendspin uses one send-ahead for
  the whole group, equal to the largest any member requests.
- Sometimes on first boot DHCP doesn't work restarting wii fixes.
  
## v1.7.0 — 2026-12-01

- Reconnects now join the previous network thread before reusing its shared
  state, and network-thread creation failures are surfaced and retried through
  the normal reconnect policy.
- Identity updates now use a checked temporary write with a backup recovery
  path, so interrupted SD writes do not replace the only valid identity file.
- Server timestamps and numeric fields are range-checked before conversion or
  use in playback scheduling; invalid clock, audio, visualizer, and metadata
  times are rejected.
- WebSocket sockets remain nonblocking after connect, with bounded send waits,
  strict URL port/path checks, and explicit HTTP upgrade status validation.
- Third-party downloads are pinned to immutable commits and verified against
  SHA-256 checksums. Release version metadata is checked in CI, and the HBC
  package now contains third-party notices. Host tests now cover identity
  backup recovery and out-of-range stored numeric values.
- Corrected the documented buffer default/capacity and removed the example LAN
  address from the shipped fallback configuration.
- Discovery now advances the display and flushes logs while waiting for
  mDNS/TCP probes, instead of appearing frozen with an empty log.
- If automatic discovery finds no server and `fallback_url` is empty, the
  player now reports "Didn't find server" and waits for a manual reconnect
  rather than starting a connection with an empty URL or retrying discovery
  continuously.

## v1.6.1 — 2026-11-25

Patch release. Grouped playback no longer discards audio, and the setup menu
fits the console properly. Verified on an original Wii against Music Assistant.

### Fixes

- **Grouped playback no longer throws audio away.** Chunks more than 3 s ahead
  were discarded, so joining a group whose send-ahead is larger than the Wii's
  left the player silent with an empty queue (`A=200`, `q=0`) until the wall
  clock caught up. The scheduling horizon now allows the group lead; the buffer
  capacity check in `audio_enqueue` remains the overflow guard. The same join
  now logs `A=0` with a full queue.
- **The setup box fits the screen.** The frame was 78 columns wide printed at
  column 1, putting its right `|` on the console's last column. Writing there
  wraps, and wrapping on the bottom rows scrolls — which clipped the right
  border and shifted the whole frame up. The grid is now measured with
  `CON_GetMetrics()` instead of assumed, every frame stays one column and one
  row inside the edge, and menu rows derive from the measured bottom.
- **Menu text no longer wipes the left border.** `box_row` printed the frame and
  then reprinted the inner text one column over to colour it; the console maps
  both columns to the same cell, so the reprint erased the `|` on every row that
  had text. Borders and text are now one string printed once.
- **Release notes show only the newest entry.** The release body was the whole
  changelog; it is now the top `## ` section, falling back to the full file if
  no section is found.

### Diagnostics

- Ahead-drop log lines carry the chunk's own `send_ahead`, the applied output
  delay and the current clock drift, so a server genuinely sending far ahead is
  distinguishable from a client mis-computing the local time.
- The measured console grid is logged once at boot.

### Known limitations

- **Joining a group can wait before audio starts.** Sendspin uses one
  send-ahead for the whole group, equal to the largest any member requests. If
  another player asks for a big lead the Wii inherits it and holds silence until
  the first chunk's timestamp — playing sooner would be out of sync. Solo
  playback starts immediately. Check the other player's `required_lead_time_ms`
  if the wait is long; it is not set by the Wii.

## v1.6.0 — 2026-11-25

Feature release. Pair your Wii with a six-digit code shown on the TV, and a
menu-driven interface with selectable colour themes. Verified on an original
Wii against Music Assistant.

### Six-digit pairing code

- **Pair without copying a token.** Music Assistant shows a pairing-code
  option for this player; open the pairing window on the Wii, and six large
  digits appear on the TV. Type them into Music Assistant and you are paired.
  The long `SP:0…` token is still available as a fallback.
- Implements **CPACE-X25519-SHA512** (draft-irtf-cfrg-cpace-21) in C: a
  25519 field backend with the Elligator2 generator map, the PAKE itself,
  the commitment/code/session-id helpers, and an in-tree SHA-512 and
  HMAC-SHA-512. No new third-party dependency.
- The attempt is **server-initiated and gesture-gated**. Music Assistant
  asks first; the code is only revealed after a physical button press on the
  Wiimote. A server that can drive our display through a role still cannot
  make us show a code it chose.
- Commit-and-reveal binds the code to the Noise handshake, the pairing
  attempt and the round. A wrong code retries with the **same** digits, up
  to 20 rounds, then aborts. The window lasts five minutes; an attempt times
  out after two.
- While the pairing window is open the output is muted and the disc LED is
  darkened, as the spec's out-channel hold requires. The stream and its
  timeline keep running.
- **Fixed `pairing_index` being off by one.** The first pairing activation
  since a handshake is 1, not 0. Music Assistant silently discards a lower
  index as a superseded attempt, which left both sides waiting forever with
  no error. This also affected the older token pairing flow.
- The client checks whether `identity.json` was actually written and logs the
  pairing count, so "Paired" cannot be reported for a pairing that would not
  survive a reboot.

### Menu-driven interface

- Drawing and button handling moved into a new `src/ui.c`. The player screen
  is unchanged; **B** now opens a boxed setup menu instead of a second page.
- Menu pages: **Server & connection**, **Pairing**, **Audio & sync**,
  **Appearance**, **Diagnostics**. Up/Down move, A selects, B goes back, and
  Left/Right changes a value only inside a submenu.
- **No button combinations remain.** `B+1`, `B+2`, `B+A` and `+`&`-` are menu
  rows now. Only `+/-` volume, `1` mute and `HOME` stay global, so the D-pad
  can no longer change your calibration by accident and `A` can no longer
  drop the connection mid-track.
- A live pairing code takes the whole screen and is drawn as 5×5 ASCII
  digits, readable from across the room.

### Colour themes

- Four themes on a black background: **green** (default), **amber**, **blue**
  and **mono**. The accent colours the headings, the menu cursor and the
  spectrum bars.
- New `ui_theme` key in `config.txt`, also selectable from Appearance. It
  persists across restarts. `viz_color` keeps its existing meaning.

### Fixes

- **Visualizer redraw rate.** Moving drawing into `ui.c` dropped the partial
  spectrum repaint, so the bars were only painted by the full-page redraw at
  ~4 Hz instead of ~20 Hz and looked like they were lagging. Restored, and
  gated so it never paints over the menu or the pairing-code screen.

### Verification

- 34 host known-answer checks against the draft-21 X25519 vector and the
  Sendspin pairing vectors, plus SHA-512 and HMAC RFC vectors.
- 37 host flow checks driving a full pairing round against a real CPace
  initiator: the confirmation tag, the commitment opening and both wrapped
  values are all verified.
- Both suites gate the release in CI, before the DOL is built.
- On hardware: paired first try, about 220 ms of protocol and crypto work,
  and the pairing survived a restart (`cred=lt` on the next boot).

### Notes

- SHA-512 is vendored in `src/hash512.c` rather than fetched: the SHA-1/SHA-256
  source we already use does not ship a SHA-512.
- Keys are still seeded from timebase jitter across VSyncs. Adequate for a
  LAN player, not a certified CSPRNG.

## v1.5.1 — 2026-11-25

Patch release. Connection and discovery fixes, verified on an original Wii
against Music Assistant.

### Fixes

- **Music Assistant sessions no longer drop at `group/update`.** A strict
  spec check added during the protocol audit required a 43-character
  base64url `group_id` and closed the connection otherwise. Music Assistant
  sends a different format, so every session died right after activation
  (`FATAL: group/update: bad group_id`) and looped reconnecting. The client
  now logs the id and its length and keeps playing; the field is
  informational and never routed on.
- **Discovery can no longer hang.** The hint TCP probe used a blocking
  `connect()`, so an unreachable server froze the app on "Searching for a
  Sendspin server..." with no way out except powering off. All discovery
  waits are now non-blocking and honour the 12 s budget.
- **HOME and A work during the scan.** HOME exits cleanly to the Homebrew
  Channel mid-search; A skips discovery and connects straight to
  `fallback_url`. The screen shows a spinner, elapsed seconds and the
  button hints.
- **Unreachable fallback fails fast.** The WebSocket connect is now
  non-blocking with a 5 s timeout and cancels on HOME, so a dead server
  drops into the normal backoff reconnect ("Reconnecting in N s") instead
  of freezing.

### SD-card wear

- Volume, mute and output-delay changes are debounced: at most one
  `identity.json` write per 2 s (Music Assistant can send rapid volume
  ramps), flushed on disconnect, before a reconnect, and on exit.
  `config.txt` saves are debounced the same way. Pairing writes remain
  immediate.

### Notes

- A power cut within the 2 s debounce window can lose the last
  volume/mute/delay change; everything else persists as before.
- The discovery budget is fixed at 12 s; a config key may follow.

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
- Reported `software_version` is now 1.5.1 (was hardcoded 1.0).
- `server/unpair` now sends `client/goodbye` reason `unpaired` and closes,
  per spec.
- `stream/end` respects the `roles` list instead of always ending both
  streams.
- `pairing_index` resets on in-band re-handshake; graceful exit sends
  `client/goodbye` reason `shutdown`.
- `identity.json` loading guards against missing/non-numeric fields.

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