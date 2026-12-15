# ZMSaver-NSO

Loadable Atmosphère `subsdk1` engine mod implementing **ZMSaver V1.0** (in-game Zombies save/load, per-map save management, thumbnails, and round AutoSave) for OpenBLOPS-NX (SP) on the `compressed-nsp` branch.

## Architecture

- **`subsdk1` (SP only):** Built as a relocatable AArch64 NSO from `ZMSaver-NSO/src/` (`zmsaver_subsdk.cpp`, `zmsaver_thumbnail.cpp`, `zmsaver_ui.cpp`, `game_mp/zmsaver_capture.cpp`, `game_mp/g_zmsaver_sp.cpp`), linking dynamically against the SP `main.nso` symbol export table (`tools/nx/subsdk/main_exports.list`) and registering all engine/UI/VM/capture hooks at startup via `T5NxMod_Register`.
- **Exact Build ID Targeting:** Embeds a `T5NXMOD1` header with the exact 20-byte SHA-1 Build ID of its target SP `main.nso`. Mismatched binaries are safely skipped at startup with a clear log message rather than crashing.

## Building & Verifying

Requires devkitPro (`devkitA64`, `libnx`, `elf2nso`) and an already-built SP `OpenBLOPS-NX.nso` + `build-nx/NX-build/sp/KisakBlack.elf`:

```sh
# Full compile + verify:
bash tools/nx/subsdk/build-all-subsdks.sh

# Fast Build-ID re-stamp when only main.nso changed (reuses cached .o files):
bash tools/nx/subsdk/build-all-subsdks.sh --restamp
```

Outputs and verifies `build-nx/out/ZMSaver-Atmosphere/atmosphere/contents/0100B01015000000/exefs/subsdk1` via `tools/nx/subsdk/verify-subsdk.py` (0 unresolved symbols, 0 RO/RX relocations, exact Build ID match).

## Installing Alongside a Packed NSP

Pass `-WithSubsdks zmsaver` (or `-WithSubsdks both` to bundle alongside Animated Camos) to `tools/nx/pack-nsp.ps1` (or choose **ZMSaver** / **Both** in the local web installer):

```powershell
.\tools\nx\pack-nsp.ps1 -PackMode Launchers -Platform switch1 -WithSubsdks zmsaver -OutPath ".\build-nx\out" -KeysPath "$env:USERPROFILE\.switch\prod.keys"
```

The packer verifies that `subsdk1` matches the packed SP `main.nso` Build ID before exporting:

```text
sdmc:/atmosphere/contents/
  0100B01015000000/        # SP & Zombies (0100B01025000000 on Switch 2)
    exefs/subsdk1
```

## Runtime Rules & Compatibility

- **Per-Account Isolation:** Each Switch user gets isolated ZMSaver settings and save slots under `sdmc:/switch/OpenBLOPS-NX/players/<AccountName>/saves/`.
- **Animated Camos Co-Existence:** 100% compatible with `AnimatedCamos-NSO` (`subsdk0`) when both are installed simultaneously.
- **Strict Mod-Launcher Interop:** ZMSaver is **always disabled** whenever **any** mod is loaded from the Zombies **MODS** popup (`src/nx/nx_mod_interop.cpp`), and automatically re-enabled when returning to Unmodded Black Ops.
