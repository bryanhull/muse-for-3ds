# Muse for 3DS

Meta Muse chat client + gadget for the Nintendo 3DS (tested on Azahar / New 3DS),
with a citro2d interface restyled after the Muse phone app's light theme:
near-white `#FAFAFA` canvas, floating white pills and cards with soft shadows,
the official Muse squiggle in a round logo pill, Jolly (Muse's default mascot)
overlapping the "Muse / is responding…" header card, gray Muse bubbles and
pale-blue user bubbles.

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
(`.cia`). Put the console on the same 2.4 GHz Wi-Fi network as the phone/PC
used for sign-in.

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

### Sign in and SD card files

First launch shows the QR code and `http://<3ds-ip>:8080/`. Open it on a
phone/PC on the same network and paste the `hatch_sess` cookie as in the Azahar
section. On real hardware `sdmc:/` is the SD card root:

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
  a PC card reader if the console shows an error.

### Test checklist on hardware

- [ ] Boot: crisp UI, Jolly, QR code, no `Wi-Fi failed to start`
- [ ] `curl http://<3ds-ip>:8080/` from the PC returns the sign-in page
- [ ] Wrong cookie -> rejected (HTTP 401) and the sign-in screen returns
- [ ] Real cookie -> status Online; `A` -> software keyboard -> streaming reply
- [ ] Hold `L`/`R` -> recording UI -> release -> voice note sent, transcript + reply
- [ ] `SELECT` cycles upright / clockwise / counter-clockwise; `rotation.txt` updates
- [ ] `ZL` toggles auto-rotate; tilting the console turns the screens; `autorotate.txt` updates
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
   events (`POST /chat/subscribe`).
4. If muse.ai rejects the cookie the console forgets it and reopens sign-in.

## Screens

Top screen (light app canvas `#FFFFFF` -> `#F7F7F8`)
- Header: round white logo pill with the Muse squiggle (left), white card with
  Jolly's face badge overlapping its top edge and "Muse" + a status subtitle such as
  "is responding…" (center), white status pill (Online / Thinking / Listening /
  Connecting / Offline / Sign in) with a coloured dot (right).
- Sign-in: "Sign in on your phone" heading + 3 short steps on the left, QR code
  and `host:port` on a white card on the right, privacy footer line.
- Home: full-body Jolly standing on a soft shadow, bobbing gently and waving
  (bouncy with a faint blue halo while Muse is thinking or listening), wordmark,
  "for Nintendo 3DS", a hint line; errors are shown in red.

Bottom screen (canvas `#FAFAFA`)
- Chat history with word-wrapped, avatar-less bubbles: gray `#EAEAEC` on the
  left for Muse, pale blue `#CEE7FD` with dark text on the right for you.
- Streaming reply text; gray three-dot typing bubble while Muse is thinking.
- Empty states (waiting for sign-in, "Say hi to Muse", offline) with a small
  Jolly.
- Floating white input pill with the neutral `A` badge and placeholder "Message"
  (or the contextual hint), plus `Hold L/R to talk` when online. While recording
  it becomes a live pill: pulsing red dot, "Listening…", "Release to send".
- White "Newest ▼" chip when scrolled up in a long conversation.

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
  `{"message":"<plain-text voice instruction>","output_modality":"text","items":[{"type":"file","mime_type":"audio/wav","filename":"voice_note.wav","data_base64":"…"}]}`
  — the same body the ESP32 gadget sends. Audio is 16-bit mono PCM from the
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

## Controls

- `A` — type a message (software keyboard) / start sign-in when signed out
- `L` / `R` — hold to record a voice note, release to send it
- `X` — reconnect
- `Y` — forget cookie and sign in again
- `SELECT` — rotate both screens 90 degrees (upright / clockwise / counter-clockwise); turns auto-rotate off if it was on
- `ZL` — toggle auto-rotate (screens follow how the console is held, via the motion sensor)
- `D-pad` / `C-pad` / `C-stick` up-down — scroll the chat (hold to repeat); `RIGHT` — jump to newest
- Touch screen — drag the conversation to scroll back; tap the "Newest ▼" chip to jump to the latest message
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

`resources/icon.png` and `banner.png` still use the earlier dark-blue styling.
The LAN sign-in page (`source/signin_server.c`) mirrors the light theme: `#FAFAFA`
canvas, white rounded cards with soft shadows, `#0064D4` button, `#0E0F11` text.

## Layout

```
include/  net.h tls.h http.h ws.h muse_link.h signin_server.h platform.h
          ui.h ui_atlas.h (generated by tools/make-font.py)
          ui_logo.h (generated by tools/make-logo.py) voice.h motion.h
source/   net.c tls.c http.c ws.c muse_link.cpp signin_server.c main.c
          sys_platform.c ui.c voice.c motion.c
third_party/ mbedtls cjson qrcode noise_core
resources/ icon.png banner.png banner.wav muse-logo.svg (official Muse mark)
tools/    make-font.py  (glyph atlas -> include/ui_atlas.h)
          make-logo.py  (Muse squiggle mark -> include/ui_logo.h)
          make-art.py   (Muse-branded icon/banner -> resources/)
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
`offline`, `autorotate`, plus rotated variants `*_cw` and `*_ccw`. Each rotated scenario also gets a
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

Status: M0 probe passed (TLS 1.3 + HTTPS on Azahar). App builds, boots with the
citro2d UI, LAN sign-in page works, invalid cookie is rejected with HTTP 401 and
the app returns to the sign-in screen. The authenticated gateway/Noise/chat path
is implemented but not yet exercised against a live account.
