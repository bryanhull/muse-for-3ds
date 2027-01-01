# Settings menu — implementation plan

Status: proposed (not yet implemented)
Scope: v1 settings sheet for muse-for-3ds, built on the existing chat-picker sheet pattern.
Author note: all line numbers refer to the checkout at the time of writing; locate by
function name if they drift.

---

## 1. Goal and scope

Give the player a real settings screen instead of scattered button shortcuts. The
motion-sensor ("gyroscope") toggle is the anchor feature; the sheet is built as a
generic row list so future settings plug in without new plumbing.

**v1 rows (bottom-screen sheet):**

| # | Row | Control | Effect |
|---|-----|---------|--------|
| 0 | Auto-rotate | toggle switch | Enables/disables the accelerometer-driven screen rotation (today's `ZL`). Sublabel: "Motion sensor • ZL also toggles" |
| 1 | Screen orientation | value + cycle (`A`/`▸`) | Upright → Clockwise → Counter-clockwise (today's `SELECT`). Changing it turns auto-rotate off, exactly like `SELECT` does now |
| 2 | Forget pairing | action, two-step confirm | Safe, confirmed path to `forget_account()`. Disabled (dimmed) when there are no credentials |

**Non-goals for v1** (explicitly deferred):
- No unified `settings.txt` migration. Existing per-setting files stay (zero migration risk).
- No new toggles beyond auto-rotate (TTS read-aloud, PTT length, etc. are future rows).
- No gyroscope usage. The app uses the **accelerometer** only (`source/motion.c`); the
  gyro is never enabled and nothing in v1 changes that.
- No settings entry on the top screen; the sheet is bottom-screen only, like the picker.
- No animation framework. The switch draws statically in its new state (consistent with
  the app's other chips).

---

## 2. User-facing design

### Entry / exit
- **`ZR` opens and closes the sheet.** Verified unused today (no `KEY_ZR` anywhere in
  `source/`). It sits next to `ZL` (auto-rotate), which is a natural pairing.
- Works in **sign-in, offline, connected, and idle-waking** states.
- **`B` closes** (same as the picker). If the Forget row is armed, `B` disarms first.
- Opening settings closes the chat picker; the two sheets are mutually exclusive.
- While the sheet is open, chat actions (compose, PTT, picker, reconnect, choice taps)
  are suspended — same gating model as the picker — but **the link keeps pumping** so
  the WebSocket does not time out.
- `START` still quits from anywhere (handled first in the loop, unchanged).
- `ZL` and `SELECT` keep working while the sheet is open; the sheet reads live values,
  so its switch/orientation always reflect them.
- `Y` (raw forget shortcut) is **suppressed while the sheet is open** — the confirmed
  Forget row is the only forget path there.

### Layout (bottom screen)
Clone the picker geometry (`source/ui.c`, `PICK_*` constants ~line 171):

```
SET_HEADER_H  34   "Settings" title (F_HEAD), hairline below
SET_FOOTER_H  20   hint: "A change  •  B back  •  ZR closes"  (F_SMALL, centered)
SET_ROW_H     40   row card, radius 16, PICK_PADX 10 side margins (two-line rows)
SET_ROW_GAP    4   pitch 44
```

- Row card style = `draw_chat_row()`: selected row gets the `COL_ACCENT` outline +
  soft shadow; unselected gets the hairline border. Two-line rows: label left
  (F_BODY at y+2, `fit_text` truncation with right-side reserve, like the
  picker) and a sublabel underneath (F_SMALL at y+22).
- **Toggle switch** (row 0, right side): 36×20 capsule. ON = `COL_ACCENT` track,
  white knob (r 7.5) at right; OFF = `COL_LINE` track, knob at left. Drawn with
  existing `rrect()`/`circle()` primitives — **no new font glyphs needed**.
- **Orientation row** (row 1): sublabel shows the current value in
  `COL_ACCENT_DEEP` — "Upright →" / "Clockwise →" / "Counter-clockwise →".
  The arrow is U+2192, which is in the baked atlas. (U+25B6 is listed in
  `tools/make-font.py` `EXTRA` but is missing from the generated
  `include/ui_atlas.h`; the preview renders it as `?`. Regenerating the atlas
  is out of scope for this change.)
- **Forget row** (row 2): label in `COL_ERROR`, sublabel "Erases saved sign-in".
  Armed state swaps the sublabel to "Press A again to confirm" and the footer
  hint to "A confirms  •  B cancels". Disabled state: `COL_DIM2` label,
  "Not signed in" sublabel, no response to A/tap.
- 3 rows × 44 px = 132 px fits the 184 px landscape viewport and the 264 px
  portrait viewport without scrolling. Implement the picker's scroll/ensure-visible
  machinery anyway (it is inert at `max_scroll == 0`) so adding rows later just works.
- Top screen is untouched while the sheet is open (picker precedent).

### Touch
- Tap a row = activate it (same code path as `A`).
- Tap the switch specifically = same as tapping row 0 (whole row is the hit target,
  ≥ 36 px tall — comfortable on the 3DS touchscreen).
- Drag > 6 px cancels the tap (picker threshold). Release frames report (0,0) on
  hardware: judge taps from the **last held position**, like `picker_touch()`.

---

## 3. Architecture and components

Principle: **the UI reports intent; `main.c` owns side effects and persistence.**
`ui.c` never calls motion APIs and never writes `autorotate.txt`. It already owns
`rotation.txt` (via `ui_cycle_rotation`), and that ownership stays.

### 3.1 New public API (`include/ui.h`)

```c
// --- settings sheet ---------------------------------------------------------
void ui_settings_open(void);
void ui_settings_close(void);
int  ui_settings_is_open(void);

// Keys while the sheet is open: up/down navigate (hold repeats), A activates,
// B disarms/closes, left/right cycle the orientation row. Returns 1 if consumed.
int ui_settings_input(unsigned keys_down, unsigned keys_held, unsigned now_ms);

// Pending intent events, drained by main.c (same pattern as ui_chat_picker_take).
enum { UI_SET_EV_AUTOROTATE = 0, UI_SET_EV_ROTATION, UI_SET_EV_FORGET };
typedef struct { int type; int value; } ui_settings_event_t;
int ui_settings_take(ui_settings_event_t *out); // 1 once per event, clears it

// Persist the current rotation to sdmc:/muse/rotation.txt (refactor of the
// file-write half of ui_cycle_rotation; ui.c keeps ownership of ROT_FILE).
void ui_save_rotation(void);
```

Event semantics:
- `UI_SET_EV_AUTOROTATE`, `value = !st->autorotate` at activation time. Sheet **stays open**.
- `UI_SET_EV_ROTATION`, `value = (s_rot + 1) % 3`. Sheet stays open.
- `UI_SET_EV_FORGET`, emitted only after the two-step confirm. `main.c` closes the
  sheet and runs `forget_account()`.

Queue: 4-slot ring (`s_set_ev[4]`, head/tail), overflow drops oldest (cannot happen
with one activation per frame, but never block or assert).

### 3.2 UI internals (`source/ui.c`)

New statics, mirroring the picker block (~lines 186–204):

```c
static int s_settings_open;
static int s_set_sel;            // selected row 0..2
static float s_set_scroll;       // inert in v1, future-proof
static int s_set_repeat_dir; static unsigned s_set_repeat_at;
static int s_set_confirm;        // Forget row armed
static unsigned s_set_confirm_until; // wrap-safe deadline, now + 4000 ms
static int s_set_touch_on, s_set_touch_moved;
static float s_set_touch_y0, s_set_touch_x, s_set_touch_y, s_set_touch_scroll0;
static ui_settings_event_t s_set_ev[4]; static int s_set_ev_n;
```

New functions:
- `settings_row_count()` → 3 (constant in v1; single place to grow).
- `settings_activate(int row, const ui_state_t *st, unsigned now_ms)` — shared by
  `A` and touch: row 0 pushes autorotate event; row 1 pushes rotation event; row 2
  arms confirm, or fires `UI_SET_EV_FORGET` if already armed and not expired.
  Row 2 is inert when `!st->have_cookie && !st->connected`.
- `draw_settings(const ui_state_t *st)` — exclusive full-bottom draw (see 3.4).
- `settings_touch(down, held, up, u, v)` — clone of `picker_touch()` with row
  activation on tap; called from `ui_handle_touch()` when the sheet is open.
- `ui_settings_input()` — clone of `ui_chat_picker_input()` (~line 2738): same
  `SCROLL_REPEAT_DELAY`/`SCROLL_REPEAT_RATE` hold-repeat, clamp selection (no wrap),
  `ensure_visible` scroll. Confirm timeout checked here and in draw with
  `(int32_t)(now_ms - s_set_confirm_until) >= 0` (wrap-safe, per AGENTS.md).

`ui_settings_open()` resets: sel 0, scroll 0, confirm 0, repeat dir 0, event queue
empty, and **clears the chat touch flags** (`s_touch_input`, `s_touch_chats`,
`s_touch_talk`, `s_touch_on`, `s_touch_chip`) exactly like `ui_chat_picker_open()`
does — a finger held on the "L/R talk" chip must not leak into the sheet.

`ui_settings_close()` clears open flag, confirm state, repeat dir, touch state.

### 3.3 Row values are read live, never cached

- Auto-rotate: `st->autorotate` (main.c already mirrors `g_autorotate` into it on
  every change, including the `SELECT` override and startup load).
- Orientation: `s_rot` via `ui_get_rotation()` (ui.c owns it).
- Credentials: `st->have_cookie` / `st->connected`.

Consequence: `ZL`, `SELECT`, auto-rotate sensor flips, and connection changes while
the sheet is open are reflected on the next frame with **zero extra sync code**.
No new `ui_state_t` fields are needed.

### 3.4 Draw integration (`draw_bottom`, ~line 2323)

Insert **before** the `signin_active` check (the sheet must also cover the sign-in
menu when opened from sign-in):

```c
if (s_settings_open) { draw_settings(st); return; }   // exclusive, like the picker
if (st->signin_active) { draw_setup_menu(&st->setup); return; }
if (s_picker_open) { draw_chat_picker(); return; }
```

Exclusive draw is mandatory: on hardware, text sits at a higher z than solid fills,
so drawing the sheet over the chat would let bubble text bleed through (the picker
documents this at ~line 2330). Opaque header/footer bars clip rows the same way.
Toasts are not drawn while the sheet is open (they belong to the chat view); the
switch itself is the feedback. A `ZL` toast fired while open appears after close —
acceptable, documented.

### 3.5 Touch integration (`ui_handle_touch`, ~line 2563)

After the physical→canvas inverse rotation (already handles all three orientations),
route to the sheet before the picker:

```c
if (s_settings_open) { settings_touch(down, held, up, u, v); return; }
if (s_picker_open)   { picker_touch(down, held, up, u, v); return; }
```

### 3.6 main.c integration

**a. Shared manual-rotation helper.** Extract the `SELECT` branch of
`rotation_step()` (~lines 331–342) into:

```c
static void apply_manual_rotation(int rot, unsigned now)
{
    if (g_autorotate) {           // manual overrides auto, like rotation lock
        g_autorotate = 0; g_ui.autorotate = 0;
        save_autorotate(); motion_shutdown();
        filelog("auto-rotate off (manual)");
        ui_toast("Auto-rotate off", now);
    }
    ui_set_rotation(rot);
    ui_save_rotation();
}
```

`rotation_step()`'s `SELECT` branch becomes `apply_manual_rotation((ui_get_rotation()+1)%3, now)`.
The settings rotation event calls the same helper → identical semantics, one code path.

**b. Link housekeeping helper.** Extract the post-`muse_poll` bookkeeping from the
connected branch (~lines 890–906: poll failure → `reconnect_later`, `retry_count` /
`resume_*` update, 10-minute avatar refresh) into `static int link_housekeeping(unsigned now)`
returning the poll result. Both the normal connected path and the settings path call
it, so the link stays healthy and resume state stays fresh while the sheet is open.

**c. ZR + sheet block.** Place immediately after `rotation_step(down)` (~line 733)
and **before** the `signin_active` branch, so it covers sign-in, offline and connected
states uniformly:

```c
if ((down & KEY_ZR) && !g_ptt_recording && !g_ptt_latched) {
    if (ui_settings_is_open()) ui_settings_close();
    else { ui_chat_picker_close(); ui_settings_open(); filelog("ui: settings open"); }
}
if (ui_settings_is_open()) {
    unsigned now = net_now_ms();
    ui_settings_input(down, held, now);
    ui_settings_event_t ev;
    while (ui_settings_take(&ev)) {
        switch (ev.type) {
        case UI_SET_EV_AUTOROTATE: set_autorotate(ev.value, now); break;
        case UI_SET_EV_ROTATION:   apply_manual_rotation(ev.value, now); break;
        case UI_SET_EV_FORGET:
            ui_settings_close(); forget_account(); break;
        }
    }
    if (g_ui.connected) link_housekeeping(now);
    ui_draw(&g_ui, net_now_ms());
    continue;
}
```

**d. Guard the raw `Y` shortcut** (~line 691):
`if ((down & KEY_Y) && !ui_settings_is_open()) { forget_account(); ... }`.

**e. Sleep/wake branch** (~lines 678–689): add `ui_settings_close();` next to
`setup_stop()` so the sheet (and any armed confirm) never survives a suspend.

**f. Picker exclusion:** `ui_chat_picker_open()` call sites are already unreachable
while the sheet is open (the block `continue`s first); the ZR handler closes the
picker when opening settings. `reconnect_later()` keeps closing the picker but
**leaves settings open** — device settings are connection-independent.

### 3.7 Persistence

| Setting | File | Owner | Format | When written |
|---|---|---|---|---|
| Auto-rotate | `sdmc:/muse/autorotate.txt` | main.c (`save_autorotate`) | `%d\n` (0/1) | immediately on every change (existing) |
| Orientation | `sdmc:/muse/rotation.txt` | ui.c (`ui_save_rotation`, refactored out of `ui_cycle_rotation`) | `%d\n` (0/1/2) | immediately on every change |

- **Write-through, no "apply on close".** Toggling takes effect instantly; closing
  the sheet never reverts anything. Matches today's `ZL`/`SELECT` behavior.
- **No new SD files, no migration.** Startup load paths are unchanged
  (`main.c` ~627–635 for autorotate; `ui_init` for rotation). Loads already tolerate
  missing/corrupt files (defaults: off / upright).
- SD write failure (card removed/full): keep today's silent-ignore behavior, add a
  `filelog("settings: save failed")` line. In-memory state still applies; the setting
  reverts after reboot. Acceptable for 2-byte files; do not add retry logic.
- Power loss mid-write can truncate a file; the existing `fscanf`/clamp loads fall
  back to defaults. No atomic-rename machinery in v1.

---

## 4. Key behaviors (normative)

1. `ZR` toggles the sheet from sign-in / offline / connected / idle-waking states.
   Ignored while PTT is recording or latched (same gate as `B`/picker).
2. Up/Down (D-pad, Circle Pad, C-Stick) move selection with hold-repeat
   (380 ms delay, 70 ms rate — reuse `SCROLL_REPEAT_*`). Selection clamps, no wrap.
3. `A` or a row tap activates: toggle flips immediately; orientation cycles
   Upright→CW→CCW→Upright and disables auto-rotate; Forget arms, second `A` fires.
4. Left/Right on the orientation row also cycles (convenience; same event).
5. `B`: armed confirm → disarm; otherwise close sheet. `ZR` also closes.
6. Forget confirm auto-disarms after 4000 ms (wrap-safe comparison). Armed state is
   cleared by close, sleep, and `B`.
7. Forget row disabled when `!have_cookie && !connected`: dimmed, activation inert.
8. While open: chat actions suspended; `muse_poll` + housekeeping keep running when
   connected; `speech_pump()` and battery polling keep running (they sit earlier in
   the loop); top screen keeps its normal content.
9. `ZL`/`SELECT` remain live while open; sheet values track them next frame.
10. Connection loss while open: `reconnect_later()` runs, sheet stays open, Forget
    row disables if credentials were the problem (`have_cookie` updates).
11. Forget fired: sheet closes, `forget_account()` runs, sign-in screen appears.
12. Sleep (lid close / HOME suspend): sheet closes, confirm disarms; on wake the
    normal reconnect flow runs with the sheet gone.

---

## 5. Edge cases and resolutions

| # | Case | Resolution |
|---|------|-----------|
| 1 | `ZR` during PTT recording or latched | Ignored (gate in 3.6c). Recording UI untouched |
| 2 | Finger held on "L/R talk" chip when sheet opens via `ZR` | `ui_settings_open()` clears all chat touch flags; PTT cannot start while open |
| 3 | Picker open, then `ZR` | Picker closes, settings opens (never both) |
| 4 | Sheet open during active `connecting` frames | The connecting branch `continue`s before the ZR block — `ZR` is ignored mid-connect, exactly like `ZL`/`SELECT` today. Steady states (incl. idle-waking) work. Documented, not "fixed", to keep loop ordering intact |
| 5 | `net_init` failure early loop | v1 leaves that minimal loop unchanged (START + rotation only). Optional follow-up: mirror the ZR block there |
| 6 | Touch release reports (0,0) on hardware | Tap judged from last held position (`picker_touch` precedent) |
| 7 | Drag vs tap | >6 px movement cancels activation; with 3 rows scroll is inert but the logic is present |
| 8 | Device physically rotated while sheet open (auto-rotate on) | `ui_handle_touch` inverse mapping + `bot_w()/bot_h()` layout already handle all 3 orientations; verify with `settings_cw/ccw` previews |
| 9 | Portrait width (240 px) label/value collision | `fit_text` + right-reserve for the longest orientation value, like `draw_chat_row` |
| 10 | Chat text bleeding through sheet on hardware | Exclusive draw in `draw_bottom` (3.4); never composite over the chat |
| 11 | `ZL` toast fired while sheet open | Toast hidden until close; switch state is the visible feedback. Accepted |
| 12 | Confirm armed, then sleep / close / `B` / timeout | Disarmed in all four paths; no stale armed state |
| 13 | `Y` while sheet open | Suppressed; confirmed Forget row is the only path there |
| 14 | Forget with no credentials | Row disabled; event never emitted |
| 15 | SD write failure / corrupt file | Silent fallback to defaults on load; `filelog` on save failure; in-memory state still applies |
| 16 | WebSocket idle timeout while sheet open | `link_housekeeping()` keeps `muse_poll(3)` running every frame, same cadence as the picker path |
| 17 | GPU object budget | Sheet uses only rects/circles/text (no textures); far below `C2D_DEFAULT_MAX_OBJECTS`. Asserted in render tests at all 3 rotations |
| 18 | New glyphs | None required: switch = primitives; `→` (U+2192) and `•` (U+2022) are in the baked atlas. `▸` (U+25B6) is listed in `make-font.py` `EXTRA` but missing from the generated `include/ui_atlas.h` (renders as `?`), so it is not used. If a gear icon is wanted later, add it to `EXTRA` and regenerate the atlas — never hand-edit |
| 19 | `ui_set_rotation` early-returns when rot unchanged | `apply_manual_rotation` still calls `ui_save_rotation()`; harmless rewrite of the same value |
| 20 | Event queue overflow | 4-slot ring, drop-oldest; unreachable in practice (one activation per frame) |

---

## 6. Docs / assets / tests to update in the same change

Per AGENTS.md, behavior + controls + screens changes require README and preview
updates in the same change:

- `README.md`: controls table (`ZR` — settings), a "Settings" subsection under
  screens (rows, confirm flow, persistence files), keep `ZL`/`SELECT` docs, add
  `docs/screenshots/settings.png` to the screenshot gallery.
- `tools/ui_preview/preview.c`: new scenarios (section 7, step 1/4):
  `settings`, `settings_on`, `settings_confirm`, `settings_signin`, plus
  `settings_cw` / `settings_ccw` (and `settings_on_cw` if the layout differs).
- `tools/make-screenshots.py`: add the `settings` frame to the README gallery
  generation; regenerate `docs/screenshots/*.png` and **review every image**
  (no account data in fixtures).
- `AGENTS.md`: extend the preview-scenario list sentence with the new names.
- `tests/render.c`: new host assertions (step 2/4 below). No new test group needed.
- Home/empty-state hint strings (`draw_empty_state`, `draw_top_home`): optionally
  add "ZR settings" **only if** the width check passes in both orientations;
  otherwise leave hints unchanged and rely on README + sheet footer.

---

## 7. Implementation sequence (with validation criteria)

Work on branch `feature/settings-menu`; never push to `main` directly (repo
workflow: PR + CodeRabbit review).

### Step 1 — Sheet skeleton (ui.h + ui.c draw/open/close)
- Add the API declarations, statics, row model, `draw_settings`, exclusive
  `draw_bottom` hook, `ui_save_rotation` refactor.
- Add `settings` + `settings_cw` + `settings_ccw` preview scenarios (values:
  connected, auto-rotate off, upright; and `settings_on` with auto-rotate on).
- **Validate:** `bash tools/ui_preview/build.sh settings` renders; inspect PNGs in
  all 3 orientations (switch geometry, truncation, header/footer, no bleed);
  3DS build compiles:
  `"/c/devkitPro/msys2/usr/bin/bash.exe" -lc "bash /c/developer/muse-for-3ds/build.sh"`.

### Step 2 — Navigation, touch, event queue
- `ui_settings_input` (repeat/clamp/A/B/left-right), `settings_touch`, event ring,
  `ui_handle_touch` routing, touch-flag reset on open.
- Extend `tests/render.c`:
  - open → Down×2 clamps at row 2; Up returns; hold-repeat advances after delay;
  - A on row 0 emits `UI_SET_EV_AUTOROTATE` value 1, sheet stays open;
  - A on row 1 emits `UI_SET_EV_ROTATION` value `(rot+1)%3`;
  - B closes and consumes; touch tap on row 0 emits the same event as A;
  - drag >6 px emits nothing; release at (0,0) after held tap still activates;
  - draw-call/image budget with sheet open at rotations 0/1/2.
- **Validate:** `python tests/run.py . --only render` passes (existing assertions
  included); preview scenarios still render.

### Step 3 — main.c integration
- `apply_manual_rotation` + `link_housekeeping` refactors (behavior-preserving for
  `SELECT` and the connected path — verify by diff review).
- ZR block, Y gate, sleep-close, picker exclusion, event application.
- **Validate:** 3DS build clean; hardware smoke over `3dslink` (netloader open,
  `3dslink.exe -a 192.168.86.154 muse.3dsx`):
  - ZR opens/closes in connected, offline, sign-in states;
  - toggle flips switch, screens follow orientation when held sideways, and
    `sdmc:/muse/autorotate.txt` updates;
  - orientation row cycles, turns auto-rotate off, `rotation.txt` updates;
  - reboot restores both settings;
  - ZL/SELECT still work and the sheet reflects them live;
  - leave the sheet open connected >60 s: no disconnect (housekeeping works);
  - PTT, compose, picker all normal after closing.

### Step 4 — Forget confirm + disabled state + polish
- Two-step confirm with 4 s wrap-safe timeout, B disarm, disabled row, footer hint
  swap; optional hint-string update (width-checked).
- Add `settings_confirm` and `settings_signin` preview scenarios.
- Extend `tests/render.c`: A once → no FORGET event; A again → FORGET; B disarms;
  timeout disarms (drive `now_ms` past the deadline); disabled row emits nothing
  when `have_cookie=0`; close clears armed state.
- **Validate:** render tests pass; hardware: Forget fires only on second A, wipes
  credentials, lands on sign-in; Y does nothing while the sheet is open; lid-close
  with armed confirm → sheet gone on wake.

### Step 5 — Docs and screenshots
- README, AGENTS.md scenario list, `make-screenshots.py`, regenerate
  `docs/screenshots/*.png`.
- **Validate:** review every regenerated PNG (layout correct, no account data);
  `bash tools/ui_preview/build.sh` full run renders all scenarios without errors.

### Step 6 — Full validation and PR
- `"/c/devkitPro/msys2/usr/bin/bash.exe" -lc "bash /c/developer/muse-for-3ds/build.sh"`
  (and `cia` goal if packaging is wanted).
- `python tests/run.py . --only render` (link group untouched; run full suite if
  time permits — it is slow with zig).
- Full preview run + screenshot review.
- Hardware checklist (below) on real 3DS via 3dslink.
- `git push -u origin feature/settings-menu`, then
  `"/c/Program Files/GitHub CLI/gh.exe" pr create` against `main`; wait for
  CodeRabbit, address comments, merge via PR.

---

## 8. Hardware acceptance checklist (final gate)

- [ ] ZR opens/closes settings in connected, offline, and sign-in states
- [ ] Auto-rotate toggle: immediate effect, persists across reboot, ZL stays in sync
- [ ] Orientation cycle: immediate effect, persists, disables auto-rotate like SELECT
- [ ] Touch taps accurate in upright, CW and CCW; drags don't misfire
- [ ] Forget: two-step confirm, timeout disarm, B disarm, disabled without credentials
- [ ] Y suppressed while sheet open; START still quits
- [ ] Sheet open >60 s connected: link stays up, chat resumes normally after close
- [ ] Lid sleep with sheet open (and armed confirm): clean wake, sheet closed
- [ ] No chat/sign-in text bleed-through on hardware; no flicker on rotation flips
- [ ] PTT (L/R and touch chip) unaffected before/after sheet use

## 9. Open decisions (defaults chosen, flag if you disagree)

1. **Entry button = ZR.** Alternative was a third input-bar chip, rejected: the bar
   already drops "L/R talk" when space is tight (`input_chip_layout`).
2. **Forget row included in v1** with confirm — it fixes the real hazard of the raw
   `Y` wipe. If you'd rather keep v1 to two rows, drop row 2 and the confirm tests.
3. **Per-setting files kept** (no `settings.txt` consolidation). Revisit only when a
   third persistent setting appears.