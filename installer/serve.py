"""Download the latest Switch release and serve the installer on loopback (with local /api/pack-nsp bridge)."""

import argparse
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


INSTALLER = Path(__file__).resolve().parent
REPO_ROOT = INSTALLER.parent
PACK_NSP_SCRIPT = REPO_ROOT / "tools" / "nx" / "pack-nsp.py"
REPOSITORY = "HDErick/OpenBLOPS-NX"
# The Switch release is required; the Switch 2 one is served when the release has it.
ARCHIVES = (("OpenBLOPS-NX.zip", True), ("OpenBLOPS-NX2.zip", False))


def refresh_release():
    release_dir = INSTALLER / "release"
    release_dir.mkdir(exist_ok=True)
    for name, required in ARCHIVES:
        with TemporaryDirectory(dir=release_dir) as temporary:
            downloaded = subprocess.run(
                ["gh", "release", "download", "--repo", REPOSITORY,
                 "--pattern", name, "--dir", temporary],
                check=required,
            ).returncode == 0
            if not downloaded:
                (release_dir / name).unlink(missing_ok=True)
                print(f"The latest release has no {name}.", flush=True)
                continue
            archive = Path(temporary) / name
            subprocess.run(
                ["node", str(INSTALLER / "check-release.mjs"), str(archive)],
                check=True,
            )
            archive.replace(release_dir / name)


class InstallerHandler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(INSTALLER), **kwargs)

    def _send_json(self, code: int, payload: dict) -> None:
        raw = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        if self.path.split("?", 1)[0] == "/api/pack-nsp":
            default_keys = Path.home() / ".switch" / "prod.keys"
            if not default_keys.is_file():
                appdata = os.environ.get("APPDATA", "")
                alt_keys = Path(appdata) / "eden" / "keys" / "prod.keys" if appdata else None
                default_keys = alt_keys if (alt_keys and alt_keys.is_file()) else Path("")
            sw1_ok = (REPO_ROOT / "build-nx" / "NX-build" / "OpenBLOPS-NX.nso").is_file() and (
                REPO_ROOT / "build-nx" / "NX-build" / "OpenBLOPS-NX-MP.nso"
            ).is_file()
            sw2_ok = (REPO_ROOT / "build-nx" / "NX2-build" / "OpenBLOPS-NX2.nso").is_file() and (
                REPO_ROOT / "build-nx" / "NX2-build" / "OpenBLOPS-NX2-MP.nso"
            ).is_file()
            self._send_json(200, {
                "ok": True,
                "available": PACK_NSP_SCRIPT.is_file(),
                "platforms": ["switch1", "switch2", "both"],
                "defaultOutDir": str(REPO_ROOT / "build-nx" / "out"),
                "defaultKeysPath": str(default_keys) if str(default_keys) else "",
                "builtNso": {"switch1": sw1_ok, "switch2": sw2_ok},
            })
            return
        super().do_GET()

    def do_POST(self):
        if self.path.split("?", 1)[0] != "/api/pack-nsp":
            self._send_json(404, {"ok": False, "error": "Not found"})
            return
        if not PACK_NSP_SCRIPT.is_file():
            self._send_json(500, {"ok": False, "error": "tools/nx/pack-nsp.py not found"})
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            body = json.loads(self.rfile.read(length).decode("utf-8"))
        except Exception as exc:
            self._send_json(400, {"ok": False, "error": f"Invalid JSON request: {exc}"})
            return

        platform = body.get("platform", "switch1")
        if platform not in ("switch1", "switch2", "both"):
            self._send_json(400, {"ok": False, "error": "platform must be 'switch1', 'switch2', or 'both'"})
            return
        pack_mode = str(body.get("packMode", "all")).lower()
        if pack_mode not in ("all", "split", "launchers", "assets"):
            self._send_json(400, {"ok": False, "error": "packMode must be all, split, launchers, or assets"})
            return
        game_dir_str = str(body.get("gameDir", "")).strip()
        game_dir = Path(game_dir_str) if game_dir_str else None
        out_path = Path(str(body.get("outPath", "")).strip())
        keys_path = Path(str(body.get("keysPath", "")).strip())

        if pack_mode != "launchers":
            if game_dir is None or not game_dir.is_dir() or not (game_dir / "localization.txt").is_file():
                self._send_json(400, {"ok": False, "error": f"Invalid BO1 gameDir: {game_dir}"})
                return
        if not keys_path.is_file():
            self._send_json(400, {"ok": False, "error": f"prod.keys not found: {keys_path}"})
            return
        if not str(out_path):
            self._send_json(400, {"ok": False, "error": "Missing outPath"})
            return

        cmd = [
            sys.executable, str(PACK_NSP_SCRIPT),
            "--platform", platform,
            "--pack-mode", pack_mode,
            "--out", str(out_path),
            "--keys", str(keys_path),
        ]
        if game_dir is not None:
            cmd.extend(["--game-dir", str(game_dir)])
        if body.get("kbzz") is False:
            cmd.append("--no-kbzz")
        else:
            try:
                kbz_lvl = int(body.get("kbzZstdLevel", 9))
            except (TypeError, ValueError):
                kbz_lvl = 9
            kbz_lvl = max(1, min(19, kbz_lvl))
            cmd.extend(["--kbz-zstd-level", str(kbz_lvl)])
        if bool(body.get("allCores")):
            cmd.append("--all-cores")
        if bool(body.get("noMods")):
            cmd.append("--no-mods")
        with_subsdks = str(body.get("withSubsdks", "none"))
        if with_subsdks in ("zmsaver", "animated-camos", "both"):
            cmd.extend(["--with-subsdks", with_subsdks])
        res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        if res.returncode != 0:
            tail = "\n".join((res.stdout or "").splitlines()[-20:])
            self._send_json(500, {"ok": False, "error": tail or f"pack-nsp.py exited {res.returncode}"})
            return

        outputs = []
        for line in (res.stdout or "").splitlines():
            if line.startswith("[pack-nsp] DONE: "):
                rest = line[len("[pack-nsp] DONE: "):]
                p_str = rest.rsplit(" (", 1)[0].strip()
                sz_str = rest.rsplit(" (", 1)[1].rstrip(")") if " (" in rest else ""
                p_obj = Path(p_str)
                outputs.append({"name": p_obj.name, "path": str(p_obj), "size": sz_str})
        if outputs:
            first = Path(outputs[0]["path"])
            size_gib = round(first.stat().st_size / (1024**3), 2) if first.is_file() else 0.0
            self._send_json(200, {"ok": True, "outPath": str(first), "sizeGib": size_gib, "outputs": outputs})
            return
        if pack_mode == "launchers":
            fallback_name = "OpenBLOPS-NX2.nsp" if platform == "switch2" else "OpenBLOPS-NX.nsp"
        elif pack_mode == "assets":
            fallback_name = "OpenBLOPS-Assets.nsp"
        else:
            suffix = "Base-Clean-LZ4.nsp" if bool(body.get("noMods")) else "Complete-LZ4.nsp"
            fallback_name = f"OpenBLOPS-NX2-{suffix}" if platform == "switch2" else f"OpenBLOPS-NX-{suffix}"
        final_out = out_path if out_path.is_file() else (out_path / fallback_name)
        size_gib = round(final_out.stat().st_size / (1024**3), 2) if final_out.is_file() else 0.0
        self._send_json(200, {"ok": True, "outPath": str(final_out), "sizeGib": size_gib, "outputs": outputs})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--skip-refresh", action="store_true", help="Skip GitHub release download (useful for local NSP bridge / smoke testing)")
    args = parser.parse_args()

    if not args.skip_refresh and not all((INSTALLER / "generated" / name).is_file()
                                         for name in ("convert.mjs", "convert.wasm")):
        parser.exit(1, "Build the converter first with python installer/build.py in an active emsdk shell.\n")

    with ThreadingHTTPServer(("127.0.0.1", args.port), InstallerHandler) as server:
        if not args.skip_refresh:
            print("Downloading and validating the latest Switch release...", flush=True)
            refresh_release()
        print(f"Open http://127.0.0.1:{server.server_port}/ in Chrome or Edge.", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"Could not start the installer: {error}")
