"""Build and run ZMSaver's portable checkpoint and admission test."""

import argparse
from collections import defaultdict
import os
from pathlib import Path
import subprocess
import tempfile


def summarize_log(path):
    checks = ("player", "loadout", "wave", "blockers_zones_windows")
    counters = ("threads", "timer_buckets", "pause_owners")
    components = ("player_motion", "motion", "pursuit", "follow", "path", "facing", "appearance", "damaged",
                  "aim", "sprint", "repair_reward", "bolt", "sprint_action",
                  "recoil", "weapon_recovery", "raise_history", "reload", "dual_fire")
    groups = defaultdict(list)
    pending = None
    failed = False
    for line_number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        if "ZMSAVER_READBACK " in line:
            _, _, record = line.partition("ZMSAVER_READBACK ")
            pending = dict(field.split("=", 1) for field in record.split() if "=" in field)
        elif "ZMSAVER_RELEASE " in line and pending is not None:
            _, _, record = line.partition("ZMSAVER_RELEASE ")
            release = dict(field.split("=", 1) for field in record.split() if "=" in field)
            needed = ("round", "slot", "generation", *counters)
            if not all(name in release for name in needed) or pending.get("round") != release["round"]:
                pending = None
                continue
            if not all(name in pending for name in ("map", *checks, "actors_matched", "actors_expected", "live_actors", "entities")):
                pending = None
                continue
            matched = all(pending[name] == "1" for name in checks) and (
                pending["actors_matched"] == pending["actors_expected"] == pending["live_actors"])
            component_counts = []
            try:
                counts = (int(pending["entities"]), *(int(release[name]) for name in counters))
                for name in components:
                    got, want = f"{name}_matched", f"{name}_expected"
                    if got in pending or want in pending:
                        actual, expected = int(pending[got]), int(pending[want])
                        matched &= 0 <= actual == expected
                        component_counts.append(f"{name}={actual}/{expected}")
            except (KeyError, ValueError):
                print(f"Unreadable ZMSaver counts on line {line_number} of {path}")
                failed = True
                pending = None
                continue
            failed |= not matched
            key = (pending["map"], release["round"], release["slot"], release["generation"])
            groups[key].append((matched, counts, component_counts))
            pending = None

    for (game_map, round_number, slot, generation), samples in groups.items():
        print(f"{game_map} round {round_number} slot {slot} generation {generation}")
        for attempt, (matched, counts, component_counts) in enumerate(samples, 1):
            status = "match" if matched else "mismatch"
            details = [f"{name}={value}" for name, value in zip(("entities", *counters), counts)]
            print(f"  {attempt}. {status}, " + ", ".join([*details, *component_counts]))
        if len(samples) > 1:
            delta = [last - first for first, last in zip(samples[0][1], samples[-1][1])]
            print("  Last minus first " + ", ".join(
                f"{name}={value:+d}" for name, value in zip(("entities", *counters), delta)))
    if not groups:
        print("No paired ZMSAVER_READBACK and ZMSAVER_RELEASE lines found.")
    return 1 if failed or not groups else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--log", type=Path, help="summarize the guided Switch readback and resource counts")
    args = parser.parse_args()
    if args.log is not None:
        return summarize_log(args.log)
    root = Path(__file__).resolve().parents[3]
    source = root / "src"
    engine_source = root.parent / "src"
    output = root / "build-nx" / "zmsaver-tests"
    output.mkdir(parents=True, exist_ok=True)
    executable = output / "capture.exe"
    ckpt_archive = source / "game_mp" / "checkpoint_archive.cpp"
    if not ckpt_archive.exists():
        ckpt_archive = engine_source / "game_mp" / "checkpoint_archive.cpp"
    sources = [
        str(Path(__file__).with_name("zmsaver-capture.cpp")),
        str(source / "game_mp" / "zmsaver_capture.cpp"),
        str(ckpt_archive),
    ]
    if Path(args.compiler).stem.casefold() == "cl":
        command = [args.compiler, "/nologo", "/std:c++20", "/EHsc",
                   "/I" + str(source), "/I" + str(engine_source), "/I" + str(engine_source / "game_mp"),
                   *sources, "/Fe:" + str(executable)]
    else:
        command = [args.compiler, "-std=c++20", "-O2", "-pthread",
                   "-I" + str(source), "-I" + str(engine_source), "-I" + str(engine_source / "game_mp"),
                   *sources, "-o", str(executable)]
    subprocess.run(command, cwd=output, check=True)
    with tempfile.TemporaryDirectory(dir=output) as scratch:
        subprocess.run([str(executable), scratch], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
