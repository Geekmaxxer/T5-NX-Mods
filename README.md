# OpenBLOPS-NX

OpenBLOPS-NX is a source reconstruction of **Black Ops** for Windows PC and Nintendo Switch. Campaign, Multiplayer, and Zombies are playable, including the base-game and DLC Zombies maps.

The port was made primarily by me and [NaGaa95](https://github.com/NaGaa95/), then later improved by Voyd, [Bap](https://github.com/Geekmaxxer) and [Joolace](https://github.com/Joolace)

- **Campaign** uses the single-player build and supports saving and resuming at checkpoints.
- **Multiplayer** uses a separate build. Direct-connect builds include a community server browser, public and password-protected hosting, and offline matches with bots.
- **Zombies** runs from the single-player build. It supports solo play and online co-op in direct-connect builds with Zombies networking.
- **Local split-screen** is experimental.

You need your own copy of the PC game and the DLC files for any DLC you want to play. This repository contains source code and tools. Game data comes from your installation.

## Source and setup

- **Windows PC.** With Visual Studio 2022, CMake, and the June 2010 DirectX SDK, run `./tools/pc/build.ps1 -GameFolder "C:/path/to/GAMEFOLDER"` in PowerShell. It builds `OpenBLOPS.exe` (Campaign and Zombies) and `OpenBLOPS-MP.exe` (Multiplayer) in `build-nx/PC-build/`.
- **Nintendo Switch.** Use the [web installer](installer/README.md) to combine the [latest release](https://github.com/HDErick/OpenBLOPS-NX/releases/latest) with your PC game data and convert the installed zones. To build from source with devkitPro and the project’s Mesa/DXVK dependencies, run `sh tools/nx/build-sarek.sh`. Both NROs go to `build-nx/NX-build/`. [Switch development notes](README-SWITCH.md)

Install the Switch game data and both NROs in `sdmc:/switch/OpenBLOPS-NX/`. Open Homebrew Menu in application mode by holding **R** while opening an installed game. Choose `OpenBLOPS-NX.nro` for Campaign or Zombies or `OpenBLOPS-NX-MP.nro` for Multiplayer.

Online server discovery and public listings require a community directory endpoint: set `bo1_directory` to its `IPv4:port` (see [Switch notes](README-SWITCH.md#settings)). Direct-IP and offline play are also available.

## Compressed NSP & Loadable Subsdk Mods (`compressed-nsp`)

This branch extends OpenBLOPS-NX with an experimental, storage-optimized Nintendo Switch NSP packaging pipeline, 3-tier VFS, per-account Switch profiles, and loadable Atmosphère `subsdk` engine mods while keeping standard Homebrew Menu NRO support intact:

- **Combined & Split Multi-Title Compressed NSPs:** Packs SP and MP as separate Home Screen titles backed by one shared, console-agnostic **AddOnContent (DLC)** archive (`0100B01015001001`) usable by both Switch 1 and Switch 2 launchers. Supports all-in-one (`all`), split (`split`), tiny ~42 MiB executable-only updates (`launchers`), and shared assets-only (`assets`) modes via `tools/nx/pack-nsp.ps1`, `tools/nx/pack-nsp.py`, or the local [web installer bridge](installer/README.md).
- **Two-Layer Lossless Compression:** Converts `.ff` zones to **KBZZ** (Zstd level 9 with content checksum, streamed natively by `DB_ReadKbz`) and packs the shared DLC RomFS using **Horizon OS 12.0+ native 64 KiB LZ4 BKTR blocks** (`tools/nx/nsppack/`), automatically storing already-compressed KBZZ blocks raw so there is zero double-decompression overhead.
- **3-Tier VFS & Post-Install Override Compression:** Prioritizes `romfs:/` (Atmosphère LayeredFS) -> `assets:/` (installed LZ4 DLC) -> `sdmc:/switch/OpenBLOPS-NX/` (writable configs, saves, shader cache, logs) with event-driven RomFS asset auto-discovery and smart post-install override compression (`.kbz`/`.ff` -> KBZZ; `.iwd`/`.bmp`/`.bik` -> seekable OPLZ `.lz4` via `romlz4:/`).
- **Per-Account Switch Player Profiles:** Automatically isolates configs, per-mod profiles, Animated Camos toggles, and ZMSaver saves per Nintendo/local Switch account under `sdmc:/switch/OpenBLOPS-NX/players/<AccountName>/`.
- **Optional 4-Core CPU Allocation:** Optional `--all-cores` / `-AllCores` packer flag unlocks Cores 0–3 in `main.npdm` alongside dynamic runtime `svcGetInfo(InfoType_CoreMask)` detection in the Switch engine.
- **Loadable Atmosphère `subsdk` Engine Mods:** Includes [AnimatedCamos-NSO](AnimatedCamos-NSO/README.md) (`subsdk0`, SP & MP) and [ZMSaver-NSO](ZMSaver-NSO/README.md) (`subsdk1`, SP) with strict 20-byte Build ID verification, mutual simultaneous compatibility, and Mod-Launcher interop enforcement.

See [README-SWITCH.md](README-SWITCH.md) for full NSP architecture, Title IDs, CLI instructions, and critical technical notes.

## Credits

- **Multiplayer implementation** came from SwagSoftware.
- **Initial base-game Zombies implementation** by [femboyvalve](https://github.com/femboyvalve).
- **Zombies DLC and the full single-player Campaign implementation** by [NaGaa95](https://github.com/NaGaa95/), who also contributed the original devkitPro scaffolding and mesa-switch work.
- **Installer idea and compression techniques** by [Chansey](https://github.com/ChanseyIsTheBest), [xsaja](https://github.com/xsaja) and [StevensND](https://github.com/StevensND).
- **Server design and online functionality** by [ToeKnee](https://github.com/tonytrawl)

## Other relevant projects

-- **Black Ops 2 Requiem Project** https://github.com/HDErick/BO2-Requiem-NX

Licensed under [GPL-3.0](LICENSE).
