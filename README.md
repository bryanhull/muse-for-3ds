# Muse for 3DS

Meta Muse chat client + gadget for the Nintendo 3DS (development build),
with a citro2d interface restyled after the Muse phone app's light theme:
near-white `#FAFAFA` canvas, floating white pills and cards with soft shadows,
the official Muse squiggle in a round logo pill, Jolly (Muse's default mascot,
or your own Muse avatar once signed in) overlapping the "Muse / is responding…"
header card, gray Muse bubbles and pale-blue user bubbles.

![Muse for Nintendo 3DS](docs/screenshots/hero.png)

## Screenshots

All shots are rendered from `source/ui.c` itself at the 3DS's native
400x240 / 320x240 screens (via the host preview harness, dressed up by
`tools/make-screenshots.py`).

| Sign in | Home | Chat |
| --- | --- | --- |
| ![Sign-in instructions](docs/screenshots/signin.png) | ![Home screen with Jolly](docs/screenshots/home.png) | ![Chat with a streaming reply](docs/screenshots/chat.png) |
| **Push-to-talk** — hold `L`/`R` to record a voice note | **Sideways mode** — hold the console sideways, `L`/`R` under your thumbs | **Auto-rotate** — `ZL` lets the screens follow how you hold it |
| ![Recording a voice note](docs/screenshots/recording.png) | ![Sideways mode while recording](docs/screenshots/sideways.png) | ![Auto-rotate toggled on](docs/screenshots/autorotate.png) |
| **Settings** — `ZR` opens the sheet: auto-rotate, orientation, forget pairing | **Forget pairing** — asks for a second `A` before wiping | |
| ![Settings sheet](docs/screenshots/settings.png) | ![Forget pairing confirmation](docs/screenshots/settings_confirm.png) | |

## Build

```
bash build.sh          # devkitPro devkitARM in PATH (MSYS2)
make cia               # optional: build muse.cia (needs tools/bin from make tools)
```

Outputs: `muse.3dsx`, `muse.elf`, `muse.smdh` (+ `muse.cia`).

## Run (Azahar)

```
azahar.exe C:\developer\muse-for-3ds\muse.3dsx
```

Azahar SD card: `%APPDATA%\Azahar\sdmc\muse\` (cookie.txt, node_id.txt, app.log).

Note: Azahar's OpenGL renderer needs an active (unlocked) desktop; if OpenGL
fails to initialize ("OpenGL shared contexts are not supported"), switch
Settings -> Graphics -> Graphics API (or set `graphics_api=0` under `[Renderer]`
in `%APPDATA%\Azahar\config\qt-config.ini`) and relaunch.

## Run on a physical 3DS

Needs custom firmware (Luma3DS): either the Homebrew Launcher (`.3dsx`) or FBI
(`.cia`). Connect the console to Wi-Fi for online chat.

### Option A — 3DSX via 3dslink (fastest iteration)

1. On the 3DS, open the Homebrew Launcher (Rosalina: `L+Down+SELECT` ->
   Homebrew Launcher). Its netloader listens on UDP 17490 while the menu is open.
2. From the PC (rebuild first with `bash build.sh` if sources changed):

   ```
   C:\devkitPro\tools\bin\3dslink.exe -a <3ds-ip> C:\developer\muse-for-3ds\muse.3dsx
   ```

   `-a` is optional (3dslink broadcasts when omitted); passing the IP shown on
   the Homebrew Launcher screen is more reliable.
3. Or copy `muse.3dsx` + `muse.smdh` to `sd:/3ds/muse/` and launch "Muse" from
   the Homebrew Launcher.

### Option B — CIA (home-menu install)

1. `bash tools/get-cia-tools.sh` once (downloads makerom + bannertool into
   `tools/bin/`), then build with `make cia` through devkitPro's MSYS2 shell.
2. Copy `muse.cia` to the SD card and install it with FBI (SD install, or FBI's
   remote install). Needs Luma3DS signature patches (default in current Luma3DS).
3. "Muse" then appears on the home menu (title ID `0x0FC1A6`).

### Three ways to sign in

See the **[sign-in guide](SIGN-IN.md)** for installation, pairing and privacy details.
Use the D-pad and `A` or tap an option. `B` cancels. A saved login reconnects
automatically. `Y` forgets local account data and returns to the menu.

| Method | Setup |
| --- | --- |
| **Pair with Muse** (experimental) | Approve a new gadget in the Muse phone app using a one-time Bluetooth LE Linux helper and your personal SDK token. Transfer the device credentials to the 3DS, which then connects over Wi-Fi independently. |
| **Connect over LAN** | Use the local browser or Python companion to encrypt your own manually supplied Muse web session. Choose one launch or save on SD. |
| **Use SD card** | Load `muse/once.txt` for one launch or `muse/cookie.txt` across launches. |

| Scan in the companion | Compare the codes on both devices |
| --- | --- |
| ![Synthetic pairing example](docs/screenshots/pair.png) | ![LAN confirmation](docs/screenshots/confirm.png) |

The Muse iOS app handles Bluetooth approval on the helper. Only the companion
scans the console QR. No direct phone-only approval is implemented. Never share
a real QR, key or session. Stored credentials are plaintext on SD. The console
accepts an encrypted packet only during explicit setup and requires local approval.

Press `X` to reconnect after an interruption. The client retries with
increasing delays. Individual web requests, DNS, TCP, TLS, upgrades and writes
can still stall the UI.

### Reader, choices and sleep

| Paged reply | Stylus choices |
| --- | --- |
| ![Reader on the upper display](docs/screenshots/reader.png) | ![Two tappable answers](docs/screenshots/choices.png) |

Tap a Muse reply to pin a larger copy above the conversation. Use Up and Down
to page, drag below to browse, and press B to close. Rotation keeps your
place. A new answer leaves the pinned text in view. The history holds up to
60 bubbles with a 6,000-byte buffer per message. Longer text may be clipped.
The font includes Latin-1 and common punctuation. Unsupported characters
display as question marks.

Press Right in the reader to start or stop **experimental local speech**.
Playback uses the console DSP and a synthetic English voice. Numbers and
non-English text may be skipped. The server still returns text.
For supported option widgets, tap one of up to four short choices to send
its label as text. The client does not execute links or remote actions.

After sleep the client tries to restore the same chat for the same account.
It can recover one interrupted text submission in memory. Check the chat
before resending with A. Messages are never automatically resent. Changing
chats or forgetting the account clears the draft.

### Battery and sleeping VMs

The top-right of the top screen shows the battery percentage and a small
battery glyph (green above 40%, amber at 40%, red at 20% or less, with a blue
bolt and fill while charging), refreshed every 5 seconds from PTMU. It stays
in the corner in upright and sideways layouts and is hidden if the battery
reading is unavailable.

Muse suspends idle VMs; the gateway then answers the WebSocket upgrade with
HTTP 502/503/504. Instead of showing an error, the client asks Muse to wake
the VM (`POST https://api.muse.ai/vm/wake` with the paired device token, or
`POST https://muse.ai/api/hatch/vm/wake` with a web cookie), shows
"Waking Muse VM... N s" on both screens, and retries the connection every
3 seconds for up to 150 seconds. Press `X` to retry immediately. If the wake
is refused or times out, the error card says so and the console can be woken
from the Muse app.

### Hardware checklist

- [ ] Verify startup with no credentials, both file modes and a refused session.
- [ ] Pair with an iPhone and Linux helper. Disconnect the helper, restart and renew the device session.
- [ ] Test LAN scanning, manual key entry, cancellation, timeout and both save choices.
- [ ] Test main and side chats, new threads, interrupted sends and sleep recovery.
- [ ] Check B cancels recording, release sends once and the 15-second limit works.
- [ ] Check long answers, touch targets and rotation in both directions.
- [ ] Test speech startup, stop, microphone handoff and sustained playback.
- [ ] Check the battery readout updates and shows the charging bolt in upright and rotated layouts.
- [ ] Let the Muse VM sleep, connect and confirm the wake progress and automatic reconnect.
- [ ] Confirm Y removes private files and the next account sees no previous data.

## Screens

Top screen (light app canvas `#FFFFFF` -> `#F7F7F8`)
- Header: round white logo pill with the Muse squiggle (left), white card with
  Jolly's face badge (or a round crop of your Muse avatar's head) overlapping
  its top edge and "Muse" + a status subtitle such as
  "is responding…" (center), white status pill (Online / Thinking / Listening /
  Connecting / Offline / Sign in) with a coloured dot (right). The free strip
  above the pill shows the battery percentage and glyph at the top-right.
- The sign-in menu offers device pairing, encrypted LAN transfer and SD setup.
- Home: full-body Jolly (or your Muse avatar) standing on a soft shadow,
  bobbing gently and waving (bouncy with a faint blue halo while Muse is
  thinking or listening), wordmark, "for Nintendo 3DS", a hint line; errors are
  shown in red.

Bottom screen (canvas `#FAFAFA`)
- Chat history with word-wrapped, avatar-less bubbles: gray `#EAEAEC` on the
  left for Muse, pale blue `#CEE7FD` with dark text on the right for you.
- Streaming reply text; gray three-dot typing bubble while Muse is thinking.
- Empty states (waiting for sign-in, "Say hi to Muse", offline) with a small
  Jolly or your Muse avatar.
- Floating white input pill with the neutral `A` badge and placeholder "Message"
  (or the contextual hint). When online it also carries two rounded chips:
  **"B chats"** (tap to open the chat picker, same as `B`) and **"L/R talk"**
  (hold to record a voice note, release to send, same as holding `L`/`R`);
  both highlight blue while pressed. While recording the pill becomes a live
  strip: pulsing red dot, "Listening…", "Release to send".
- White "Newest ▼" chip when scrolled up in a long conversation.
- In a side chat: a floating white pill at the top-left with a blue dot and the
  side chat's title, and the top header card shows that title over a blue
  "side chat" subtitle instead of "Muse / online".
- Chat picker sheet (press `B`): "Chats" header with a refresh indicator,
  rounded white rows for "New side chat", the main chat and every side chat
  (title, unread blue dot / pinned amber dot, "Current" tag on the open one),
  blue outline on the selected row, thin scrollbar, and an
  "A open • B back • Drag to scroll" footer. Loading, error and empty states
  are shown inline.

### Sideways mode (screen rotation)

`SELECT` turns both screens together so the console can be held sideways
(e.g. with L/R under the thumbs): upright -> rotated for holding the console
turned 90 degrees clockwise (top screen ends up on the right) -> rotated for
holding it turned 90 degrees counter-clockwise (top screen on the left) ->
upright. The choice is saved in `sdmc:/muse/rotation.txt` and restored on the
next launch.

Rotated screens are not a squashed landscape frame: the UI reflows to a
portrait canvas (top 240x400, bottom 240x320) and the citro2d view matrix
(`C2D_ViewTranslate` + `C2D_ViewRotate`) turns it onto the physical 400x240 /
320x240 screens 1:1, so text stays pixel-crisp. The portrait layout keeps the
same header (logo + status pills on one row, "Muse" card underneath), centres
the SD setup instructions, gives Jolly more height on the home
screen, and widens the chat view to 284 px with narrower bubbles.

#### Auto-rotate (motion sensor)

`ZL` toggles auto-rotate: while it is on, the 3DS motion sensors turn the
screens by themselves to match how the console is held — upright, turned 90°
clockwise (top screen on the right) or 90° counter-clockwise (top screen on
the left). A snackbar confirms the toggle ("Auto-rotate on • ZL toggles" /
"Auto-rotate off"), the home hint swaps "SELECT rotates" for "Auto-rotate",
and the setting is saved in `sdmc:/muse/autorotate.txt` (restored on launch;
off by default). The same toggle is the first row of the `ZR` settings sheet
(see [Settings](#settings-zr)).

- The 3DS has a 3-axis gyroscope **and** a 3-axis accelerometer. Steady
  orientation comes from the accelerometer (`hidAccelRead`, gravity vector in
  device coordinates, ~512 counts per g): upright reads `(0, -g, 0)`, turned
  clockwise `(+g, 0, 0)`, counter-clockwise `(-g, 0, 0)`. The gyro only
  measures rotation speed and would drift, so it is not needed. The
  accelerometer is only enabled while auto-rotate is on
  (`HIDUSER_EnableAccelerometer` / `HIDUSER_DisableAccelerometer`).
- `source/motion.c` classifies gravity into an orientation: the in-plane
  component must clearly point at one axis (within ~41°), lying flat
  (gravity along Z), diagonal and upside-down readings are ignored, and a new
  orientation has to stay put for 350 ms before the screens turn, so twisting
  the console through the diagonal doesn't flicker and a knock doesn't flip
  the UI.
- Pressing `SELECT` while auto-rotate is on turns auto-rotate off and cycles
  the manual orientation from where the screen currently is (manual override,
  like rotation lock).
- In Azahar the emulated motion device is `motion_emu`: hold the right mouse
  button in the render window and drag horizontally to tilt the console (or
  connect a controller with motion / a DSU server); the default is upright
  `(0, -512, 0)`.

### Push-to-talk (L / R)

While connected, hold `L` or `R` to record the 3DS microphone and release to
send the take to Muse as a voice note. With the screens rotated sideways
(`SELECT`), `L` and `R` sit under your thumbs like a walkie-talkie.

- While held, the status pill and header switch to **Listening**, a red-dot
  "Listening" bubble with live level bars and elapsed time appears in the chat,
  and the input pill shows "Release to send".
- On release the take is trimmed (last 80 ms, so the shoulder-button click
  doesn't end the note) and posted to `POST /chat/stream` as
  `{"message":"<plain-text voice instruction>","output_modality":"text","session_id":"<active side chat, when in one>","items":[{"type":"file","mime_type":"audio/wav","filename":"voice_note.wav","data_base64":"…"}]}`
  — the same body the ESP32 gadget sends (plus `session_id` when a side chat is open). Audio is 16-bit mono PCM from the
  3DS mic's 16 kHz mode (`MICU_SAMPLE_RATE_16360`, 16364.479 Hz actual), wrapped
  in a 44-byte RIFF/WAVE header with exact sizes and base64-encoded incrementally in chunks of up to 3,072 input bytes.
- Press B while holding the shoulder button to discard a take.
- The transcript arrives as a `message.user` row on `/chat/subscribe`
  (`"<transcript>\n[file:audio/wav …]"`, or `"[Voice note]"` before it is ready)
  and replaces the "Voice note" placeholder bubble; the reply then streams in
  as usual.
- A press shorter than 0.3 s is treated as a tap and dropped. Recording stops
  automatically at 15 s and sends what it has (ring buffer holds ~18 s). If no
  reply arrives within 60 s the turn is abandoned locally with a message.

### Side chats

Muse keeps "side chats" (threads) next to the main conversation. The 3DS
client can browse them and chat in any of them:

- Press `B` while connected to open the bottom-screen chat picker. The list
  comes from `GET /api/session/list?include_peer_sidechats=true` (newest first,
  main chat at the top; unread/pinned flags come from the server). Navigate
  with the D-pad / Circle Pad / C-Stick (hold to repeat), open with `A` or by
  tapping a row, scroll long lists by dragging, close with `B`.
- Switching chats calls `POST /chat/subscribe` with that chat's `session_id`
  (empty body for the main chat), then replays the last 20 messages from
  `GET /chat/history?limit=20&session_id=…` into the bubbles (only
  `message.user` / `message.assistant` rows; `[image:…]` / `[file:…]`
  placeholders are stripped). If a side chat disappeared server-side the link
  falls back to the main chat.
- "New side chat" generates a fresh UUID `session_id` locally and shows a
  "New side chat / Type a message to start it" empty state. The first message
  sent (`POST /chat/stream` with `"session_id":"<uuid>"`) creates the thread on
  the server (the ack reports `is_thread: true` and the same id), the link then
  subscribes to it, and the header title switches to your first message (the
  server's generated title replaces it on the next list refresh).
- Text (`A`) and voice notes (`L`/`R`) both go to the active chat: the voice
  body gains `"session_id":"…"` next to `items` when a side chat is open.
  Replies stream into whichever chat is on screen; switching chats cancels an
  in-flight turn and closes the old subscription cleanly.

### Settings (ZR)

`ZR` opens a full-bottom settings sheet from any steady state — sign-in,
offline or connected. It is a modal sheet like the chat picker: chat actions
are suspended while it is open, `B` or `ZR` closes it, and the link keeps
pumping in the background so the chat stays connected. The top screen keeps
showing the chat / home / sign-in state. Rows:

| Row | Control | Behaviour |
|---|---|---|
| **Auto-rotate** | toggle switch | Same as `ZL`: enables/disables the accelerometer-driven rotation. Saved immediately to `sdmc:/muse/autorotate.txt` |
| **Screen orientation** | `A` or `LEFT`/`RIGHT` cycles | Upright → Clockwise → Counter-clockwise → Upright, same as `SELECT`. Changing it turns auto-rotate off. Saved to `sdmc:/muse/rotation.txt` |
| **Forget pairing** | `A` twice | First `A` arms a 4-second confirmation ("Press A again to confirm", footer switches to "A confirms • B cancels"); `B`, closing the sheet, sleep or the timeout disarms it; a second `A` erases the saved sign-in and returns to sign-in. Dimmed ("Not signed in") when there are no credentials |

- Navigate with the D-pad / Circle Pad / C-Stick up-down (hold repeats);
  selection clamps at the top and bottom. Touch: tap a row to activate it;
  drags don't misfire.
- `ZL` and `SELECT` still work while the sheet is open, and the switch /
  orientation row always reflect the live state.
- `Y` (the immediate forget shortcut) is ignored while the sheet is open so
  the confirmed row is the only forget path there. `START` still quits.
- Settings take effect instantly and are written through on every change;
  closing the sheet never reverts anything. Both files are 2-byte values read
  back at startup with the same tolerant defaults as before (off / upright).
- On the host, `tests/render.c` covers navigation, hold-repeat, the event
  queue, the two-step/timeout/wrap-safe confirmation, the disabled row, touch
  mapping in all three orientations and the GPU object budget.

## Controls

- `A` — type a message (software keyboard) / open the selected setup method when signed out
  (tapping the input pill on the touch screen does the same)
- `B` — open the chat picker (side chats); in the picker: `A` opens the
  selected chat, `B` closes, up/down navigates (hold repeats), touch taps a row
  or drags to scroll
- `L` / `R` — hold to record a voice note, release to send it
- `X` — reconnect (also retries waking a sleeping Muse VM immediately)
- `Y` — forget local account data and sign in again immediately (ignored while the settings sheet is open; use its confirmed Forget pairing row there)
- `SELECT` — rotate both screens 90 degrees (upright / clockwise / counter-clockwise); turns auto-rotate off if it was on
- `ZL` — toggle auto-rotate (screens follow how the console is held, via the motion sensor)
- `ZR` — open/close the settings sheet (auto-rotate toggle, screen orientation, forget pairing); in the sheet: up/down navigates, `A` changes/toggles, `LEFT`/`RIGHT` cycles orientation, `B` cancels a confirmation or closes
- `D-pad` / `C-pad` / `C-stick` up-down — scroll the chat (hold to repeat); `RIGHT` — jump to newest
- Touch screen — tap the input pill ("A Message") to open the keyboard and type; tap the "B chats" chip to open the chat picker; hold the "L/R talk" chip to record a voice note and release to send it; drag the conversation to scroll back; tap the "Newest ▼" chip to jump to the latest message; in the picker, tap a chat to open it or drag to scroll
- `START` — exit

## Colours

Light-theme tokens sampled from the Muse phone app (promo video frames) plus the
Muse blue brand tokens from the muse.ai CSS, defined at the top of `source/ui.c`:

| role | token / source | hex |
| --- | --- | --- |
| bottom background | app light canvas | `#FAFAFA` |
| top background | gradient | `#FFFFFF` -> `#F7F7F8` |
| surfaces (pills, cards, input) | app card white | `#FFFFFF` |
| neutral chip / `A` badge | | `#F0F0F2` |
| accent (Muse blue) | `--hatch-accent` | `#4B93FF` |
| accent hover | `--hatch-accent-hover` | `#82B4FF` |
| brand blue gradient (thinking halo) | `--blue-650` / gradient | `#0064D4` / `#7CC9FF` -> `#0088FF` |
| logo mark | official SVG gradient start | `#0082FB` |
| primary text / ink | | `#0E0F11` |
| secondary text / placeholder | | `#6B6E73` / `#88898B` |
| user bubble | app light user bubble (dark text) | `#CEE7FD` |
| Muse bubble | app light agent bubble | `#EAEAEC` |
| online / thinking / offline dot | | `#27B934` / `#F3B628` / `#FF6972` |
| error text | | `#D22F3C` |
| hairlines | | `#E4E4E7` |

Jolly (Muse's default mascot: a cream, furry yeti-like creature with a smooth
face, black bead eyes, rosy cheeks and a tiny smile) is drawn entirely from
citro2d primitives in `draw_jolly()` / `draw_jolly_face()` — no texture — so it
stays crisp at every size and can blink, bob and wave. Its colours were sampled
from Meta's official Jolly renders: fur `#F4EAD9`, fur shadow `#E3D3BB`, hood
rim `#E9DAC4`, face `#F8E8DC`, cheeks `#F2B3AD`, eyes `#1C1614`.

### Your Muse avatar

When you sign in, the client also shows the avatar your Muse account currently
uses, fetched through the Gadget API on the same Noise session
(`GET /api/gadget/identity` -> `result.avatar.image.light`, or `dark` when
there is no light rendition, with `&size=256&format=jpeg` appended when the
server offers a JPEG rendition). The JPEG is decoded on-device with
`stb_image`, its plain light background is flood-filled away from the borders
(leaving a soft transparent edge), and it is uploaded as an RGBA8 texture at
256x256 plus a 64x64 circular head-crop badge. Wherever Jolly would be drawn
(full figure on home / empty states, face badge in the header) the avatar
takes its place; if anything fails, or offline before an avatar was cached,
the procedural Jolly is drawn instead.

The last downloaded image is cached on the SD card as `sdmc:/muse/avatar.jpg`
with its owning VM id and `updated_ms` revision in `sdmc:/muse/avatar.txt`, so
it is displayed only after confirming the account on connection. On each connection the
client asks for the identity again; an unchanged revision skips the image
download, a changed one replaces the cache, and a different VM id drops the
old avatar. The identity is also re-checked every 10 minutes while online.

`resources/icon.png` (the home-menu / Azahar icon) is drawn by `tools/make-art.py`
from the same Jolly design: a cream furry hood with a rounded face, glossy bead
eyes, rosy cheeks, a tiny smile and arms hanging down the sides to the base,
on the dark app tile. The `banner.png` strip shown by the 3DS home menu still
uses the earlier dark-blue orb styling.

## Layout

```
include/  net.h tls.h http.h ws.h muse_link.h signin_server.h platform.h
          ui.h avatar.h ui_atlas.h (generated by tools/make-font.py)
          ui_logo.h (generated by tools/make-logo.py) voice.h motion.h
source/   net.c tls.c http.c ws.c muse_link.cpp speech.c main.c
          sys_platform.c ui.c avatar.c voice.c motion.c
third_party/ mbedtls cjson noise_core stb speech qrcode jsqr
resources/ icon.png banner.png banner.wav muse-logo.svg (official Muse mark)
tools/    make-font.py  (glyph atlas -> include/ui_atlas.h)
          make-logo.py  (Muse squiggle mark -> include/ui_logo.h)
          make-art.py   (Jolly icon + banner -> resources/)
          make-screenshots.py (README shots -> docs/screenshots/)
          ui_preview/   (host-side preview of source/ui.c, see below)
docs/     screenshots/  (README hero + feature shots)
```

## UI preview (no emulator needed)

`source/ui.c` also compiles on the host against stub 3DS headers and a small
software framebuffer, so layout and branding can be iterated in seconds:

```
python -m pip install pillow ziglang==0.15.2
python tests/run.py .
bash tools/ui_preview/build.sh            # all scenarios
bash tools/ui_preview/build.sh chat       # one scenario
```

Frames are written to `tools/ui_preview/out/*.png` (top screen above bottom
screen). `python tools/make-screenshots.py` then composes the README images in
`docs/screenshots/` (console mockups, shadows, hero banner) from those frames.
Scenarios: `signin`, `home`, `battery_low`, `battery_charging`, `thinking`,
`chat`, `recording`, `voice`, `reader`, `choices`, `offline`, `waking`,
`autorotate`, `side_chat`, `picker`, `new_side`, plus rotated
variants `*_cw` and `*_ccw`. Each rotated scenario also gets a
`*_held.png` showing the screens as the player sees them while holding the
console sideways (both panels upright, side by side). The preview stub mirrors
citro2d's view matrix (`C2D_ViewReset` / `C2D_ViewTranslate` /
`C2D_ViewRotate`) so the rotated layouts can be checked without the emulator.

### 3DS rendering notes (things the host preview cannot catch)

- `C3D_TexUpload` is a raw copy: the linear glyph atlas must be Morton-swizzled
  into 8x8 tiles (`morton8` / `swizzle_atlas_la8` in `source/ui.c`), and LA8
  texels are stored `[alpha, luminance]` in memory (verified byte-for-byte
  against `tex3ds -f la8` output).
- `Tex3DS_SubTexture` v coordinates are bottom-up, as produced by tex3ds:
  `top = 1 - y/H`, `bottom = 1 - (y+h)/H`. If `top < bottom`, citro2d treats
  the subtexture as rotated 90 degrees CCW (`Tex3DS_SubTextureRotated`), which
  scrambles glyphs. The preview stub mirrors this logic.
- citro2d's depth test lets higher `z` win regardless of draw order, and text
  images are drawn at `z = 0.5` above solid fills at `z = 0`. On hardware a
  later solid fill therefore cannot hide earlier text. Overlays that must cover
  message text (the "Newest" chip, the side-chat chip, the top scrim and the
  toast) raise the shared `s_z` layer to `0.5` before drawing; the chat picker
  sheet skips drawing the chat underneath entirely, and only draws rows that fit
  fully between its header and footer bars. The host preview ignores z, so this
  only shows up in the emulator.

## Verification and licensing

Run `bash tests/transfer.sh` from the checkout on Linux with a C compiler,
Python 3, cryptography and Node.js 24. This tests synthetic Python and browser
packets against the C receiver using local socket pairs.

Pushes to main and pull requests run offline protocol, rendering, input and speech
checks plus a clean devkitARM build. Manually running the workflow also
requests CIA packaging. Host checks use synthetic events and a software
renderer. Live account, DSP, memory pressure and physical controls still
need device testing for this version.

Original project code is available under the [MIT license](LICENSE).
[Dependencies](THIRD_PARTY.md), external artwork, branding and trademarks
retain their respective terms.
