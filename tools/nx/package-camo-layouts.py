"""Build each Animated Camos layout with the selected console's executables."""

import argparse
from copy import copy
from hashlib import file_digest
from pathlib import Path
import shutil
from tempfile import NamedTemporaryFile
from zipfile import ZIP_DEFLATED, ZipFile

from nx_mods import inspect_nro


ROOT = Path(__file__).resolve().parents[2]
LAYOUTS = ("With-Misty-Normal", "With-Misty-Goth", "Without-Misty")
SOURCE_INSTALL = "switch/OpenBLOPS-NX/"
SOURCE_NROS = {SOURCE_INSTALL + name for name in ("OpenBLOPS-NX.nro", "OpenBLOPS-NX-MP.nro")}
MOON_INSTRUCTIONS = "optional/Moon-spawn-fix/README.txt"


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def stage_file(directory, suffix):
    with NamedTemporaryFile(dir=directory, prefix=".animated-camos-", suffix=suffix, delete=False) as stream:
        return Path(stream.name)


def write_layout(source, output, install, executables):
    with ZipFile(source) as existing, ZipFile(output, "w", compression=ZIP_DEFLATED, compresslevel=6) as release:
        members = existing.infolist()
        if len({info.filename for info in members}) != len(members):
            raise ValueError(f"{source.name} contains duplicate entries")
        expected = {}
        for info in members:
            if info.filename in SOURCE_NROS:
                continue
            destination = copy(info)
            if info.filename.startswith(SOURCE_INSTALL):
                destination.filename = install + info.filename.removeprefix(SOURCE_INSTALL)
            if destination.filename in expected or destination.filename in executables:
                raise ValueError(f"{source.name} has overlapping install paths")
            if info.filename == MOON_INSTRUCTIONS and install != SOURCE_INSTALL:
                instructions = existing.read(info).replace(SOURCE_INSTALL.encode("ascii"), install.encode("ascii"))
                release.writestr(destination, instructions)
                expected[destination.filename] = (destination.CRC, len(instructions))
                continue
            with existing.open(info) as incoming, release.open(destination, "w", force_zip64=info.file_size >= (1 << 31)) as outgoing:
                shutil.copyfileobj(incoming, outgoing, length=1024 * 1024)
            expected[destination.filename] = (info.CRC, info.file_size)
        for name, path in executables.items():
            release.write(path, name)

    with ZipFile(output) as release:
        actual = {info.filename: (info.CRC, info.file_size) for info in release.infolist()
                  if info.filename not in executables}
        if actual != expected or release.testzip() is not None:
            raise ValueError(f"asset verification failed for {source.name}")
        for name, path in executables.items():
            with release.open(name) as stream:
                if file_digest(stream, "sha256").hexdigest() != digest(path):
                    raise ValueError(f"executable verification failed for {source.name}")
    return len(expected)


def publish(staged):
    backups = {}
    published = []
    try:
        for final, scratch in staged.items():
            if final.exists():
                saved = stage_file(final.parent, ".backup")
                try:
                    final.replace(saved)
                except OSError:
                    saved.unlink()
                    raise
                backups[final] = saved
            scratch.replace(final)
            published.append(final)
    except BaseException:
        for final in published:
            if final not in backups:
                final.unlink()
        for final, saved in backups.items():
            saved.replace(final)
        raise
    for saved in backups.values():
        saved.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--console", choices=("switch", "switch2"), default="switch")
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--source-dir", type=Path, default=ROOT.parent)
    parser.add_argument("--output-dir", type=Path)
    args = parser.parse_args()
    switch2 = args.console == "switch2"
    console = "NX2" if switch2 else "NX"
    prefix = f"OpenBLOPS-{console}"
    install = f"switch/{prefix}/"
    build = args.build_dir or ROOT / f"build-nx/{console}-build"
    output_dir = args.output_dir or (ROOT.parent / "switch2" if switch2 else ROOT.parent)
    executables = {install + name: build / name for name in (f"{prefix}.nro", f"{prefix}-MP.nro")}
    for path in executables.values():
        if inspect_nro(path)["mods"] != ["animated-camos"]:
            parser.error(f"use an Animated Camos standalone build for {path.name}")

    output_dir.mkdir(parents=True, exist_ok=True)
    staged, checksums = {}, []
    try:
        for layout in LAYOUTS:
            filename = f"T5-AC-{console}-{layout}.zip"
            final = output_dir / filename
            scratch = stage_file(output_dir, ".zip")
            staged[final] = scratch
            count = write_layout(args.source_dir / f"T5-AC-NX-{layout}.zip", scratch, install, executables)
            checksums.append(f"{digest(scratch)}  {filename}\n")
            print(f"{filename} verified with {count} asset and instruction files", flush=True)
        sums = stage_file(output_dir, ".txt")
        staged[output_dir / "SHA256SUMS.txt"] = sums
        sums.write_text("".join(checksums), encoding="ascii", newline="\n")
        publish(staged)
    finally:
        for scratch in staged.values():
            scratch.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
