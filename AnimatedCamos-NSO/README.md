# AnimatedCamos-NSO

Loadable Atmosphère `subsdk0` engine mod implementing **Animated Camos v3.1** for OpenBLOPS-NX (SP & MP) on the `compressed-nsp` branch, without modifying the base SP/MP executables or stock game assets.

## Architecture

- **`subsdk0` (SP & MP):** Built as a relocatable AArch64 NSO (`AnimatedCamos-NSO/src/animated_camos_subsdk.cpp`) that links dynamically against exported engine hooks in `main.nso` (`tools/nx/subsdk/main_exports.list`) and registers at startup via `T5NxMod_Register`.
- **Exact Build ID Targeting:** Embeds a `T5NXMOD1` header containing the exact 20-byte SHA-1 Build ID of its target SP or MP `main.nso`. If the base executable is updated without re-stamping `subsdk0`, the loader cleanly refuses the mismatched binary rather than crashing.
- **Modular RomFS Assets:** Animated Camos overlay fastfiles (`mod.kbz`, `mp_animatedcamos.kbz`, `patch_ui.kbz`, `zombie_moon_patch_spawn_fix.kbz`) are stored as lossless **KBZZ** `.kbz` overrides and `iw_animatedcamos.iwd.lz4` as a seekable **OPLZ `.lz4`** override under Atmosphère LayeredFS (`romfs:/`), keeping the base Assets DLC 100% unmodified.

## Building & Verifying

Requires devkitPro (`devkitA64`, `libnx`, `elf2nso`) and already-built SP/MP `main.nso` + `KisakBlack.elf` in `build-nx/NX-build/`:

```sh
bash tools/nx/subsdk/build-all-subsdks.sh
```

This compiles SP and MP `subsdk0`, stages them under `build-nx/out/AnimatedCamos-Atmosphere/atmosphere/contents/`, and validates every relocation, symbol export, and 20-byte Build ID via `tools/nx/subsdk/verify-subsdk.py`.

## Installing Alongside a Packed NSP

Pass `-WithSubsdks animated-camos` (or `-WithSubsdks both` to bundle alongside ZMSaver) to `tools/nx/pack-nsp.ps1` (or select **Animated Camos** / **Both** in the local web installer):

```powershell
.\tools\nx\pack-nsp.ps1 -PackMode Launchers -Platform switch1 -WithSubsdks animated-camos -OutPath ".\build-nx\out" -KeysPath "$env:USERPROFILE\.switch\prod.keys"
```

The packer verifies that SP and MP `subsdk0` match the exact Build IDs of the packed NSOs before exporting a ready-to-copy `atmosphere/` folder next to your `.nsp`:

```text
sdmc:/atmosphere/contents/
  0100B01015000000/        # SP & Zombies (0100B01025000000 on Switch 2)
    exefs/subsdk0
    romfs/kbz/{mod.kbz, patch_ui.kbz, zombie_moon_patch_spawn_fix.kbz}
    romfs/main/iw_animatedcamos.iwd.lz4
    romfs/zone/...         # 0-byte .ff placeholders
  0100B01015002000/        # Multiplayer (0100B01025002000 on Switch 2)
    exefs/subsdk0
    romfs/kbz/{mp_animatedcamos.kbz, patch_ui.kbz}
    romfs/main/iw_animatedcamos.iwd.lz4
    romfs/zone/...         # 0-byte .ff placeholders
```

## Runtime Rules & Compatibility

- **Per-Account Profiles:** Animated Camos settings save per Switch user under `sdmc:/switch/OpenBLOPS-NX/players/<AccountName>/`.
- **ZMSaver Co-Existence:** 100% compatible with `ZMSaver-NSO` (`subsdk1`) when both are installed simultaneously.
- **Mod-Launcher Interop:** Automatically disabled whenever a custom map, overhaul, texture-modifying, or custom-weapon mod is loaded via the Zombies **MODS** popup (`src/nx/nx_mod_interop.cpp`), and re-enabled cleanly upon returning to Unmodded Black Ops (or when loading a pure UI/stock-tweak mod with zero custom textures/weapons).
