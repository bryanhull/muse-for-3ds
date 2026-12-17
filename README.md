# Muse for 3DS

Meta Muse chat client + gadget for the Nintendo 3DS (tested on Azahar / New 3DS),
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

| Sign in from your phone | Home | Chat |
| --- | --- | --- |
| ![Sign-in screen with QR code](docs/screenshots/signin.png) | ![Home screen with Jolly](docs/screenshots/home.png) | ![Chat with a streaming reply](docs/screenshots/chat.png) |
| **Push-to-talk** — hold `L`/`R` to record a voice note | **Sideways mode** — hold the console sideways, `L`/`R` under your thumbs | **Auto-rotate** — `ZL` lets the screens follow how you hold it |
| ![Recording a voice note](docs/screenshots/recording.png) | ![Sideways mode while recording](docs/screenshots/sideways.png) | ![Auto-rotate toggled on](docs/screenshots/autorotate.png) |

## Build

```
bash build.sh          # devkitPro devkitARM in PATH (MSYS2)
make cia               # optional: build muse.cia (needs tools/bin from make tools)
```

Outputs: `muse.3dsx`, `muse.elf`, `muse.smdh` (+ `muse.cia`). The build
embeds `git describe --tags --always --dirty` (short commit, `-dirty` for local
edits, `dev` without git) and shows it at the top-left of the top screen.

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
(`.cia`). Put the console on the same 2.4 GHz Wi-Fi network as the phone/PC
used for sign-in.

### Option A — 3DSX via 3dslink (fastest iteration)

1. On the 3DS, open the Homebrew Launcher (Rosalina: `L+Down+SELECT` ->
   Homebrew Launcher), then press `Y` to start the "3dslink NetLoader" entry
   (the bottom screen changes to "Waiting for 3dslink to connect…"). It
   listens on TCP/UDP port 17491 until a push arrives.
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

### Sign in and SD card files

First launch shows the QR code and `http://<3ds-ip>:8080/`. Open it on a
phone/PC on the same network and paste the `hatch_sess` cookie as in the Azahar
section. When the last connection attempt failed, the page shows the error in
a red "Last connection error" card; `GET http://<3ds-ip>:8080/diag` returns the
same information as plain text (build id, last error and the tail of
`sd:/muse/app.log`) for remote troubleshooting. On real hardware `sdmc:/` is the
SD card root:

- `sd:/muse/cookie.txt` — saved `hatch_sess` cookie (delete to force sign-in again)
- `sd:/muse/node_id.txt` — persistent gadget node id
- `sd:/muse/app.log` — diagnostics, rewritten on each launch
- `sd:/muse/rotation.txt`, `sd:/muse/autorotate.txt` — screen orientation settings

### Hardware notes

- 3DS Wi-Fi is 2.4 GHz only and WPA2 (no 5 GHz-only or WPA3-only networks, no
  captive portals); on Old 3DS/2DS make sure the wireless switch is on.
- TLS certificate checks use the console RTC (`osGetTime`), so the system clock
  must be correct (date and time) or the `muse.ai` / gateway handshake fails
  with a certificate error.
- The LAN sign-in page needs the phone/PC and the 3DS on the same subnet; guest
  networks / AP isolation block it.
- Logs live on the SD card, not in the emulator folder: read `muse/app.log` from
  a PC card reader if the console shows an error, or fetch `/diag` while the
  sign-in page is up.
- If the gateway answers `HTTP 502/503/504` (e.g. `gateway refused the upgrade
  (HTTP 502: … x-hatch-resolution-status: fail_ip_registry_not_found)`), the
  Muse VM is asleep. The app wakes it by itself: it calls
  `POST https://muse.ai/api/hatch/vm/wake` with the stored `hatch_sess` cookie
  (the same request the web client makes before dialling the gateway; the
  route requires the browser `Sec-Fetch-Site/Mode/Dest` headers), then retries
  the upgrade every 3 s for up to 150 s while the top/bottom screens show
  `Waking Muse VM… <n> s`. `X` retries immediately. If wake is refused (e.g.
  HTTP 403) or the VM still does not answer, the sign-in page opens with the
  error card; waking the VM on muse.ai and pressing `X` then connects.

### Test checklist on hardware

- [ ] Boot: crisp UI, Jolly, QR code, no `Wi-Fi failed to start`
- [ ] Top-right of the top screen shows battery percentage + glyph; plugging/unplugging the charger switches to the blue bolt within ~5 s
- [ ] With the Muse VM asleep: boot shows `Waking Muse VM… <n> s` and connects by itself once the VM boots; `X` retries immediately
- [ ] `curl http://<3ds-ip>:8080/` from the PC returns the sign-in page
- [ ] Wrong cookie -> rejected (HTTP 401) and the sign-in screen returns
- [ ] Real cookie -> status Online; `A` -> software keyboard -> streaming reply
- [ ] Hold `L`/`R` -> recording UI -> release -> voice note sent, transcript + reply
- [ ] `SELECT` cycles upright / clockwise / counter-clockwise; `rotation.txt` updates
- [ ] `ZL` toggles auto-rotate; tilting the console turns the screens; `autorotate.txt` updates
- [ ] `B` opens the chat picker; picking a side chat replays its history and sends replies into it
- [ ] "New side chat" -> first message creates the thread and shows up in the picker
- [ ] `X` reconnects, `Y` forgets the cookie, `START` exits

## Sign in (no BLE, no Muse app needed)

1. First run shows a QR code and `http://<3ds-ip>:8080/` on the top screen.
2. Open that URL on a phone/PC on the same Wi-Fi, sign in at muse.ai in a
   browser, copy the `hatch_sess` cookie value (DevTools -> Application ->
   Cookies -> https://muse.ai) and paste it into the page.
3. The console stores the cookie on SD (`sdmc:/muse/cookie.txt`), runs the web
   chain (`GET /api/session`, `POST /api/hatch/token`), dials
   `wss://hatch.metaaivm.com/v1/noise` (Noise_XX_25519_AESGCM_SHA256), registers
   as a gadget (`link.register` on `POST /link-control`) and subscribes to chat
   events (`POST /chat/subscribe`). If the gateway answers 502/503/504 the VM
   is suspended: the app calls `POST /api/hatch/vm/wake` and retries until the
   VM is up (see Hardware notes).
4. If muse.ai rejects the cookie the console forgets it and reopens sign-in.

## Screens

Top screen (light app canvas `#FFFFFF` -> `#F7F7F8`)
- Build version: a small label at the top-left, e.g. `v0.1.0 • d8157fc`
  (the git commit, with `-dirty` when built from uncommitted changes).
- Battery: at the top-right of the same strip, a small rounded battery glyph
  filled to the 3DS charge level (5 bars) with a percentage readout, e.g.
  `80%`. The fill and text turn amber at 40% and red at 20% or less; while the
  charger is plugged in the fill is blue with a small bolt between the
  percentage and the glyph. Polled from PTMU every 5 s; hidden if the level
  cannot be read.
- Header: round white logo pill with the Muse squiggle (left), white card with
  Jolly's face badge (or a round crop of your Muse avatar's head) overlapping
  its top edge and "Muse" + a status subtitle such as
  "is responding…" (center), white status pill (Online / Thinking / Listening /
  Connecting / Offline / Sign in) with a coloured dot (right).
- Sign-in: "Sign in on your phone" heading + 3 short steps on the left, QR code
  and `host:port` on a white card on the right, privacy footer line.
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
  (or the contextual hint), plus `Hold L/R to talk` when online. While recording
  it becomes a live pill: pulsing red dot, "Listening…", "Release to send".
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
same header (logo + status pills on one row, "Muse" card underneath), keeps
the build-version label and battery indicator in the strip above that row,
centres
the sign-in steps above the QR card, gives Jolly more height on the home
screen, and widens the chat view to 284 px with narrower bubbles.

#### Auto-rotate (motion sensor)

`ZL` toggles auto-rotate: while it is on, the 3DS motion sensors turn the
screens by themselves to match how the console is held — upright, turned 90°
clockwise (top screen on the right) or 90° counter-clockwise (top screen on
the left). A snackbar confirms the toggle ("Auto-rotate on • ZL toggles" /
"Auto-rotate off"), the home hint swaps "SELECT rotates" for "Auto-rotate",
and the setting is saved in `sdmc:/muse/autorotate.txt` (restored on launch;
off by default).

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
  in a 44-byte RIFF/WAVE header with exact sizes and base64-encoded; bodies
  over 60 KB are uploaded in 16 KiB body chunks on the same stream as text chat.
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

## Controls

- `A` — type a message (software keyboard) / start sign-in when signed out
  (tapping the input pill on the touch screen does the same)
- `B` — open the chat picker (side chats); in the picker: `A` opens the
  selected chat, `B` closes, up/down navigates (hold repeats), touch taps a row
  or drags to scroll
- `L` / `R` — hold to record a voice note, release to send it
- `X` — reconnect (also retries immediately while waking a sleeping Muse VM)
- `Y` — forget cookie and sign in again
- `SELECT` — rotate both screens 90 degrees (upright / clockwise / counter-clockwise); turns auto-rotate off if it was on
- `ZL` — toggle auto-rotate (screens follow how the console is held, via the motion sensor)
- `D-pad` / `C-pad` / `C-stick` up-down — scroll the chat (hold to repeat); `RIGHT` — jump to newest
- Touch screen — tap the input pill ("A Message") to open the keyboard and type; drag the conversation to scroll back; tap the "Newest ▼" chip to jump to the latest message; in the picker, tap a chat to open it or drag to scroll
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
it appears immediately on the next launch and offline. On each connection the
client asks for the identity again; an unchanged revision skips the image
download, a changed one replaces the cache, and a different VM id drops the
old avatar. The identity is also re-checked every 10 minutes while online.

`resources/icon.png` (the home-menu / Azahar icon) is drawn by `tools/make-art.py`
from the same Jolly design: a cream furry hood with a rounded face, glossy bead
eyes, rosy cheeks, a tiny smile and arms hanging down the sides to the base,
on the dark app tile. The `banner.png` strip shown by the 3DS home menu still
uses the earlier dark-blue orb styling.
The LAN sign-in page (`source/signin_server.c`) mirrors the light theme: `#FAFAFA`
canvas, white rounded cards with soft shadows, `#0064D4` button, `#0E0F11` text.

## Layout

```
include/  net.h tls.h http.h ws.h muse_link.h signin_server.h platform.h
          ui.h avatar.h ui_atlas.h (generated by tools/make-font.py)
          ui_logo.h (generated by tools/make-logo.py) voice.h motion.h
source/   net.c tls.c http.c ws.c muse_link.cpp signin_server.c main.c
          sys_platform.c ui.c avatar.c voice.c motion.c
third_party/ mbedtls cjson qrcode noise_core stb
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
python -m pip install pillow ziglang
bash tools/ui_preview/build.sh            # all scenarios
bash tools/ui_preview/build.sh chat       # one scenario
```

Frames are written to `tools/ui_preview/out/*.png` (top screen above bottom
screen). `python tools/make-screenshots.py` then composes the README images in
`docs/screenshots/` (console mockups, shadows, hero banner) from those frames.
Scenarios: `signin`, `home`, `thinking`, `chat`, `recording`, `voice`,
`offline`, `autorotate`, `side_chat`, `picker`, `new_side`, plus rotated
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

Status: app builds and boots with the citro2d UI, LAN sign-in page works, invalid
cookie is rejected with HTTP 401 and the app returns to the sign-in screen. The
authenticated gateway/Noise/chat path has been exercised live on Azahar: main
chat streaming, voice notes, chat scrolling, side-chat listing/switching with
history replay, and creating a new side chat from its first message.
