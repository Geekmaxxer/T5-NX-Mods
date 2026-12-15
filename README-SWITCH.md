# OpenBLOPS-NX on Nintendo Switch

OpenBLOPS-NX runs the whole game on the Switch: the Campaign, Zombies (the base
game and the DLC maps), and Multiplayer. It is built with devkitPro and libnx
and renders through **DXVK**: the engine's Direct3D 9 runs on a native ARM64
DXVK over Vulkan (Mesa NVK), not through OpenGL. Every mode renders at
**1280x720**, handheld and docked.

You need your own copy of the retail PC game. No game data is in this
repository and none ever should be. See the [project README](README.md) for an
overview and the PC build.

## The two executables

| File | Modes |
|---|---|
| `OpenBLOPS-NX.nro` | Campaign and Zombies (the single-player executable) |
| `OpenBLOPS-NX-MP.nro` | Multiplayer |

Both are version 0.1.0 and live in `sdmc:/switch/OpenBLOPS-NX/` next to the game
data. Each can start the other (the SP <-> MP button in the menus).

## Installing

The [web installer](installer/README.md) does all of this in the browser: choose
your PC Black Ops folder and it produces `switch/OpenBLOPS-NX/` (a ZIP or a
folder) with both executables from the latest release, your game data and the
converted zones. By hand, the folder holds:

```
sdmc:/switch/OpenBLOPS-NX/
  OpenBLOPS-NX.nro
  OpenBLOPS-NX-MP.nro
  main/              from the PC game
  zone/              from the PC game
  localization.txt   from the PC game
  kbz/               the converted zones (see below)
```

**Launch in application mode**, not from the album applet: hold **R** while
opening any installed game to enter the Homebrew Menu, then start
`OpenBLOPS-NX` (Campaign, Zombies) or `OpenBLOPS-NX-MP` (Multiplayer). The
applet has too little memory for the game.

### Zones: KBZ & Lossless KBZZ

The PC fastfiles (`zone/*.ff`) are written for a 32-bit engine: pointers and
structures inside them have x86 sizes. The Switch build is 64-bit, so each zone
is converted once into a `.kbz` with the 64-bit layout (`tools/ffconv`, which
the web installer runs as WebAssembly). The game loads `kbz/` and never the
`.ff` files.

Converted `.kbz` files also support lossless **KBZZ** compression (`"KBZZ"` +
8-byte little-endian original size + Zstd frame with content checksum, natively
decompressed on the fly by `DB_ReadKbz` in `src/database/db_kbz_storage.cpp`).
Both `tools/nx/pack-nsp.py` and `tools/nx/convert-zones.sh` enable KBZZ level 9
by default, round-trip verify every packed zone, and keep whichever of `KBZ1` or
`KBZZ` is smaller. To convert from a shell instead (UCRT64, after
`tools/ffconv/build.sh`):

```sh
GAME=/path/to/black-ops sh tools/nx/convert-zones.sh
# Set NO_KBZZ=1 to keep plain KBZ1, or KBZZ_LEVEL=1..19 to adjust Zstd level
```

## Multi-Title Compressed NSP Architecture

In addition to Homebrew Menu NRO mode, this branch supports installing
OpenBLOPS-NX directly to the Switch Home Screen as compressed NSPs with native
Horizon OS 12.0+ RomFS LZ4 decompression and lossless KBZZ zone compression.

### Title IDs & Shared Cross-Console Assets DLC

Both Switch 1 and Switch 2 launchers mount the **same** console-agnostic shared
AddOnContent (DLC) archive (`0100B01015001001`), authorized via `main.npdm`
`FAC` range `[0100B01015000000..0100B01025002FFF]` and `FAH ContentOwnerIds`:

| Title / Archive | Title ID | Notes |
|---|---|---|
| Switch 1 SP & Zombies (`OpenBLOPS-NX`) | `0100B01015000000` | Home Screen Program + Control (`StartupUserAccount=1`) |
| Switch 1 Multiplayer (`OpenBLOPS-NX-MP`) | `0100B01015002000` | Home Screen Program + Control (`StartupUserAccount=1`) |
| Switch 2 SP & Zombies (`OpenBLOPS-NX2`) | `0100B01025000000` | Home Screen Program + Control (`StartupUserAccount=1`) |
| Switch 2 Multiplayer (`OpenBLOPS-NX2-MP`) | `0100B01025002000` | Home Screen Program + Control (`StartupUserAccount=1`) |
| **Shared Assets DLC (`assets:/`)** | `0100B01015001001` | AOC Base `0100B01015001000`; shared by Switch 1 & Switch 2 |

### Pack Modes (`All`, `Split`, `Launchers`, `Assets`)

`tools/nx/nsppack/` provides a self-contained C++20 Horizon 12.0+ LZ4 NSP
packer and verifier (runtime-dispatched AES-NI & SHA-NI with portable scalar
fallback, persistent worker thread pool capped politely at 75% of cores / max 12
by default, and strict IVFC + BKTR + NPDM + NACP cryptographic verification).

Build `nsppack` once from source before packing:

```sh
# Windows (MSVC x64 Developer Prompt — uses native CNG BCrypt for RSA-2048 PSS header_sign_2)
cl /nologo /std:c++20 /O2 /EHsc /MD /DNOMINMAX /Fe:tools/nx/nsppack/nsppack.exe tools/nx/nsppack/nsppack.cpp bcrypt.lib
# Windows (Clang/LLVM or MinGW-w64 x64)
clang++ -std=c++20 -O3 -DNDEBUG -Wall -Wextra -o tools/nx/nsppack/nsppack.exe tools/nx/nsppack/nsppack.cpp -lbcrypt
./tools/nx/nsppack/nsppack.exe self-test
```

Then pack with PowerShell (`tools/nx/pack-nsp.ps1`), Python
(`tools/nx/pack-nsp.py`), or the local [web installer bridge](installer/README.md):

| Mode (`-PackMode` / `--pack-mode`) | Output NSP(s) | NCA Layout | Use Case |
|---|---|---|---|
| `All` | `OpenBLOPS-NX[2]-*-LZ4.nsp` | `2P / 2C / 3M / 1D` (8 NCAs) | Single-file all-in-one install (SP + MP + Shared DLC for `-Platform switch1`, `switch2`, or `both`) |
| `Split` | `OpenBLOPS-Assets.nsp` + `OpenBLOPS-NX.nsp` and/or `OpenBLOPS-NX2.nsp` | `0P/0C/1M/1D` + `2P/2C/2M/0D` | Recommended for sharing & fast updates (`-Platform switch1`, `switch2`, or `both`) |
| `Launchers` | `OpenBLOPS-NX.nsp` / `OpenBLOPS-NX2.nsp` (~42 MiB) | `2P / 2C / 2M / 0D` (6 NCAs) | Instant engine update without game files or reinstalling `OpenBLOPS-Assets.nsp` |
| `Assets` | `OpenBLOPS-Assets.nsp` | `0P / 0C / 1M / 1D` (2 NCAs) | Console-agnostic shared game assets archive for both Switch 1 & Switch 2 (no NSOs needed) |

```powershell
# Guided interactive wizard (asks All-in-One vs Split, Switch 1 / Switch 2 / Both, etc.):
.\tools\nx\pack-nsp.ps1

# Workflow A — Single All-in-One NSP for one console:
.\tools\nx\pack-nsp.ps1 -PackMode All -Platform switch1 -GameDir "C:\Games\Call of Duty Black Ops" -OutPath ".\build-nx\out" -KeysPath "$env:USERPROFILE\.switch\prod.keys"

# Workflow B — Split NSPs (1 shared OpenBLOPS-Assets.nsp + OpenBLOPS-NX.nsp & OpenBLOPS-NX2.nsp):
.\tools\nx\pack-nsp.ps1 -PackMode Split -Platform both -GameDir "C:\Games\Call of Duty Black Ops" -NoMods -OutPath ".\build-nx\out" -KeysPath "$env:USERPROFILE\.switch\prod.keys"

# Fast ~42 MiB Launcher-only update (Switch 1, Switch 2, or Both) + Build-ID-verified Atmosphere subsdks:
.\tools\nx\pack-nsp.ps1 -PackMode Launchers -Platform switch1 -WithSubsdks both -OutPath ".\build-nx\out" -KeysPath "$env:USERPROFILE\.switch\prod.keys"
```

Useful flags:
- `-NoMods` / `--no-mods`: Excludes `mods/` (for clean unmodified base distribution).
- `-ExtraDir <dir>` / `--extra-dir <dir>`: Repeatable clean DLC overlay directory merged into `main/` and `zone/` without copying non-game files.
- `-KbzZstdLevel <1..19>` / `--kbz-zstd-level <N>` (default `9`) and `-NoKbzz` / `--no-kbzz`.
- `-AllCores` / `--all-cores`: Unlocks Cores `0..3` in SP & MP `main.npdm` KAC `ThreadInfo` (default is safe `0..2`). **Critical note:** Stock Horizon OS reserves Core 3 for system modules; the engine queries `svcGetInfo(InfoType_CoreMask)` dynamically at runtime, so it schedules worker/occlusion/audio threads onto Core 3 where permitted (CFW/emulators/custom kernels) and cleanly falls back to `0x7` (Cores 0–2) without crashing if a kernel restricts Core 3.
- `-WithSubsdks none|zmsaver|animated-camos|both` / `--with-subsdks`: Verifies the exact 20-byte Build ID inside each staged `subsdk0`/`subsdk1` NSO before packing and exports a ready-to-copy `atmosphere/` folder right beside the output NSP.

Note on compression layering: because KBZZ `.kbz` files are already Zstd-compressed, `nsppack` automatically stores incompressible KBZZ 64 KiB blocks as raw (`type=0`) inside the DLC NCA while LZ4-compressing `.iwd`, `.bik`, `.bmp`, and RomFS tables — avoiding double decompression at runtime.

## 3-Tier Virtual Filesystem & Post-Install Overrides

NSP builds resolve every engine asset (`.kbz`, `.ff`, `.iwd`, `.bik`, `.bmp`, mods) in strict 3-tier priority (`src/nx/nx_vfs.cpp`):

1. **`romfs:/` (Highest priority):** Atmosphère LayeredFS (`sdmc:/atmosphere/contents/<TitleID>/romfs/`) for hot-swapping replacement assets or adding new mods post-install.
2. **`assets:/` (Base archive):** Mounted LZ4-compressed Shared AddOnContent DLC NCA (`0100B01015001001`).
3. **`sdmc:/switch/OpenBLOPS-NX/` (Writable):** Configs, per-account `players/` profiles, ZMSaver saves, DXVK/Mesa shader cache, and `kisakblack.log` (Switch 2 uses `sdmc:/switch/OpenBLOPS-NX2/`).

**RomFS Auto-Discovery Trigger Rule:** Directory scanning of `romfs:/` (`.iwd`, `.ff`, `.kbz`, `.bik`, `.bmp`, `mods/`) runs **only** on FS init/start/restart, when opening the **MODS** popup in Zombies, and when loading/unloading a mod — never per-frame during gameplay.

### Post-Install Override Compression (`-CompressOverride`)

To add or replace assets in Atmosphère LayeredFS (`romfs:/`) without repacking the full NSP, use `-CompressOverride` (or `pack-nsp.py --compress-override`), which automatically routes by asset type:

- **`.kbz` (`KBZ1`) -> native KBZZ `.kbz`** (keeps `.kbz` extension; already-`KBZZ` files are skipped/copied without double compression).
- **`.ff` -> `ffconv` + native KBZZ `.kbz`**.
- **`.iwd`, `.bmp`, `.bik`, etc. -> seekable OPLZ `.lz4`** (`romlz4:/` transparent 64 KiB block decompression on read in `src/nx/nx_lz4_vfs.cpp`).
- **Whole mod folder -> routes `.ff`/`.kbz` to KBZZ (with 0-byte `.ff` placeholders) and binary assets to OPLZ `.lz4`** while copying small text/config/arena files raw.

```powershell
# Single .kbz or .ff -> KBZZ .kbz:
.\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\zombie_custom.kbz
.\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\mod.ff

# Single .iwd -> OPLZ .iwd.lz4:
.\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\iw_custom.iwd

# Whole custom map / mod folder:
.\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\mods\MyCustomMap -OutFile .\out\mods\MyCustomMap
```

## Per-Account Switch Player Profiles

NSP Control NCAs set `StartupUserAccount=1` so Horizon prompts for a Nintendo/local Switch profile on launch. On first launch for each account, OpenBLOPS-NX automatically creates an isolated FAT32-sanitized folder at `sdmc:/switch/OpenBLOPS-NX/players/<AccountName>/` (`src/nx/nx_profile.cpp`):

- Isolates `config.cfg`, per-mod profile configs, Animated Camos toggles, and ZMSaver save slots per Switch user.
- Follows the same event-driven discovery rule (FS init/start/restart and mod load/unload), and intentionally does **not** rescan player profiles when opening the **MODS** popup.

## Atmosphère `subsdk` Engine Mods (Animated Camos & ZMSaver)

Engine-level mods are built as loadable Atmosphère `subsdk` NSOs (`src/nx/nx_mod_loader.cpp`, `tools/nx/subsdk/`) rather than hardcoding them into the base executable:

- **[AnimatedCamos-NSO](AnimatedCamos-NSO/README.md)** (`subsdk0`, SP & MP)
- **[ZMSaver-NSO](ZMSaver-NSO/README.md)** (`subsdk1`, SP)

**Critical rules:**
- **Exact Build ID Enforcement:** Every `subsdk` embeds a `T5NXMOD1` header with the exact 20-byte SHA-1 Build ID of its target `main.nso`. Mismatched subsdks are safely rejected at startup without crashing.
- **Simultaneous Compatibility:** `subsdk0` (Animated Camos) and `subsdk1` (ZMSaver) can be loaded at the same time with zero hook, UI, or config conflicts.
- **Mod-Launcher Interop:** ZMSaver is **always disabled** whenever any mod is loaded from the **MODS** popup. Animated Camos is **disabled** whenever any custom map, overhaul, texture-modifying, or custom-weapon mod is loaded, and remains enabled only for unmodded play or pure UI/stock-tweak mods (`src/nx/nx_mod_interop.cpp`).
- **One-Command Subsdk Rebuild / Re-stamp:** Whenever you build new SP/MP NSOs, rebuild and verify all 3 subsdks with:

```sh
bash tools/nx/subsdk/build-all-subsdks.sh          # full compile + verify
bash tools/nx/subsdk/build-all-subsdks.sh --restamp # fast Build-ID re-stamp from cached objects
```

## Settings

`cmdline.txt` is appended to the command line at start — checked in
`romfs:/cmdline.txt` (Atmosphère LayeredFS, highest priority, including `.lz4`)
first and falling back to `sdmc:/switch/OpenBLOPS-NX/cmdline.txt`
(`OpenBLOPS-NX2` on Switch 2) — so any `+set dvar value` there overrides the
defaults (a map command in it is moved to the end, so `+set` lines always apply
first). Graphics settings saved in `config.cfg` (in the same folder) also
override the built-in defaults; delete it to return to them.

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
| Y (left) / X (top) | Y refreshes the server browser, X opens Friends where shown | Xbox X / Xbox Y |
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

Use devkitPro (devkitA64, libnx) under its MSYS2 shell. Run
`tools/nx/prepare-dxvk.py` with the pinned Mesa 26.3.1 archive and DXVK COM header
checkout, then run `python3 tools/nx/prepare-sarek.py` to prepare DXVK Sarek
1.14.1 in `build-nx/deps/`. Build both executables with:

```sh
sh tools/nx/build-sarek.sh
```

It builds the native DXVK once (`build-nx/NX-build/renderer`), then the two
executables into `build-nx/NX-build/`. In addition to the `.nro` files,
`cmake/switch.cmake` exports the dynamic symbol table (`tools/nx/subsdk/main_exports.list`)
and emits Horizon `.nso` binaries plus `.buildid` files alongside them for NSP
packing and `subsdk` targeting. The matching ELFs, which crash reports and
subsdk relocations are resolved against, stay in
`build-nx/NX-build/sp/KisakBlack.elf` and `build-nx/NX-build/mp/KisakBlack.elf`;
keep them with the NROs/NSOs they belong to.

Host subsystem regression tests (OPLZ VFS, per-account profile sanitization,
Mod-Launcher interop, `T5NXMOD1` header validation, KBZZ round-trip/checksum
verification, `-CompressOverride` routing, and all 3 split-NSP layouts) can be
run via:

```sh
python3 tools/nx/tests/test-nsp-subsystems.py
```

The NRO names and NACP (title, author, version) are in `cmake/switch.cmake`.
Both NROs use libnx's default icon.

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
