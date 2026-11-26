# Sakshi

A tiny desktop companion for Hyprland. Her avatar slides in from a screen corner, says a line in a
speech bubble (typewriter effect, colour emoji), waits a moment and slides back out. Lines come from
dialogue packs; *when* she shows up comes from a schedule, your idle state, a hotkey or the tray.

Everything is local: no network access (the systemd unit even removes the network namespace), no
telemetry, and dialogue text is never logged. The only text written to disk is the last 15 shown
lines per pack (to avoid repeats).

- C++20, Qt 6 Widgets, `layer-shell-qt` (real `wlr-layer-shell` overlay surface), CMake
- Hidden between appearances (surface unmapped, no timers): ~0 % CPU, 0 wakeups while idle
- Pixel-art sprites built from the art keys by `tools/sprite_pipeline.py` (§7); a QPainter
  placeholder covers any mood without art

---

## 1. Build

All dependencies are already installed on this machine (`pacman -Q` checked: `qt6-base 6.12`,
`qt6-wayland`, `qt6-svg`, `layer-shell-qt 6.8`, `cmake`, `ninja`, `noto-fonts-emoji`, `hypridle`,
and `python-pillow 13` / `python-numpy 2.5` for the sprite pipeline).
On another Arch box:

```sh
sudo pacman -S --needed qt6-base qt6-wayland layer-shell-qt cmake ninja noto-fonts-emoji
sudo pacman -S --needed python-pillow python-numpy   # only for tools/sprite_pipeline.py
```

```sh
cmake -S . -B build -G Ninja -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build
ctest --test-dir build            # unit + render tests (text exactness, repeats, packs, config,
                                  # sprites drawn nearest-neighbour at integer scale)
./build/sakshi                    # run from the source tree (finds dialogue_packs/ itself)
```

Install to `~/.local` (binaries in `~/.local/bin`, which is on your `PATH`):

```sh
cmake --install build             # sakshi, sakshictl, packs, assets, sakshi.service
```

`sakshi --help` lists the options; `sakshictl --help` lists the commands.

---

## 2. Hyprland setup (0.57, Lua config)

Your config is `~/.config/hypr/hyprland.lua` + `modules/*.lua`. **Everything in this section is applied
(2026-11-24)**: autostart, hotkeys, layer rule, bottom-left hot corner, hypridle hooks, waybar tray,
the notification-center on/off switch (swaync).
The originals are in `~/.config/hypr/backup-before-sakshi-20261124-143030/` (waybar's in `waybar/`,
swaync's in `swaync/`). Paths are absolute because `~/.local/bin` is not on Hyprland's `PATH`
(it is only in your shell's), just like your other `~/.local/bin/...` commands.

**Autostart** — `modules/autostart.lua`, append to the `commands` list:

```lua
	"~/.local/bin/sakshi",
```

(standalone form: `hl.on("hyprland.start", function() hl.exec_cmd("~/.local/bin/sakshi") end)`)

**Hotkeys** — `modules/binds.lua` (`SUPER+Y` is unused in your binds):

```lua
bind(mainMod .. " + Y", exec("~/.local/bin/sakshictl summon --if-idle"))    -- a line that fits the time of day
bind(mainMod .. " + SHIFT + Y", exec("~/.local/bin/sakshictl dnd toggle"))  -- do not disturb
bind(mainMod .. " + ALT + Y", exec("~/.local/bin/sakshictl dock toggle"))    -- docked mode on/off (§3)
```

(standalone form: `hl.bind("SUPER + Y", hl.dsp.exec_cmd("~/.local/bin/sakshictl summon --if-idle"))`)
`--if-idle` makes a press do nothing while she is already out (drop it to queue another line instead).

**Hot corner** — `modules/pointer.lua`. Your existing corner watch (2 px zone, 3 × 100 ms dwell,
silent in game mode and on fullscreen workspaces) got a `bottom_left` action, and `corner_at`
learned the bottom row:

```lua
		bottom_left = function() -- Sakshi; --if-idle: nothing while she's already out
			hl.exec_cmd("~/.local/bin/sakshictl summon --if-idle")
		end,
```

```lua
	local h = m.height / scale
	local s = rice.corners.size
	if ly >= h - s then
		return lx < s and "bottom_left" or nil
	end
```

She comes out in the same corner because `~/.config/sakshi/config.json` has `"corner": "bottom-left"`.

**Layer rule** — `modules/rules.lua`, next to your other `layer(...)` lines. Your config animates
layers (`layersIn`/`layersOut`); this stops Hyprland's animation from stacking on her own slide:

```lua
layer("sakshi", { no_anim = true })
-- optional: keep her out of screen shares / recordings
-- layer("sakshi", { no_anim = true, no_screen_share = true })
```

(standalone form: `hl.layer_rule({ match = { namespace = "sakshi" }, no_anim = true })` — verified
against your running Hyprland with `hyprctl eval`.)

**hypridle** — `~/.config/hypr/hypridle.conf` (hyprlang syntax). `sakshictl lock` / `unlock` ride on
your existing lock hooks (these fire when hyprlock really locks/unlocks), plus one listener:

```ini
general {
    # ... keep your other lines ...
    on_lock_cmd = ~/.local/bin/omen-kbd flag locked on; ~/.local/bin/sakshictl lock
    on_unlock_cmd = ~/.local/bin/omen-kbd flag locked off; ~/.local/bin/sakshictl unlock
}

listener {
    timeout = 120                       # 2 min without input = away (pauses her schedule)
    on-timeout = ~/.local/bin/sakshictl idle
    on-resume = ~/.local/bin/sakshictl resume
}
```

Unlike your other listeners it has no `condition_cmd = rice-idle quiet`, on purpose: music or a call
without input also counts as away, so she doesn't pop up mid-call (after 20+ min of that she says
welcome back when you touch the keyboard again).

Why the lock hooks: your screen locks at 5 min, so after any long break `on-resume` fires while
hyprlock is still up. While locked, Sakshi holds every appearance and ignores `resume`; the
"welcome back" line comes at unlock instead of playing behind the lock screen.

hypridle is started by `autostart.lua` (not a systemd service), so restart it after editing:
`pkill -x hypridle; hyprctl eval 'hl.exec_cmd("hypridle")'` (or log out/in).

**Waybar tray** — Sakshi waits for a tray host without polling and attaches as soon as one appears.
In `~/.config/waybar/config`:

```jsonc
"modules-right": [ "tray", "battery", "bluetooth", "network", "custom/recording", "custom/gamemode" ],
"tray": {
  "icon-size": 20,
  "spacing": 8,
  // already covered by the network / bluetooth pills (the applets still run as agents)
  "icons": { "nm-applet": false, "blueman": false }
},
```

`style.css` adds `#tray` to the shared pill selector plus `#tray { background: @crust; }`. Reload with
`pkill -USR2 -x waybar` (what `rice-theme` uses). Besides Sakshi the tray shows Cloudflare WARP
(`warp-taskbar`); delete an `icons` entry to bring that applet's icon back.

Tray menu: Summon now · Pick a trigger ▸ · Pick a mood ▸ ·
Dialogue pack ▸ Exact from chat / Composed / Mixed · Stay with me (docked) · Snooze 1 h · Do not disturb · Reload dialogues ·
Quit. Left-click the icon = Summon now.

**On/off switch in the notification center** — swaync's panel has a **♥ Sakshi** toggle under the
"Notifications" title (pink pill = on, dim tile = off). Off stops her completely and keeps her off
across logins; on starts her again (she greets you). In `~/.config/swaync/config.json`:

```jsonc
"widgets": ["title", "buttons-grid", "notifications"],
"widget-config": {
  "buttons-grid": {
    "buttons-per-row": 1,
    "actions": [{
      "label": "󰋑  Sakshi",
      "type": "toggle",
      "active": true,
      // detached: swaync waits for its commands
      "command": "sh -c '( [ \"$SWAYNC_TOGGLE_STATE\" = true ] && ~/.local/bin/sakshictl power on || ~/.local/bin/sakshictl power off ) >/dev/null 2>&1 &'",
      // run each time the panel opens, so the button shows her real state (even after a crash)
      "update-command": "sh -c '~/.local/bin/sakshictl power status'"
    }]
  }
}
```

`style.css` has a "Sakshi on/off" section at the end (`.widget-buttons-grid ... button.toggle:checked`
uses the theme's `@pink` → `@mauve`). Reload with `swaync-client -R -sw; swaync-client -rs -sw`.
The tray's **Quit** only stops her until the next login; the switch is the persistent one.

**Older Hyprland (≤ 0.54, `hyprland.conf`)**:

```ini
exec-once = ~/.local/bin/sakshi
bind = SUPER, Y, exec, ~/.local/bin/sakshictl summon --if-idle
bind = SUPER SHIFT, Y, exec, ~/.local/bin/sakshictl dnd toggle
```

### systemd user service (alternative to autostart)

`cmake --install build` puts `sakshi.service` in `~/.local/share/systemd/user/`. Your user manager
already has `WAYLAND_DISPLAY`/`HYPRLAND_INSTANCE_SIGNATURE` (your autostart imports them), so:

```sh
systemctl --user daemon-reload
systemctl --user enable --now sakshi.service    # instead of the "sakshi" autostart entry
systemctl --user reload sakshi                  # = SIGHUP = re-read config + packs
journalctl --user -t sakshi -f                  # logs (never contain dialogue text)
```

The unit runs with `PrivateNetwork=yes` and `RestrictAddressFamilies=AF_UNIX` (tested: Wayland,
D-Bus and the control socket all still work).

---

## 3. Controlling it

```sh
sakshictl summon [trigger]          # no trigger = what fits the time of day
sakshictl summon --if-idle          # same, but do nothing if she's out, queued, or the screen is locked (hot corner, hotkey)
sakshictl say "Gmm babyy 😚" --mood loving
sakshictl pack                      # list packs (* = active)
sakshictl pack verbatim|composed|mixed
sakshictl dnd on|off|toggle
sakshictl snooze 60                 # minutes, 0 cancels
sakshictl idle | resume             # hypridle
sakshictl lock | unlock             # hypridle lock hooks
sakshictl reload                    # config.json + packs
sakshictl list                      # triggers (with mood) of the active pack
sakshictl status                    # JSON: next event, idle/locked, pack, queue ...
sakshictl quit                      # stop her until the next login
sakshictl power on|off|toggle|status   # the master switch (notification-center button): "off" stops
                                    # her and sets "enabled": false so she stays off at login;
                                    # "on" sets it back and starts her; status prints true/false
sakshictl dock on|off|toggle        # docked mode (also SUPER+ALT+Y, tray "Stay with me")
sakshictl peek [trigger]            # a peek right now; hover her to bring her out
```

- Only one instance runs; the socket is `$XDG_RUNTIME_DIR/sakshi.sock` (private to you).
- **Click her** to dismiss early. Everything else of the overlay is click-through (the input region
  is exactly the character box) and she never takes keyboard focus.
- DND, snooze and "fullscreen window focused" only hold back **scheduled** appearances. Whatever
  you ask for (hotkey, tray, `sakshictl`) always shows — except while the session is locked.
- A request while she's talking is queued (`overlap_policy: "queue"`) or replaces the pending one
  (`"replace"`); either way it waits for the current appearance to finish.

### Docked mode and peeks

- **Docked** (`SUPER+ALT+Y`, tray ▸ *Stay with me*, `sakshictl dock on|off|toggle`): she slides in
  at 256 px (the 2×2 sprite set in `assets/characters/sakshi_256/`) and **stays** in the corner,
  looping her idle animation. Lines attach above her without sliding; afterwards she goes back to
  resting. Click her while she rests → a line that fits the time of day.
  - While you're idle or locked she turns sleepy; when you come back she waves.
  - She hides at once while the focused window is **fullscreen or maximized** (SUPER+SHIFT+F /
    SUPER+F; Hyprland's event socket, no polling) and comes back when it isn't. Screen shares do
    *not* hide her. (Holding back *scheduled* lines, `dnd.skip_when_fullscreen`, still counts only
    real fullscreen.)
  - Docked survives restarts and logins (`"docked"` in `~/.local/state/sakshi/state.json`).
  - Switching on/off says a `dock_hello` / `dock_bye` line once you've written some
    (`dialogue_packs/NEW_LINES.md`); until then she just animates.
- **Peeks**: scheduled appearances whose reason is in `presence.peek_for` (default: the random
  check-ins) first slide her only `peek_visible` (45 %) out. **Hover her** and she comes all the
  way out with the line; the line is picked only then, so nothing is used up. No hover within
  `peek_wait_s` (8 s) → she slips back. While docked there are no peeks (she's already there).

---

## 4. Testing every trigger quickly

Stop the normal instance first (`sakshictl quit`), then:

```sh
# each trigger, right now
for t in morning lunch_dinner break_water late_night checkin scold_tease affection cheer busy_bye; do
  sakshictl summon $t; sleep 7; done
```

The schedule can be compressed: `--fast` = 60× (1 real second = 1 virtual minute),
`--scale N` = N×, `--fake-time HH:MM` = where the virtual clock starts. With a simulated clock the
"already shown today" state is neither read nor written, and `--verbose` logs every decision.

| What | Command | You should see |
|---|---|---|
| Startup greeting | `sakshi --fast --fake-time 07:40` | `morning` right away |
| Morning slot | `sakshi --fast --fake-time 07:28 --no-greet` | `morning` after ~2 s |
| Lunch / dinner | `--fake-time 13:28` / `20:28` | `lunch_dinner` after ~2 s |
| Late night + repeats | `--fake-time 00:58 --no-greet` | `late_night` after 2 s, again every 30 s |
| Break reminder | `sakshi --scale 600 --fake-time 10:00 --no-greet` | `break_water` every ~9 s of "activity" |
| Random check-ins | same as above | `checkin`/`affection`/`scold_tease` every 6–15 s (+ `lunch_dinner` at 13:30 ≈ 21 s) |
| Welcome back | `--fast`, then `sakshictl idle; sleep 25; sakshictl resume` | `checkin` or `affection` |
| Lock handling | `sakshictl lock; sakshictl summon cheer; sakshictl unlock` | nothing until `unlock` |
| DND queue | `sakshictl dnd on` before a slot, `dnd off` later | the held line appears at `off` |

Always pass `--fake-time` for these: without it the virtual clock starts at the real time (at night,
`late_night` and its repeats would crowd everything else out).
Watch decisions with `sakshi --fast --fake-time 07:28 --verbose` in a terminal (logs go to the
terminal when started from one, to the journal otherwise).

---

## 5. Dialogue packs

```
dialogue_packs/
  packs.json                 { "default_pack": "verbatim", "packs": [ {"id": "...", "path": "<dir>/manifest.json"} ] }
  verbatim/manifest.json     name, dialogues_file, display.emoji_font, triggers (mood/count), assets
  verbatim/dialogues.json    { "triggers": { "<name>": { "mood": "happy", "lines": ["...", ...] } } }
  composed/...
```

- Everything is reached through `packs.json` → manifest → `dialogues_file`; file names are not
  hard-coded.
- **Text is shown exactly as written** (spelling, spacing, emoji): nothing is trimmed, translated
  or normalised. A unit test checks every shown line byte-for-byte against the JSON.
- **Edit and save** — changes apply immediately (hot reload, also for editors that save by
  renaming). If you save invalid JSON, the error is logged and the last good version stays active.
- `triggers.<name>.count` in the manifest is informational; a mismatch is only logged as a warning.
- **Choosing a pack**: tray ▸ Dialogue pack, `sakshictl pack <id>`, or `"active_pack"` in
  `config.json` (`""` = `default_pack`). Tray/ctl choices are saved by rewriting only that value.
- **mixed** = every pack's lines per trigger, duplicates removed (3 lines exist in both packs).
  Moods and character art come from the `default_pack`'s manifest.
- **Repeats**: never the same line twice in a row, and none of the last 15 shown lines
  (`history_size`). Each pack (and `mixed`) keeps its own history in
  `~/.local/state/sakshi/history.json`.
- New trigger names work immediately with `sakshictl summon <name>`; to schedule them, reference
  them in `config.json`.
- Search order for `dialogue_packs/`: `packs_dir` from config → `~/.config/sakshi/dialogue_packs` →
  this source tree → `~/.local/share/sakshi/dialogue_packs` → `<prefix>/share/sakshi/dialogue_packs`.
  While this source tree exists, edits here are what she uses.

---

## 6. Schedule and other settings

`~/.config/sakshi/config.json` is created with all defaults on first run. Keys you delete fall back
to defaults. Apply changes with `sakshictl reload` (or tray ▸ Reload dialogues, or SIGHUP).

```jsonc
"schedule": {
  "min_gap_min": 3,                 // minimum time between scheduled appearances
  "startup_fallback": "checkin",    // greeting when no slot covers the start time
  "slots": [                        // a slot fires once per window (= once a day) while you're active,
                                    // at the window start or as soon as you're back within it
    { "id": "morning",    "trigger": "morning",      "from": "07:30", "to": "10:00" },
    { "id": "lunch",      "trigger": "lunch_dinner", "from": "13:30", "to": "14:30" },
    { "id": "dinner",     "trigger": "lunch_dinner", "from": "20:30", "to": "21:30" },
    { "id": "late_night", "trigger": "late_night",   "from": "01:00", "to": "05:00", "repeat_min": 30 }
  ],
  "random": { "triggers": ["checkin", "affection", "scold_tease"],
              "min_interval_min": 60, "max_interval_min": 150,   // uniform = jitter
              "quiet_after_any_min": 20 },                       // never right after another appearance
  "break":  { "trigger": "break_water", "active_min": 90, "reset_after_idle_min": 5 },
  "resume": { "idle_threshold_min": 20, "triggers": ["checkin", "affection"] }
}
```

- **Startup**: the greeting uses the slot whose window contains "now" (e.g. `morning` at 08:00,
  `late_night` at 02:00, and that slot then counts as shown for today), else `startup_fallback`.
- **Active time**: counted from start / from the last idle of ≥ `reset_after_idle_min` (hypridle) or
  a suspend; after `active_min` of continuous use → `break_water`, then again after another stretch.
- **Late night**: `repeat_min` repeats a slot while you're active inside its window.
- **Idle**: nothing is scheduled while you're idle or locked. Coming back after
  ≥ `idle_threshold_min` → a `resume` trigger (unless a time slot is due, which wins).
- Windows may wrap past midnight (`"from": "23:00", "to": "02:00"`). Slot state survives restarts
  (`~/.local/state/sakshi/schedule.json`).

Other keys:

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `true` | the on/off switch: `false` = the daemon exits right at start (written by `sakshictl power` / the notification-center button) |
| `corner` | `bottom-right` | `bottom-left`, `top-right`, `top-left` |
| `monitor` | `focused` | or an output name, e.g. `eDP-1` |
| `slide_axis` | `horizontal` | `vertical` = slide from the bottom/top edge |
| `edge_margin_x` / `_y` | `24` / `0` | distance from the screen edges when shown |
| `mirror_on_left` | `false` | flip the art in left corners (off: the art is front-facing; flipping swaps her hair parting) |
| `slide_in_ms` / `slide_out_ms` / `overshoot` | `450` / `350` / `1.4` | slide timing and bounce |
| `typewriter_ms` | `35` | per character (longer pause after `, . ! ?`) |
| `hold_base_ms` / `hold_per_char_ms` | `2500` / `60` | display time after typing |
| `bubble_max_width`, `font_family`, `font_size` | `300`, system font, `13` | bubble text layout |
| `bubble_style` | `pixel` | `pixel` = square corners, 2 px border, stepped tail; `rounded` = the old smooth bubble |
| `bubble_color` / `bubble_border` / `text_color` | `#fffaf5` / `#1c1418` / `#3d2b33` | bubble colours |
| `overlap_policy` | `queue` | or `replace` |
| `dnd.skip_when_fullscreen` | `true` | hold scheduled ones while a fullscreen window is focused (`hyprctl activewindow -j`) |
| `dnd.policy` | `queue` | `skip` drops scheduled ones during DND/fullscreen instead |
| `dnd.queue_max_age_min` | `30` | queued scheduled lines older than this are dropped |
| `greet_on_startup` | `true` | startup greeting |
| `presence.peek_for` | `["random"]` | scheduled reasons that peek first: `"random"` (the random check-ins) or a slot reason such as `"slot lunch"`; `[]` = never peek |
| `presence.peek_visible` | `0.45` | share of her box that shows while peeking (0.15–0.9) |
| `presence.peek_wait_s` | `8` | no hover within this long → she slips back (1–120) |
| `backend` | `auto` | `layershell` / `x11` (XWayland or X11 fallback window) |
| `active_pack`, `packs_dir`, `history_size` | `""`, `""`, `15` | see §5 |

DND and snooze state survive restarts (`~/.local/state/sakshi/state.json`).

---

## 7. Sprites: pipeline, decisions and asset spec

Her art comes from AI-generated "fake pixel art" keys (1254×1254, white background, uneven ~10 px
cells). `tools/sprite_pipeline.py` (Python 3 + Pillow + numpy) turns them into clean pixel-art clips:

```sh
python3 tools/sprite_pipeline.py          # rebuilds everything, picks up new keys
python3 tools/sprite_pipeline.py --help   # --overwrite-clean KEY..., --rebuild-palette, --no-input
```

```
art/keys/*.png + keys.json  (read-only inputs; rejected/ is ignored)
  -> art/clean/<key>.png        cleaned keys, 384×384, shared palette — safe to hand-edit
  -> assets/characters/sakshi/<clip>/frame_%03d.png
  -> dialogue_packs/*/manifest.json   "assets" block of every pack
  -> art/preview/<clip>.gif, contact_sheet.png, index.html
```

**Decisions baked in**

- **Grid**: neutral's uneven grid (125 cells per side) is detected once and every key is snapped to
  it, so unchanged areas are pixel-identical between frames (no shimmer between neutral, talk and
  blink). Each art pixel becomes 3×3 output pixels, because the generator draws the face at about
  twice the grid's resolution (with one colour per cell the mouths and blink lines disappear).
- **Canvas**: 128×128 art pixels = **384×384** frames, shown at integer scale **1**. The app only
  ever scales sprites by whole numbers with nearest-neighbour sampling: no smoothing, no
  fractional fit (`CharacterWidget`, covered by `tests/test_render.cpp`).
- **Background**: flood fill from the image edges only (white is never colour-keyed: glare, eyes,
  earrings and the glass are white). Light pockets trapped between curls within 2 art px of the
  outside are cleared; deeper ones are kept. `tools/sprite_overrides.json` lists extra areas to
  clear (the white sliver between her legs).
- **Palette**: one shared palette, `tools/sprite_palette.json`: 24 colours from neutral (outline
  and white pinned) + 4 expression accents (blush, mouth). Other keys' drifted skin is normalised
  to neutral's colours. It's frozen so re-runs are stable; `--rebuild-palette` recomputes it. The
  same palette is written to `art/clean/sakshi.gpl` for Pixelorama/GIMP.
- **Facing**: front-facing, never mirrored (`mirror_on_left` defaults to `false`; mirroring would
  flip her hair parting).
- **Alignment**: every key is aligned to neutral on the face region in whole art pixels; the run
  reports the offsets (all 0 for the current keys).

**Clips** (`CLIPS` at the top of the script)

| Clip | Keys | Frames / fps | Notes |
|---|---|---|---|
| `wave` | wave1, wave2 | 6 @ 5, once | intro of every appearance; wave2's hand moved 1 art px further out |
| `idle`, `neutral` | neutral, blink | 24 @ 8 | 1 art px breathing bob, one blink per 3 s |
| `talk` | neutral, talk, blink | 16 @ 8 | played while the bubble types, for neutral/idle lines only |
| `happy` | happy, loving_alt | 8 @ 8 | the two alternate (a laugh) + sparkles |
| `loving` | loving / hug / teary | 12 @ 6 | three variants, one picked per appearance (never twice in a row) + hearts |
| `caring` | caring | 8 @ 4 | gentle bob |
| `sassy` | sassy | 4 @ 4 | pulsing anger mark |
| `sleepy` | sleepy | 12 @ 4 | slow bob + rising z's |

Overlays (sparkles, z's, anger mark, hearts) are drawn in code on the art-pixel grid with palette
colours only. A clip whose keys are missing is skipped and the app uses its placeholder for that
mood until the key exists.

**Hand edits**: edit `art/clean/<key>.png` (e.g. in Pixelorama). The pipeline records what it wrote
in `art/clean/.pipeline.json`; a clean file that differs from that and is newer than its key is
never overwritten without asking (it prompts in a terminal, and keeps the file with `--no-input`).
Later stages always use the clean file on disk, so your edits flow into the clips. Use
`--overwrite-clean KEY` to throw an edit away.

**Adding / replacing keys**: put the PNG in `art/keys/`, list it in `keys.json`, re-run. New keys
for an existing clip role (e.g. a better `talk.png`) are used automatically; other new keys are
cleaned and reported as unused until a clip in `CLIPS` references them.

**Manifest `assets` block** (written by the pipeline, identical in every pack):

```json
"assets": {
  "character_dir": "../../assets/characters/sakshi",
  "frame_pattern": "<mood>/frame_%03d.png",
  "size": [384, 384],
  "scale": 1,
  "anchor": "bottom",
  "bubble_target": [198, 24],
  "moods": {
    "idle":   {"fps": 8, "loop": true, "frames": 24},
    "loving": {"fps": 6, "loop": true, "frames": 12, "variants": ["loving", "loving_hug", "loving_teary"]},
    "wave":   {"fps": 5, "loop": false, "frames": 6}
  }
}
```

- `size`: frame size in pixels; `scale`: whole-number display scale. On-screen box = size × scale.
  A frame with a different size than declared is placed by `anchor`, never resized.
- `moods.<name>`: `fps`, `loop` (the `wave` intro plays once), `frames` (informational; the app
  counts the files), `variants` (clip folders; one is picked per appearance).
- `bubble_target`: the point (frame pixels) the bubble's tail aims at — the top of her head.
- Frames are 8-bit palette PNGs with a transparent index; the app keeps them as 8-bit images and
  frees them after every appearance (about 150 KB per 384² frame while she's visible).
- Fallbacks: a mood without an entry or without `frame_000` uses the QPainter placeholder; if the
  mood has art but `wave` doesn't, the intro is skipped. Frames are re-scanned at every appearance,
  so new art needs no restart.
- HiDPI: with a fractional monitor scale the integer `scale` becomes fractional device pixels;
  keep the monitor at an integer scale (yours is 1) for crisp pixels.

---

## 8. How it works

| Class | File | Role |
|---|---|---|
| `OverlayWindow` | `src/OverlayWindow.*` | layer-shell surface (Overlay layer, anchored corner, keyboard none, exclusive zone −1); slide = animated margin; input region = character only; X11 fallback |
| `CharacterWidget` | `src/CharacterWidget.*`, `src/Placeholder.*` | sprite clips from the pack manifest (integer scale, nearest-neighbour, variants, talk while typing) or the QPainter placeholder; input region = her opaque pixels; timer runs only while visible |
| `SpeechBubble` | `src/SpeechBubble.*` | pixel-style (or rounded) bubble + tail, full layout first, typewriter by grapheme cluster (emoji never split) |
| sprite pipeline | `tools/sprite_pipeline.py` | art keys → clean pixel art → clips, manifests, previews (§7) |
| `DialogueStore` | `src/DialogueStore.*` | packs via manifests, mixed mode, hot reload, per-pack repeat history |
| `Scheduler` | `src/Scheduler.*` | slots / break / random / resume; one single-shot timer to the next event (≤ 10 min, re-checks the wall clock; detects suspend) |
| `ControlServer` | `src/ControlServer.*` | `QLocalServer`, one JSON line per request |
| `Config` | `src/Config.*` | defaults + deep merge, in-place `active_pack` rewrite |
| `Controller`, `TrayIcon` | `src/Controller.*`, `src/TrayIcon.*` | queue, DND/snooze/lock/fullscreen policy, docked/peek, commands; StatusNotifierItem tray |
| `HyprEvents` | `src/HyprEvents.*` | Hyprland socket2 listener (reconnects with backoff); fullscreen/focus changes hide docked her |
| `sakshictl` | `ctl/sakshictl.cpp` | QtCore+QtNetwork client |

Notes:
- The app forces Qt's built-in *Fusion* style: your Kvantum theme (`blur_translucent=true`) would
  otherwise ask Hyprland to blur a rectangle behind the whole overlay.
- The bubble font is your UI font resolved through fontconfig, followed by the pack's
  `display.emoji_font` (Noto Color Emoji), so emoji render in colour.

---

## 9. Troubleshooting

- **No tray icon** → add waybar's `tray` module (§2). Everything else works without it.
- **"sakshi is already running"** → `sakshictl quit` (or `systemctl --user stop sakshi`).
- **She appears on the wrong monitor** → `"monitor": "eDP-1"` (see `hyprctl monitors`).
- **Not on Hyprland**: on other wlroots compositors (sway, river, …) the layer shell works too; on
  GNOME/X11 `backend: auto` uses a plain always-on-top window via XWayland/X11 (there the bubble
  area isn't click-through).
- **Slide stops part-way / docked bubble never shows** → Qt stopped committing after a late frame
  callback ("Didn't receive frame callback in time" with
  `QT_LOGGING_RULES=qt.qpa.wayland.backingstore=true`). Sakshi sets
  `QT_WAYLAND_FRAME_CALLBACK_TIMEOUT=0` itself; make sure nothing in your environment overrides it.
- **Logs**: `journalctl --user -t sakshi` (or the terminal); add `--verbose` for scheduler decisions.
