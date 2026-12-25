# OpenBLOPS-NX on Nintendo Switch and Switch 2

The port runs Direct3D 9 through native ARM64 DXVK and Vulkan (Mesa NVK). The original Switch renders at 1280×720 in handheld and docked modes.

## Installing

Set up the base game first. Choose your console and your PC Black Ops folder
with any DLC you want to play in the [OpenBLOPS-NX web installer](installer/README.md).
It copies `main/`, `zone/`, and `localization.txt`, converts the zones into
`kbz/`, and adds the base game executables. Install the resulting `switch/`
folder at the SD card root. [Upstream releases](https://github.com/HDErick/OpenBLOPS-NX/releases/latest)

| Console | Install folder | Campaign and Zombies | Multiplayer |
| --- | --- | --- | --- |
| Switch | `sdmc:/switch/OpenBLOPS-NX/` | `OpenBLOPS-NX.nro` | `OpenBLOPS-NX-MP.nro` |
| Switch 2 | `sdmc:/switch/OpenBLOPS-NX2/` | `OpenBLOPS-NX2.nro` | `OpenBLOPS-NX2-MP.nro` |

### Animated Camos

| Layout | Switch | Switch 2 |
| --- | --- | --- |
| With Misty (Normal) | `T5-AC-NX-With-Misty-Normal.zip` | `T5-AC-NX2-With-Misty-Normal.zip` |
| With Misty (Goth) | `T5-AC-NX-With-Misty-Goth.zip` | `T5-AC-NX2-With-Misty-Goth.zip` |
| Without Misty | `T5-AC-NX-Without-Misty.zip` | `T5-AC-NX2-Without-Misty.zip` |

1. Extract the two NROs for your console from the shared executable ZIP
   into its existing install folder, replacing both base NROs.
2. Extract one patch ZIP for your console over the SD card root. For the
   alternate Moon spawn fix, follow `optional/Moon-spawn-fix/README.txt` in
   the chosen ZIP.
3. Hold **R** while opening an installed game to enter Homebrew Menu in
   application mode; or use an NSP forwarder to have it as an app on your switch.
   Launch the Campaign and Zombies NRO for Zombies.
   You can switch between the SP and MP builds from the game menus.

## Settings

The game appends `cmdline.txt` from the console's install folder to the
command line at startup. Put `+set dvar value` there to override the default
settings. Any map command runs after the `+set` lines. Graphics settings are
saved in `config.cfg` in the same folder.

- **Options > Game** has the **Animated Textures**, **Main Menu TVs**,
  **Mystery Box**, **George Romero**, and **Trap Switches** toggles. Restart the
  game to apply changes. The master toggle restores stock visuals and stock
  player models. Each of the other toggles restores stock visuals for its own
  feature.
- **Options > Graphics** has **Field of View** (55–130) and **FOV Scale**
  (0.8–2.0).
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

Use devkitPro under its MSYS2 shell with devkitA64 and libnx for Switch or
the Ounce toolchain for Switch 2. Run
`python3 tools/nx/prepare-dxvk.py --console <switch|switch2> --mesa-zip <sdk.zip> --dxvk-source <dxvk-checkout>`
with the target's pinned Mesa 26.3.1 SDK ZIP and DXVK COM header checkout, then
run `python3 tools/nx/prepare-sarek.py` to prepare DXVK Sarek 1.14.1 in
`build-nx/deps/`.

| Console | Builds SP and MP | Output |
| --- | --- | --- |
| Switch | `bash tools/nx/build-sarek.sh` | `build-nx/NX-build/` |
| Switch 2 | `bash tools/nx/build-switch2.sh` | `build-nx/NX2-build/` |

Keep each build's `sp/KisakBlack.elf` and `mp/KisakBlack.elf` with its NROs
for crash symbolication. See [cmake/switch.cmake](cmake/switch.cmake) for the
NRO names and metadata. Use `python3 tools/nx/nx_mods.py inspect <file.nro>`
to read an executable's mod ID. The `compose --help` subcommand explains how
to combine compatible source checkouts before building.

### Fastfile conversion

The web installer runs [ffconv](tools/ffconv) as WebAssembly to convert x86
PC fastfiles (and Zombies mods) to the port's 64-bit KBZ format. The camo
layout ZIPs already contain converted patches. For shell conversion, build the
converter with `tools/ffconv/build.sh` before running this command from a UCRT64
shell.

```sh
ALL=1 GAME=/path/to/black-ops sh tools/nx/convert-zones.sh
```

For local testing, [package-camo-layouts.py](tools/nx/package-camo-layouts.py)
rebuilds bundled ZIPs from existing Switch layout archives and built NROs.
Pass `--source-dir` to point to the input ZIPs and `--console switch2` for
Switch 2 output.

## Debugging

**Log.** Everything the game prints goes to `kisakblack.log` in the console's
install folder through an asynchronous ring, so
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
