# OpenBLOPS-NX: ZMSaver

OpenBLOPS-NX is a source reconstruction of **Black Ops** for Windows PC and Nintendo Switch. Campaign, Multiplayer, and Zombies are playable, including the base-game and DLC Zombies maps.

The port was made primarily by [HDErick](https://github.com/HDErick) and [NaGaa95](https://github.com/NaGaa95/), then later improved by Voyd, [Bap](https://github.com/Geekmaxxer) and [Joolace](https://github.com/Joolace).

- **Campaign** uses the single-player build and supports saving and resuming at checkpoints.
- **Multiplayer** uses a separate build. Direct-connect builds include a community server browser, public and password-protected hosting, and offline matches with bots.
- **Zombies** runs from the single-player build. It supports solo play (with **ZMSaver** save-and-resume support on this branch), custom maps & mods via the Zombies **MODS** menu, Dead Ops Arcade, Plutonium-compatible loose `.gsc` scripts, and online co-op in direct-connect builds with Zombies networking.
- **Local split-screen** is experimental.

You need your own copy of the PC game and the DLC files for any DLC you want to play. This repository contains source code and tools. Game data comes from your installation.

## ZMSaver

**ZMSaver** (v1.1.0, based on OpenBLOPS-NX **v1.2.0**) is a solo Zombies save-and-resume modification for OpenBLOPS-NX on Nintendo Switch and Nintendo Switch 2. Its main purpose is to let you save high-round or mid-match solo Zombies runs at any eligible point and resume them later without losing your setup, progression, or round state. [Switch installation guide](README-SWITCH.md#installing)

### Features

- **In-Match Save & Load:** Adds **Save Game** and **Load Game** right inside the solo Zombies pause menu (available starting at round 2), with 10 save slots per map under `saves/zmsaver/`. Each slot displays the saved round, timestamp, and a live scene thumbnail preview.
- **Resume Prompt on Map Select:** Selecting a solo Zombies map that already has a saved match prompts you to jump straight into **Load Game** or start a fresh match.
- **Full Match Restoration (All 10 Maps):** Restores player points, scoreboard stats, health, weapons, ammo, perks (including solo Quick Revive purchase count and Mule Kick weapon order), grenades and equipment, doors, debris, power, Mystery Box state, window boards, traps, power-ups, map-specific progression, and wave/enemy state across Kino der Toten, Five, Ascension, Call of the Dead, Shangri-La, Moon, Nacht der Untoten, Verrückt, Shi No Numa, and Der Riese.
- **ZMSaver Settings (`Options > ZMSaver`):**
  - **Autosave:** Automatically saves each eligible round (updating the loaded slot, or taking the first available slot in a fresh match) with a subtle animated `AutoSaving...` indicator in the top-right corner.
  - **Reset Mystery Box Hits:** Resets the Mystery Box hit counter when loading a save while preserving its saved location.
  - **Save Load Countdown:** Optional 5-second countdown before resuming gameplay after loading a save.
  - **Saved Matches:** Opens the **Saved Games** manager so you can cycle through all 10 Zombies maps, inspect saved slots and thumbnails, and delete saves (**Press X to Delete Save**, with double-press confirmation) across all ZMSaver popups.
- **Mod-Launcher & Loose-Script Coexistence:** Automatically disables ZMSaver whenever any mod is loaded via the Zombies **MODS** menu or whenever Plutonium loose `.gsc` scripts are active on a map, so modded runs and stock ZMSaver saves never collide. Returning to Unmodded Black Ops cleanly re-enables ZMSaver.
- **Side-by-Side Installation & Mod Composition:** Ships as `ZMS-OpenBLOPS-NX.nro` (Switch) and `ZMS-OpenBLOPS-NX2.nro` (Switch 2) so it installs right next to your existing `OpenBLOPS-NX.nro` without overwriting it. You can also combine the ZMSaver and Animated Camos source edits into a single build using `tools/nx/nx_mods.py`.
- **OpenBLOPS-NX v1.2.0 Baseline:** Includes upstream v1.2.0 improvements (Mesa 26.3.1, LinkerMod mod launcher, Dead Ops Arcade, host CPU/bandwidth reductions, Zombies join/pause fixes, Executive Order fixes, and Plutonium loose GSC script support) alongside Switch performance optimizations.

### Quick Install (Switch & Switch 2)

1. Set up base OpenBLOPS-NX first using the [web installer](installer/README.md) so your game data and converted `kbz/` zones are installed in `sdmc:/switch/OpenBLOPS-NX/` (Switch) or `sdmc:/switch/OpenBLOPS-NX2/` (Switch 2).
2. Download `ZMS-OpenBLOPS-NX.nro` (Nintendo Switch) or `ZMS-OpenBLOPS-NX2.nro` (Nintendo Switch 2) from Releases and place it in that same folder next to your existing executables and game data.
3. Open Homebrew Menu in application mode (hold **R** while opening an installed game) and launch **OpenBlops-NX: ZMSaver** (`ZMS-OpenBLOPS-NX.nro`) or **OpenBlops-NX2: ZMSaver** (`ZMS-OpenBLOPS-NX2.nro`). Your original `OpenBLOPS-NX.nro` and `OpenBLOPS-NX-MP.nro` remain untouched.

## Source and setup

- **Windows PC.** With Visual Studio 2022, CMake, and the June 2010 DirectX SDK, run `./tools/pc/build.ps1 -GameFolder "C:/path/to/GAMEFOLDER"` in PowerShell. It builds `OpenBLOPS.exe` (Campaign and Zombies) and `OpenBLOPS-MP.exe` (Multiplayer) in `build-nx/PC-build/`.
- **Nintendo Switch and Switch 2.** Use the [web installer](installer/README.md) to combine the [latest OpenBLOPS-NX release](https://github.com/HDErick/OpenBLOPS-NX/releases/latest) with your PC game data and convert the installed zones, then add `ZMS-OpenBLOPS-NX.nro` (Switch) or `ZMS-OpenBLOPS-NX2.nro` (Switch 2). To build from source with devkitPro and the project's Mesa/DXVK dependencies, run `sh tools/nx/build-sarek.sh` (Switch) or `sh tools/nx/build-switch2.sh` (Switch 2). The NROs go to `build-nx/NX-build/` and `build-nx/NX2-build/`. [Switch notes](README-SWITCH.md)

Install the Switch game data and NROs in `sdmc:/switch/OpenBLOPS-NX/` (or `sdmc:/switch/OpenBLOPS-NX2/` on Switch 2). Open Homebrew Menu in application mode by holding **R** while opening an installed game. Choose `ZMS-OpenBLOPS-NX.nro` (`ZMS-OpenBLOPS-NX2.nro` on Switch 2) for Campaign and Zombies with ZMSaver, or `OpenBLOPS-NX-MP.nro` (`OpenBLOPS-NX2-MP.nro`) for Multiplayer.

Online server discovery and public listings require a community directory endpoint: set `bo1_directory` to its `IPv4:port` (see [Switch notes](README-SWITCH.md#settings)). Direct-IP and offline play are also available.

## Credits

- **Multiplayer implementation** came from SwagSoftware.
- **Initial base-game Zombies implementation** by [femboyvalve](https://github.com/femboyvalve).
- **Zombies DLC and the full single-player Campaign implementation** by [NaGaa95](https://github.com/NaGaa95/), who also contributed the original devkitPro scaffolding and mesa-switch work.
- **Installer idea and compression techniques** by [Chansey](https://github.com/ChanseyIsTheBest), [xsaja](https://github.com/xsaja) and [StevensND](https://github.com/StevensND).
- **Server design and online functionality** by [ToeKnee](https://github.com/tonytrawl)
- **ZMSaver** by [Geekmaxxer](https://github.com/Geekmaxxer).

## Other relevant projects

-- **Black Ops 2 Requiem Project** https://github.com/HDErick/BO2-Requiem-NX

Licensed under [GPL-3.0](LICENSE).
