# Changelog

## v1.8.0 — 2026-12-02

- Moved DHCP initialization to a monitored worker so the UI and HOME button stay
  responsive; a stalled worker times out visibly and HOME safely returns to the
  Wii menu instead of abandoning a live thread.
- Removed automatic server discovery; a missing server URL opens Setup, where
  the user can enter the Sendspin WebSocket URL directly.
- Added pointer-placeable insertion cursor and in-place editing to the text
  keyboard, plus a shared muted HOME confirmation menu in both UI modes.
- Added black Setup/no-art backgrounds, round playback controls with transport
  icons, and explicit A-button behavior for action versus numeric rows.
- Refined the keyboard with a QWERTY layout, free-moving pointer selection,
  a right-side numeric keypad, arrow-key navigation, +/- caret movement,
  HOME Save/Discard confirmation, and a prefilled
  `ws://****:8927/sendspin` URL template.
- Corrected centered playback glyphs, retained blurred artwork behind Modern
  Setup, and suppressed Retro spectrum updates while the HOME menu is open.
- Redrew the pointer as an outlined arrow and refreshed it during free movement;
  D-pad arrows now move dashboard focus and A activates the focused control.
- Cleared the full GX viewport to opaque black when switching to Retro and sent
  the Sendspin `client/goodbye` shutdown message before closing the session.
- HOME in the text editor now prompts to save, discard, or return to editing.
- Corrected Modern album-art orientation and changed text panels to translucent
  black.
- Simplified the Modern player into one translucent background overlay and added
  IR-pointer hover/click controls for previous, play/pause, and next.
- Enabled Wii Remote IR reporting at the dashboard's 640x480 coordinate size.
- Added Modern IR pointer hover/click for setup rows and text-entry keys; the
  dashboard now opens setup from its on-screen Menu button or the B shortcut.
- Reduced the opacity of Modern UI panels and selection fills so more album art
  shows through without adding rounded-rectangle drawing overhead.
- Fixed GX font atlas alignment and glyph sizing, enlarged setup text, and
  scaled the 640×480 UI to the active framebuffer dimensions.
- Added a GX-rendered Modern interface while retaining the original Retro
  console UI. Added selectable mode and colour themes, a blurred Sendspin
  album-art background, and an Appearance setting to switch modes.
- Negotiated `artwork@v1`, validated and reassembled bounded image transfers,
  and decoded 128×128 album images for the Modern background.
- Added an adjustable screen-sleep timeout in the Appearance menu. The display
  goes black after inactivity and wakes on Wiimote input without interrupting
  playback; the timeout is saved in `config.txt`.
- Added an on-screen keyboard for the server URL and player
  name, plus menu toggles for unpaired playback and automatic reconnection.
  Edited connection settings reconnect so they take effect.
- Negotiated `controller@v1` and added playback, seek, group volume/mute,
  repeat, shuffle, and group-switch commands, gated by the server's advertised
  supported-command list.
- Corrected the play and next icons to point right, with a leading bar on the
  next icon. Preserved decoded album artwork across temporary role loss and
  reconnects so UI changes do not leave the background blank.
- Refined the Modern interface with glass panels, rounded controls, an
  original hand-shaped Wii Remote pointer, and a draggable playback seek bar.
- Added cyan, purple and rose themes alongside the existing four palettes.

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