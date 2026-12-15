# OpenBLOPS-NX Switch installer

Choose the directory containing your PC copy's `main/`, `zone/`, and
`localization.txt`. Then either:

- **Save as ZIP** (any current desktop browser): a ZIP holding
  `switch/OpenBLOPS-NX/` to extract onto the SD card's root. Chrome and Edge ask
  where to save it; Firefox and Safari stream it as a normal download through
  the installer's service worker (`sw.js`). The archive is written while it is
  made (stored ZIP64), so a multi-GB package never has to fit in memory.
- **Install to folder** (desktop Chrome or Edge): choose your SD card or a
  staging directory and the installer writes `switch/OpenBLOPS-NX/` there.

Both contain the two Switch executables, the original game data, and converted
`kbz/` zones.

The browser reads and converts game data locally. It attempts every `.ff` in the
selected installation, including installed DLC and localized zones. Check the
conversion report for unsupported or damaged files. A reported failure can
affect the map or mode that uses that zone.

## Mods and custom maps

Any PC mods already located inside your chosen Black Ops folder's `mods/` directory are automatically discovered and converted alongside base zones. Optionally choose an extra **mod folder** too: a PC mod or custom map folder that contains `mod.ff` (for example `mods/Nuketown`). It is installed to `switch/OpenBLOPS-NX/mods/<folder name>/` with a converted `.kbz` beside each of its zones, and it appears under **MODS** in Zombies. Log files the PC game wrote into the folder are left out.

## Multi-Title Horizon 12.0+ LZ4 + KBZZ NSP Packing (Local Bridge)

When served locally via `python installer/serve.py` (or `python installer/serve.py --skip-refresh` when using locally built NSOs), the installer exposes a loopback-only `/api/pack-nsp` endpoint backed by `tools/nx/pack-nsp.py` and `tools/nx/nsppack/nsppack.exe`. Click **Build Multi-Title LZ4 NSP** to pack directly from your local PC Black Ops folder with full support for:

- **Pack Modes & Target Console(s) (`Switch 1`, `Switch 2`, or `Both`):**
  - **All-in-One Combined NSP (`all`):** SP + MP Home Screen titles + shared Horizon 12.0+ LZ4 Assets DLC (`0100B01015001001`) packed into a single `.nsp` for your selected console(s).
  - **Split NSPs (`split`, recommended):** One console-agnostic `OpenBLOPS-Assets.nsp` (`0100B01015001001`, shared by Switch 1 & Switch 2) plus tiny ~42 MiB `OpenBLOPS-NX.nsp` and/or `OpenBLOPS-NX2.nsp` launcher NSPs.
  - **Console Launcher Only (`launchers`):** Packs only the ~42 MiB `OpenBLOPS-NX.nsp` and/or `OpenBLOPS-NX2.nsp` executables (no BO1 game folder needed) for instant engine updates without reinstalling `OpenBLOPS-Assets.nsp`.
  - **Shared Assets Only (`assets`):** Packs only `OpenBLOPS-Assets.nsp` (no NSOs needed; works on both Switch 1 and Switch 2).
- **Packer Options:**
  - **Compress `.kbz` with KBZZ (Zstd):** Enabled by default at level 9 (with content checksum & strict round-trip verification; `nsppack` stores incompressible KBZZ blocks raw inside the DLC NCA to avoid double decompression).
  - **Enable all 4 CPU cores:** Optional `main.npdm` KAC `Cores=0..3` unlock (safe dynamic runtime fallback to `0..2` on kernels that restrict Core 3).
  - **Exclude `mods/`:** Produces a clean unmodified base NSP without any `mods/` content.
  - **Atmosphère NSO Mods:** Verifies exact 20-byte Build ID match and exports a ready-to-copy `atmosphere/` folder for **ZMSaver** (`subsdk1`), **Animated Camos** (`subsdk0` + KBZZ/OPLZ RomFS), or **Both** next to your output NSP.

You can also run the same workflow from PowerShell via `.\tools\nx\pack-nsp.ps1` (including `-CompressOverride` for post-install KBZZ / OPLZ `.lz4` override compression). See [README-SWITCH.md](../README-SWITCH.md) for full CLI examples.

Choose only a mod folder, without the Black Ops folder, to add it to an
existing install: the ZIP or folder then holds just `mods/<folder name>/`.

Hold **R** while opening an installed Switch game to enter the Homebrew Menu in
application mode. Launch **OpenBLOPS-NX** for Campaign or Zombies or
**OpenBLOPS-NX-MP** for Multiplayer.

## Run locally

Install Python, Node.js 22 or newer, and GitHub CLI. Run `gh auth login` with
an account that can read the repository. If the browser converter hasn't
been built yet, activate [Emscripten SDK](https://github.com/emscripten-core/emsdk)
4.0.20 and run `python installer/build.py` from the repository root.

```powershell
python installer/serve.py
```

Open `http://127.0.0.1:8000/` in Chrome or Edge. The launcher downloads
`OpenBLOPS-NX.zip` from the
[latest GitHub release](https://github.com/HDErick/OpenBLOPS-NX/releases/latest)
and checks both NROs before serving the installer. The browser uses that ZIP
automatically.

## GitHub Pages

Configure Pages to use GitHub Actions, then run **Publish Switch installer**.
The workflow builds the converter, validates the latest release ZIP, and serves
it alongside the installer from the same origin. Publishing or editing a stable
release queues a fresh deployment from `main`. Visitors always get both NROs
from the latest release; there is no manual release picker.

After replacing only the ZIP on an existing release, run the workflow manually
to refresh the site's copy.
