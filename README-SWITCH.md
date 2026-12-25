# OpenBLOPS-NX on Nintendo Switch

OpenBLOPS-NX runs the whole game on the Switch: the Campaign, Zombies (the base
game and the DLC maps), and Multiplayer. It is built with devkitPro and libnx
(or libounce on Switch 2) and renders through **DXVK**: the engine's Direct3D 9
runs on a native ARM64 DXVK over Vulkan (Mesa NVK), not through OpenGL. Switch
renders at **1280x720** handheld and docked, and Switch 2 renders at
**1920x1080**.

This branch adds **ZMSaver** — a solo Zombies save-and-resume modification for
Nintendo Switch and Nintendo Switch 2 — along with Switch performance
optimizations.

You need your own copy of the retail PC game. No game data is in this
repository and none ever should be. See the [project README](README.md) for an
overview and the PC build.

## The executables

| Console | File | Title / Version | Modes |
|---|---|---|---|
| Switch | `ZMS-OpenBLOPS-NX.nro` | `OpenBlops-NX: ZMSaver` (`1.1.0`) | Campaign and Zombies with ZMSaver (single-player, OpenBLOPS-NX 1.2.0) |
| Switch | `OpenBLOPS-NX-MP.nro` | `OpenBLOPS-NX-MP` (`1.2.0`) | Multiplayer (unchanged original metadata) |
| Switch 2 | `ZMS-OpenBLOPS-NX2.nro` | `OpenBlops-NX2: ZMSaver` (`1.1.0`) | Campaign and Zombies with ZMSaver (single-player, OpenBLOPS-NX 1.2.0) |
| Switch 2 | `OpenBLOPS-NX2-MP.nro` | `OpenBLOPS-NX2-MP` (`1.2.0`) | Multiplayer (unchanged original metadata) |

The ZMSaver single-player executables use distinct filenames so they install
side-by-side next to your existing `OpenBLOPS-NX.nro` / `OpenBLOPS-NX2.nro`
without overwriting your original installation. They live in
`sdmc:/switch/OpenBLOPS-NX/` (Switch) or `sdmc:/switch/OpenBLOPS-NX2/` (Switch
2) next to the game data, and can still launch the sibling Multiplayer
executable from the in-game menu.

## Installing

Set up the base game first if you have not already. The [web installer](installer/README.md)
does all of this in the browser: choose your console and your PC Black Ops
folder and it produces `switch/OpenBLOPS-NX/` (or `switch/OpenBLOPS-NX2/` for
Switch 2) with the base executables from the latest release, your game data, and
the converted zones.

### Installing ZMSaver

Download `ZMS-OpenBLOPS-NX.nro` (for Nintendo Switch) or
`ZMS-OpenBLOPS-NX2.nro` (for Nintendo Switch 2) from Releases and drop it into
your existing OpenBLOPS-NX folder on your SD card:

```
sdmc:/switch/OpenBLOPS-NX/          (or OpenBLOPS-NX2/ on Switch 2)
  ZMS-OpenBLOPS-NX.nro              (or ZMS-OpenBLOPS-NX2.nro on Switch 2)
  OpenBLOPS-NX.nro                  (optional: your original SP build)
  OpenBLOPS-NX-MP.nro               (or OpenBLOPS-NX2-MP.nro on Switch 2)
  main/                             from the PC game
  zone/                             from the PC game
  localization.txt                  from the PC game
  kbz/                              the converted zones (see below)
  saves/zmsaver/                    created automatically for ZMSaver slots
```

**Launch in application mode**, not from the album applet: hold **R** while
opening any installed game to enter the Homebrew Menu, then start
**OpenBlops-NX: ZMSaver** (`ZMS-OpenBLOPS-NX.nro`) or
**OpenBlops-NX2: ZMSaver** (`ZMS-OpenBLOPS-NX2.nro`). The applet has too little
memory for the game.

### Zones: KBZ

The PC fastfiles (`zone/*.ff`) are written for a 32-bit engine: pointers and
structures inside them have x86 sizes. The Switch build is 64-bit, so each zone
is converted once into a `.kbz` with the 64-bit layout (`tools/ffconv`, which
the web installer runs as WebAssembly). The game loads `kbz/` and never the
`.ff` files. To convert from a shell instead (UCRT64, after
`tools/ffconv/build.sh`):

```sh
GAME=/path/to/black-ops sh tools/nx/convert-zones.sh
```

## ZMSaver

ZMSaver lets you save and resume solo Zombies matches across all 10 base-game
and DLC maps (Kino der Toten, Five, Ascension, Call of the Dead, Shangri-La,
Moon, Nacht der Untoten, Verrückt, Shi No Numa, and Der Riese).

- **Saving & Loading in Match:** In a solo Zombies match, **Save Game** and
  **Load Game** appear in the pause menu between **Restart Level** and **Quit**.
  Saving is available starting at round 2 (temporarily disabled during
  transitions, teleports, perk animations, or an active Pack-a-Punch purchase).
  Each map has 10 slots showing the saved round, timestamp, and a live scene
  thumbnail preview. Overwriting an occupied slot requires confirmation.
- **Resume Prompt on Map Select:** Selecting a solo Zombies map that already has
  a save opens a **Yes / No** prompt. Choose **Yes** to jump straight into
  **Load Game** for that map or **No** to start a fresh match.
- **Full Match Restoration:** Restores player points, scoreboard stats, health,
  weapons, ammo, perks (including solo Quick Revive purchase count and Mule Kick
  weapon order), grenades and equipment, opened doors and debris, power, Mystery
  Box state, window boards, traps, power-ups, map-specific progression, and
  wave/enemy state.
- **Deleting Saves:** In **Save Game**, **Load Game**, and **Saved Games**,
  highlight any occupied slot and **Press X to Delete Save** (press **X** twice
  to confirm so you cannot accidentally delete a save).
- **Options > ZMSaver:**
  - **Autosave:** Automatically saves each eligible round (updating the loaded
    slot, or claiming the first empty slot in a fresh match) and displays a
    small animated yellow `AutoSaving...` indicator in the top-right corner.
  - **Reset Mystery Box Hits:** Resets the Mystery Box hit counter when loading
    a save while keeping its saved box location.
  - **Save Load Countdown:** Shows a 5-second countdown before resuming gameplay
    after loading a save.
  - **Saved Matches:** Opens the **Saved Games** browser, where you can hover
    the map name in the top-left corner and press Left/Right to cycle through
    all 10 Zombies maps, inspect slots and thumbnails, and delete saves.

- **Mod-Launcher & Loose-Script Coexistence:** ZMSaver is automatically
  disabled whenever any mod is loaded from the Zombies **MODS** menu, or when
  Plutonium loose `.gsc` scripts are active on the current map, and re-enables
  cleanly when returning to Unmodded Black Ops.

Save files (`.zmsnapshot` banks and `.zmthumb` thumbnails) are stored under
`sdmc:/switch/OpenBLOPS-NX/saves/zmsaver/` (or `OpenBLOPS-NX2/saves/zmsaver/` on
Switch 2). Copy both the `.zmsnapshot` and `.zmthumb` files for a slot if you
move saves to another SD card or installation.

## Settings

`sdmc:/switch/OpenBLOPS-NX/cmdline.txt` is appended to the command line at
start, so any `+set dvar value` there overrides the defaults (a map command in
it is moved to the end, so `+set` lines always apply first). Graphics settings
saved in `config.cfg` (in the same folder) also override the built-in defaults;
delete it to return to them.

- `playername.txt` (first line) is the player name; first start writes a
  random `playerNNNN` there.
- `dxvk-sarek.conf` next to the executables configures DXVK (a copy is in
  `switch-meta/`).
- Set **FPS Limit** under **Options > Graphics**. The engine applies the
  limit immediately and saves it. Until you pick a preset, the game uses
  `com_maxfps`. Use the in-game limit in place of `dxvk.maxFrameRate`.
  Change **VSync** in the same menu. Remove any `+set r_vsync` override
  from `cmdline.txt` to keep your menu choice after restarting the game.
- Online play: the community server browser and public hosting need a
  directory endpoint, `+set bo1_directory IPv4:port` (or the build's default).
  Direct-IP and offline matches with bots need nothing.

## Controls

Face buttons are mapped by **position** (`src/nx/nx_xinput.cpp`): the game is
written for an Xbox pad, so in game the Switch's bottom button does what the
Xbox A does (jump). Menus use the Nintendo convention: **A confirms, B goes
back**. Prompts use Switch button labels.

| Switch | Menus | In game |
|---|---|---|
| D-pad / left stick | move focus | move |
| A (right) | confirm | the Xbox B binding |
| B (bottom) | back | the Xbox A binding (jump) |
| Y (left) / X (top) | Y refreshes the server browser, X deletes saves in ZMSaver popups / opens Friends where shown | Xbox X / Xbox Y |
| L / R | Rotate the character in Create a Class | Xbox LB / RB |
| + / − | Start / Back | pause / scores |
| ZL / ZR | | aim / fire |

Text fields (server name, passwords) open the Switch keyboard.
In Create a Class, press down from Face Paint to reach the footer buttons.
Press **A** on the faction to edit it with left and right, then **B** to keep
the choice and return to the footer buttons.

**Motion aim.** With **Options > Controls > Gamepad > MOTION AIM** set to a
sensitivity, turning the controller aims while you aim down sights (ZL held,
or toggled on). It adds to the right stick. The value is the number of
in-game degrees per degree the controller turns, scaled down by the weapon's
zoom. **DISABLED** turns it off, and it starts off. It works with the
console in handheld mode, a Pro Controller or a Joy-Con pair (aiming with the
right Joy-Con). The setting is `nx_gyroAim` (0 = off). If either axis turns
the wrong way on your controller, flip it with `+set nx_gyroInvertYaw 1` or
`+set nx_gyroInvertPitch 1`.

## Building

Use devkitPro (devkitA64, libnx — or the Ounce toolchain for Switch 2) under
its MSYS2 shell. Run `tools/nx/prepare-dxvk.py` with the pinned Mesa 26.3.1
unified Horizon SDK archive and DXVK COM header checkout, then run
`python3 tools/nx/prepare-sarek.py` to prepare DXVK Sarek 1.14.1 in
`build-nx/deps/`. Build the executables with:

```sh
sh tools/nx/build-sarek.sh      # Switch  -> build-nx/NX-build/
sh tools/nx/build-switch2.sh    # Switch 2 -> build-nx/NX2-build/
```

Each script builds the native DXVK once (`renderer`), then the SP and MP
executables into `build-nx/NX-build/` (or `build-nx/NX2-build/`). The matching
ELFs, which crash reports are resolved against, stay in `sp/KisakBlack.elf` and
`mp/KisakBlack.elf`; keep them with the NROs they belong to.

The NRO names and NACP (title, author, version) are in `cmake/switch.cmake`.
Pass `ICON=/path/to/icon.jpg` (a 256×256 JPEG) to embed a custom homebrew menu
icon; without `ICON`, the NROs carry libnx's default icon.

To inspect embedded mod markers or combine compatible source checkouts (such as
merging **Animated Camos** with **ZMSaver**) before building, use
`tools/nx/nx_mods.py`:

```sh
python3 tools/nx/nx_mods.py inspect build-nx/NX-build/ZMS-OpenBLOPS-NX.nro
python3 tools/nx/nx_mods.py compose --help
```

## Debugging

**Log.** Everything the game prints goes to
`sdmc:/switch/OpenBLOPS-NX/kisakblack.log` through an asynchronous ring, so
printing never waits on the SD card. Assertions print an `ASSERTBEGIN` /
`ASSERTEND` block before they stop the game.

**Crashes.** On a fault the log gets an `[nx-crash]` block: the exception, `pc`,
`lr`, the fault address, the registers, and the code addresses found on the
stack as offsets into the ELF. Resolve them with the ELF of the **same** build:

```sh
$DEVKITPRO/devkitA64/bin/aarch64-none-elf-addr2line -f -C -i -e build-nx/NX-build/sp/KisakBlack.elf 0x52b344 0x533250
```

The stack list is a scan, not a frame walk: read it top down, and expect some
stale addresses. A trap right after an `ASSERTBEGIN` block is an engine assert,
not a fault. A fault address that looks real with its top bits missing is a
pointer that went through 32 bits somewhere (an LP64 bug). Atmosphère reports
in `sdmc:/atmosphere/crash_reports/` resolve the same way.

**Profiling.** `+set nx_telemetry 1` adds periodic `[nx-prof]` reports (the
costliest scopes per frame, per thread) and an `[nx-hitch]` line for every slow
frame with the scopes that took its time. Off by default.

**Memory.** `[nx-mem]` lines report the heap every few seconds and every large
allocation or refusal. Large blocks end against a guard page, so an overrun
faults at the writing instruction instead of corrupting the heap.

**LP64 checks.** `sh tools/nx/lp64check.sh <file.cpp>` and
`sh tools/nx/lp64scan.sh <src subdirs>` list pointer truncations the way a
sanitised build would.

## Credits

See the [project README](README.md#credits).
