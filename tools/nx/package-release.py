"""Create the installer-compatible ZIP from a completed local Switch build."""

import argparse
from pathlib import Path
import subprocess
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[2]
CONSOLES = {
    "switch": ("OpenBLOPS-NX", "NX-build"),
    "switch2": ("OpenBLOPS-NX2", "NX2-build"),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--console", choices=CONSOLES, default="switch")
    parser.add_argument("--build-dir", type=Path,
                        help="directory containing the SP and MP NROs")
    parser.add_argument("--output-dir", type=Path, default=ROOT / "build-nx/releases")
    args = parser.parse_args()

    prefix, build_name = CONSOLES[args.console]
    build = args.build_dir or ROOT / "build-nx" / build_name
    inputs = [build / f"{prefix}.nro", build / f"{prefix}-MP.nro"]
    for path in inputs:
        if not path.is_file():
            parser.error(f"missing build output {path}")

    output = args.output_dir / f"{prefix}.zip"
    args.output_dir.mkdir(parents=True, exist_ok=True)
    # Windows can give temporary directories a private ACL. Stage beside the
    # output so the ZIP inherits the same permissions as other release files.
    with tempfile.NamedTemporaryFile(dir=args.output_dir, prefix=f".{prefix}-", suffix=".zip", delete=False) as scratch:
        staged = Path(scratch.name)
    try:
        with zipfile.ZipFile(staged, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
            for path in inputs:
                archive.write(path, path.name)
        validator = ROOT / "installer/check-release.mjs"
        subprocess.run(["node", str(validator), str(staged), args.console], check=True)
        staged.replace(output)
    finally:
        staged.unlink(missing_ok=True)
    print(output.resolve())


if __name__ == "__main__":
    main()
