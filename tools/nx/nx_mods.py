"""Identify mods in a built NRO or compose compatible OpenBLOPS-NX source trees."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
BASE = "43835a31591db2c87bbf1666daef8bf951cdd862"
FEATURES = {
    "animated-camos": "src/nx/nx_animated_camos.h",
    "zmsaver": "src/game_mp/g_zmsaver_sp.cpp",
}
SOURCE_PREFIXES = ("src/", "cmake/", "tools/")
SOURCE_FILES = {".gitignore", "CMakeLists.txt", "installer/check-release.mjs"}


def inspect_nro(path):
    with path.open("rb") as stream:
        header = stream.read(0x80)
        if len(header) < 0x80 or header[0x10:0x14] != b"NRO0":
            raise ValueError(f"{path} is missing an NRO header")
        image_size, = struct.unpack_from("<I", header, 0x18)
        offset, size = struct.unpack_from("<II", header, 0x28)
        if not 0x80 <= offset < offset + size <= image_size <= path.stat().st_size:
            raise ValueError(f"{path} has an invalid read-only segment")
        stream.seek(offset)
        data = stream.read(size)
    markers = {name: f"T5-NX-MOD/{name}/1".encode("ascii") for name in FEATURES}
    return {
        "file": str(path),
        "build_id": header[0x40:0x54].hex(),
        "mods": [name for name, marker in markers.items() if marker + b"\n" in data or marker + b"\0" in data],
    }


def git(repo, *args, capture=True):
    return subprocess.run(
        ["git", "-C", str(repo), "-c", "core.autocrlf=true", "-c", "core.safecrlf=false", *args],
        check=True, stdout=subprocess.PIPE if capture else None,
    ).stdout


def read_paths(data):
    return {name.decode("utf-8") for name in data.split(b"\0") if name}


def head(repo):
    git(repo, "merge-base", "--is-ancestor", BASE, "HEAD")
    return git(repo, "rev-parse", "HEAD").decode("ascii").strip()


def source_delta(repo):
    paths = read_paths(git(repo, "diff", "--no-renames", "--name-only", "-z", BASE, "--"))
    paths |= read_paths(git(repo, "ls-files", "--others", "--exclude-standard", "-z"))
    return {path for path in paths if path in SOURCE_FILES or path.startswith(SOURCE_PREFIXES)}


def file_bytes(repo, name):
    path = repo / name
    if path.is_symlink() or not path.resolve().is_relative_to(repo):
        raise ValueError(f"source path escapes its checkout: {path}")
    return path.read_bytes() if path.is_file() else None


def normalized(data):
    if data is None or b"\0" in data:
        return data
    return data.replace(b"\r\n", b"\n")


def merge_file(name, base, left, right, scratch):
    if left == right or right == base:
        return left
    if left == base:
        return right
    if any(data is None or b"\0" in data for data in (base, left, right)):
        raise ValueError(name)
    ours, ancestor, theirs = (scratch / key for key in ("current", "base", "source"))
    for path, data in ((ours, left), (ancestor, base), (theirs, right)):
        path.write_bytes(data)
    result = subprocess.run(
        ["git", "merge-file", "--stdout", str(ours), str(ancestor), str(theirs)],
        capture_output=True,
    )
    if result.returncode:
        raise ValueError(name)
    return result.stdout


def compose(stock, sources, output):
    stock = stock.resolve()
    sources = list(dict.fromkeys(path.resolve() for path in sources))
    output = output.resolve()
    if output.exists():
        raise ValueError("choose a new output directory")
    for repo in (stock, *sources):
        if output.is_relative_to(repo) and not output.is_relative_to(repo / "build-nx"):
            raise ValueError("put nested output under the input checkout's build-nx directory")
    revision = head(stock)
    if git(stock, "status", "--porcelain", "-z"):
        raise ValueError("use a clean stock checkout as the merge target")
    features = set()
    all_paths = source_delta(stock)
    for repo in sources:
        head(repo)
        detected = {name for name, path in FEATURES.items() if (repo / path).is_file()}
        if not detected:
            raise ValueError(f"no supported mod source in {repo}")
        features.update(detected)
        all_paths.update(source_delta(repo))

    base_paths = read_paths(git(stock, "ls-tree", "-r", "--name-only", "-z", BASE))
    changes, conflicts = {}, []
    with tempfile.TemporaryDirectory(prefix="nx-compose-") as directory:
        scratch = Path(directory)
        for name in sorted(all_paths):
            base = git(stock, "show", f"{BASE}:{name}") if name in base_paths else None
            existing = file_bytes(stock, name)
            merged = normalized(existing)
            try:
                for repo in sources:
                    merged = merge_file(name, normalized(base), merged, normalized(file_bytes(repo, name)), scratch)
            except ValueError:
                conflicts.append(name)
                continue
            if merged != normalized(existing):
                changes[name] = merged
    if conflicts:
        raise ValueError("source merge conflicts:\n  " + "\n  ".join(conflicts))
    if not changes:
        raise ValueError("the selected source adds no changes")

    subprocess.run(["git", "clone", "--quiet", "--no-hardlinks", "--no-checkout", str(stock), str(output)], check=True)
    git(output, "checkout", "--quiet", "--detach", revision)
    git(output, "remote", "remove", "origin")
    for name, data in changes.items():
        path = output / name
        if data is None:
            path.unlink()
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
    return {"output": str(output), "stock": revision, "mods": sorted(features), "files": len(changes)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    inspect = actions.add_parser("inspect", help="show build IDs and embedded mod markers")
    inspect.add_argument("nro", type=Path, nargs="+")
    merge = actions.add_parser("compose", help="assemble mod sources into a new build checkout")
    merge.add_argument("--stock", type=Path, required=True)
    merge.add_argument("--with-source", type=Path, action="append", default=[], help="add another mod's source checkout")
    merge.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        report = [inspect_nro(path) for path in args.nro] if args.action == "inspect" else compose(
            args.stock, [ROOT, *args.with_source], args.output)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
