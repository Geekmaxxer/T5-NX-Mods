#!/usr/bin/env python3
"""Synchronize build-nx/READY-TO-INSTALL/ with strictly Build-ID-matched artifacts.

Reads authoritative 20-byte GNU Build IDs directly from built SP/MP NSOs,
verifies embedded Program NCA Build IDs inside launcher NSPs (via nsppack
verify), verifies T5NXMOD1 target Build IDs inside Atmosphere subsdk0/subsdk1
NSOs, and verifies SHA-256 parity of launchers/subsdks inside release ZIPs.

Any stale or mismatched launcher NSP, subsdk bundle, or release ZIP is
deliberately omitted from READY-TO-INSTALL/ (and flagged in BUILD-MANIFEST.txt
and stderr, failing with non-zero exit when --strict is passed) so a mismatched
set can never silently sit in READY-TO-INSTALL/.

Uses NTFS/POSIX hardlinks (falling back to copy only across filesystems) so
READY-TO-INSTALL/ consumes 0 extra bytes of storage.
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path


def read_nso_build_id(nso_path: Path) -> str | None:
    if not nso_path.is_file():
        return None
    with nso_path.open("rb") as f:
        hdr = f.read(0x54)
    if len(hdr) < 0x54 or hdr[:4] != b"NSO0":
        return None
    bid = hdr[0x40:0x54]
    return bid.hex() if any(bid) else None


def read_subsdk_header(nso_path: Path) -> tuple[str, int, str] | None:
    """Return (mod_name, target_mode, target_build_id_hex) from T5NXMOD1 at +0x40."""
    if not nso_path.is_file():
        return None
    data = nso_path.read_bytes()
    if len(data) < 0x64 or data[:4] != b"NSO0":
        return None
    flags = struct.unpack_from("<I", data, 0x0C)[0]
    text_file_off = struct.unpack_from("<I", data, 0x10)[0]
    text_comp_sz = struct.unpack_from("<I", data, 0x60)[0]
    raw_text = data[text_file_off:text_file_off + text_comp_sz]
    if flags & 1:
        # Pure-Python LZ4 block decoder (stop once first 0x100 bytes are decoded)
        out = bytearray()
        i = 0
        n = len(raw_text)
        while i < n and len(out) < 0x100:
            tok = raw_text[i]
            i += 1
            lit_len = tok >> 4
            if lit_len == 15:
                while i < n:
                    b = raw_text[i]
                    i += 1
                    lit_len += b
                    if b != 255:
                        break
            out.extend(raw_text[i:i + lit_len])
            i += lit_len
            if i >= n or len(out) >= 0x100:
                break
            if i + 2 > n:
                break
            off = raw_text[i] | (raw_text[i + 1] << 8)
            i += 2
            if off == 0 or off > len(out):
                return None
            match_len = (tok & 0x0F) + 4
            if (tok & 0x0F) == 15:
                while i < n:
                    b = raw_text[i]
                    i += 1
                    match_len += b
                    if b != 255:
                        break
            for _ in range(match_len):
                out.append(out[-off])
                if len(out) >= 0x100:
                    break
        hdr_buf = bytes(out)
    else:
        hdr_buf = raw_text[:0x100]
    if len(hdr_buf) < 0x84 or hdr_buf[0x40:0x48] != b"T5NXMOD1":
        return None
    _, mode = struct.unpack_from("<II", hdr_buf, 0x48)
    bid = hdr_buf[0x50:0x64].hex()
    name = hdr_buf[0x64:0x84].split(b"\x00", 1)[0].decode("ascii", "replace")
    return name, mode, bid


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(4 * 1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def sha256_zip_member(zf: zipfile.ZipFile, member: str) -> str | None:
    try:
        with zf.open(member, "r") as f:
            h = hashlib.sha256()
            while chunk := f.read(4 * 1024 * 1024):
                h.update(chunk)
            return h.hexdigest()
    except KeyError:
        return None


def resolve_keys(explicit: Path | None) -> Path | None:
    candidates: list[Path] = []
    if explicit is not None:
        candidates.append(explicit)
    env_k = os.environ.get("SWITCH_PROD_KEYS")
    if env_k:
        candidates.append(Path(env_k))
    home = Path.home()
    candidates.append(home / ".switch" / "prod.keys")
    appdata = os.environ.get("APPDATA")
    if appdata:
        candidates.append(Path(appdata) / "eden" / "keys" / "prod.keys")
    candidates.append(home / "Application Data" / "eden" / "keys" / "prod.keys")
    for c in candidates:
        if c.is_file():
            return c
    return None


def inspect_launcher_nsp_bids(nsppack: Path, keys: Path | None, nsp_path: Path) -> dict[str, str] | None:
    """Return {tid_lower: build_id_hex} for Program NCAs in a launcher NSP via nsppack verify."""
    if not nsp_path.is_file() or not nsppack.is_file() or keys is None or not keys.is_file():
        return None
    res = subprocess.run(
        [str(nsppack), "verify", "--keys", str(keys), "--nsp", str(nsp_path)],
        capture_output=True,
        text=True,
    )
    if res.returncode != 0:
        return {}
    bids: dict[str, str] = {}
    for line in res.stdout.splitlines():
        m = re.search(r"\[Program\]\s+TID=([0-9a-fA-F]{16})\s+main\s+BuildID=([0-9a-fA-F]{40})", line)
        if m:
            bids[m.group(1).lower()] = m.group(2).lower()
    return bids


def link_or_copy(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--keys", type=Path, default=None, help="Path to Switch prod.keys for verifying launcher NSP Build IDs")
    parser.add_argument("--strict", action="store_true", help="Exit non-zero if any launcher NSP, subsdk, or release ZIP is stale or mismatched")
    args = parser.parse_args()

    repo = args.repo.resolve()
    build_nx = repo / "build-nx"
    out = build_nx / "out"
    ready = build_nx / "READY-TO-INSTALL"
    nsppack = repo / "tools" / "nx" / "nsppack" / ("nsppack.exe" if os.name == "nt" else "nsppack")
    keys = resolve_keys(args.keys)

    # 1. Authoritative NSO Build IDs
    nx1_sp_nso = build_nx / "NX-build" / "OpenBLOPS-NX.nso"
    nx1_mp_nso = build_nx / "NX-build" / "OpenBLOPS-NX-MP.nso"
    nx2_sp_nso = build_nx / "NX2-build" / "OpenBLOPS-NX2.nso"
    nx2_mp_nso = build_nx / "NX2-build" / "OpenBLOPS-NX2-MP.nso"

    nx1_sp_bid = read_nso_build_id(nx1_sp_nso)
    nx1_mp_bid = read_nso_build_id(nx1_mp_nso)
    nx2_sp_bid = read_nso_build_id(nx2_sp_nso)
    nx2_mp_bid = read_nso_build_id(nx2_mp_nso)

    issues: list[str] = []

    def check_launcher(label: str, nsp: Path, sp_nso: Path, mp_nso: Path,
                       sp_tid: str, mp_tid: str, sp_bid: str | None, mp_bid: str | None) -> tuple[bool, str]:
        if not nsp.is_file():
            return False, f"{nsp.name} not built"
        if not sp_bid or not mp_bid:
            return False, f"{label} NSOs missing"
        inspected = inspect_launcher_nsp_bids(nsppack, keys, nsp)
        if inspected is not None:
            got_sp = inspected.get(sp_tid)
            got_mp = inspected.get(mp_tid)
            if got_sp == sp_bid and got_mp == mp_bid:
                return True, f"MATCH: OK (nsppack verified SP={sp_bid[:8]} MP={mp_bid[:8]})"
            msg = f"{nsp.name} Build ID mismatch: NSP has SP={got_sp} MP={got_mp}, current NSOs are SP={sp_bid} MP={mp_bid}"
            issues.append(msg)
            return False, f"STALE / OMITTED ({msg})"
        # Fallback if prod.keys unavailable
        if nsp.stat().st_mtime >= max(sp_nso.stat().st_mtime, mp_nso.stat().st_mtime) - 1.0:
            return True, f"MATCH: OK (timestamp >= NSO; pass --keys for full NCA check)"
        msg = f"{nsp.name} is older than built NSOs (repack needed)"
        issues.append(msg)
        return False, f"STALE / OMITTED ({msg})"

    nx1_nsp = out / "OpenBLOPS-NX.nsp"
    nx2_nsp = out / "OpenBLOPS-NX2.nsp"
    nx1_ok, nx1_status = check_launcher("Switch 1", nx1_nsp, nx1_sp_nso, nx1_mp_nso,
                                        "0100b01015000000", "0100b01015002000", nx1_sp_bid, nx1_mp_bid)
    nx2_ok, nx2_status = check_launcher("Switch 2", nx2_nsp, nx2_sp_nso, nx2_mp_nso,
                                        "0100b01025000000", "0100b01025002000", nx2_sp_bid, nx2_mp_bid)

    # 2. Switch 1 subsdks
    ac_sp = out / "AnimatedCamos-Atmosphere" / "atmosphere" / "contents" / "0100B01015000000" / "exefs" / "subsdk0"
    ac_mp = out / "AnimatedCamos-Atmosphere" / "atmosphere" / "contents" / "0100B01015002000" / "exefs" / "subsdk0"
    zms_sp = out / "ZMSaver-Atmosphere" / "atmosphere" / "contents" / "0100B01015000000" / "exefs" / "subsdk1"

    subsdk_checks = [
        ("AnimatedCamos SP (0100B01015000000/exefs/subsdk0)", ac_sp, 1, nx1_sp_bid),
        ("ZMSaver SP       (0100B01015000000/exefs/subsdk1)", zms_sp, 1, nx1_sp_bid),
        ("AnimatedCamos MP (0100B01015002000/exefs/subsdk0)", ac_mp, 2, nx1_mp_bid),
    ]
    subsdks_ok = bool(nx1_ok)
    subsdk_lines: list[str] = []
    for lbl, path, exp_mode, exp_bid in subsdk_checks:
        hdr = read_subsdk_header(path)
        if hdr is None:
            subsdks_ok = False
            msg = f"{lbl}: MISSING or invalid NSO"
            issues.append(msg)
            subsdk_lines.append(f"  {lbl}: MISSING")
            continue
        mname, mode, bid = hdr
        if mode == exp_mode and exp_bid and bid == exp_bid and nx1_ok:
            subsdk_lines.append(f"  {lbl}: TARGETS {bid} -> MATCH: OK")
        else:
            subsdks_ok = False
            msg = f"{lbl} ('{mname}') targets {bid} (mode={mode}), expected {exp_bid} (mode={exp_mode}, nx1_ok={nx1_ok})"
            issues.append(msg)
            subsdk_lines.append(f"  {lbl}: MISMATCH (targets {bid}, expected {exp_bid})")

    # 3. Release ZIP parity checks (only reads the small launcher/subsdk entries inside ZIPs)
    combined_zip = out / "[NX1 & 2] OpenBlops-NX.zip"
    combined_zip_ok = False
    combined_zip_status = "not present"
    if combined_zip.is_file():
        if nx1_ok and nx2_ok:
            with zipfile.ZipFile(combined_zip, "r") as zf:
                h_z1 = sha256_zip_member(zf, "OpenBLOPS-NX.nsp")
                h_z2 = sha256_zip_member(zf, "OpenBLOPS-NX2.nsp")
            h_f1 = sha256_file(nx1_nsp)
            h_f2 = sha256_file(nx2_nsp)
            if h_z1 == h_f1 and h_z2 == h_f2:
                combined_zip_ok = True
                combined_zip_status = "MATCH: OK (both launcher NSPs SHA-256 identical)"
            else:
                msg = f"[NX1 & 2] OpenBlops-NX.zip contains stale launcher NSP(s) (nx1_match={h_z1 == h_f1}, nx2_match={h_z2 == h_f2})"
                issues.append(msg)
                combined_zip_status = f"STALE / OMITTED ({msg})"
        else:
            combined_zip_status = "OMITTED (launcher NSPs not both verified)"

    mods_zip = out / "OpenBLOPS-NX-Mods (NSO).zip"
    mods_zip_ok = False
    mods_zip_status = "not present"
    if mods_zip.is_file():
        if subsdks_ok and nx1_sp_bid and nx1_mp_bid:
            with zipfile.ZipFile(mods_zip, "r") as zf:
                checks = [
                    ("AnimatedCamos/required/atmosphere/contents/0100B01015000000/exefs/subsdk0", ac_sp),
                    ("AnimatedCamos/required/atmosphere/contents/0100B01015002000/exefs/subsdk0", ac_mp),
                    ("ZMSaver/atmosphere/contents/0100B01015000000/exefs/subsdk1", zms_sp),
                ]
                all_match = all(sha256_zip_member(zf, zname) == sha256_file(p) for zname, p in checks)
                readme_ok = False
                try:
                    readme_txt = zf.read("README.md").decode("utf-8", "ignore")
                    readme_ok = (nx1_sp_bid in readme_txt) and (nx1_mp_bid in readme_txt)
                except KeyError:
                    readme_ok = False
            if all_match and readme_ok:
                mods_zip_ok = True
                mods_zip_status = "MATCH: OK (all 3 subsdks SHA-256 identical & README Build IDs match)"
            else:
                msg = f"OpenBLOPS-NX-Mods (NSO).zip contains stale subsdk(s) or README (subsdks={all_match}, readme={readme_ok})"
                issues.append(msg)
                mods_zip_status = f"STALE / OMITTED ({msg})"
        else:
            mods_zip_status = "OMITTED (subsdks not verified)"

    # 4. Rebuild READY-TO-INSTALL/ cleanly (only verified matching files)
    if ready.exists():
        shutil.rmtree(ready)
    ready.mkdir(parents=True, exist_ok=True)

    d_assets = ready / "1-Assets-Shared (Install Once - Works With Any Build)"
    assets_clean = out / "OpenBLOPS-Assets.nsp"
    assets_personal = out / "OpenBLOPS-NX-Complete-LZ4.nsp"
    if assets_clean.is_file():
        link_or_copy(assets_clean, d_assets / "OpenBLOPS-Assets.nsp")
    if assets_personal.is_file():
        link_or_copy(assets_personal, d_assets / "OpenBLOPS-Assets-Personal-Steam-ACv3-13Mods.nsp")

    nx1_tag = f"SP-{(nx1_sp_bid or 'missing')[:8]} MP-{(nx1_mp_bid or 'missing')[:8]}"
    nx2_tag = f"SP-{(nx2_sp_bid or 'missing')[:8]} MP-{(nx2_mp_bid or 'missing')[:8]}"

    if nx1_ok:
        d_nx1 = ready / f"2-Switch1-Launchers [{nx1_tag}]"
        link_or_copy(nx1_nsp, d_nx1 / "OpenBLOPS-NX.nsp")
    if nx2_ok:
        d_nx2 = ready / f"3-Switch2-Launchers [{nx2_tag}]"
        link_or_copy(nx2_nsp, d_nx2 / "OpenBLOPS-NX2.nsp")
    if subsdks_ok:
        d_mods = ready / f"4-Switch1-NSO-Mods [Matches {nx1_tag}]"
        if mods_zip_ok:
            link_or_copy(mods_zip, d_mods / "OpenBLOPS-NX-Mods (NSO).zip")
        link_or_copy(ac_sp, d_mods / "subsdk-only" / "atmosphere" / "contents" / "0100B01015000000" / "exefs" / "subsdk0")
        link_or_copy(zms_sp, d_mods / "subsdk-only" / "atmosphere" / "contents" / "0100B01015000000" / "exefs" / "subsdk1")
        link_or_copy(ac_mp, d_mods / "subsdk-only" / "atmosphere" / "contents" / "0100B01015002000" / "exefs" / "subsdk0")
    if combined_zip_ok or mods_zip_ok:
        d_zips = ready / "5-Release-ZIPs"
        if combined_zip_ok:
            link_or_copy(combined_zip, d_zips / "[NX1 & 2] OpenBlops-NX.zip")
        if mods_zip_ok:
            link_or_copy(mods_zip, d_zips / "OpenBLOPS-NX-Mods (NSO).zip")

    overall = "ALL MATCHING & VERIFIED" if not issues else f"WARNING: {len(issues)} STALE/MISMATCHED ITEM(S) OMITTED"
    issue_block = ""
    if issues:
        issue_block = "\nStale / Omitted Items (Rebuild to Restore)\n------------------------------------------\n" + "\n".join(f"  - {x}" for x in issues) + "\n"

    manifest = f"""OpenBLOPS-NX Build & Parity Manifest
====================================

STATUS: {overall} (0 extra disk bytes via NTFS hardlinks to build-nx/out/)
{issue_block}
Current Build IDs
-----------------
Switch 1 (OpenBLOPS-NX.nsp): {nx1_status}
  SP & Zombies (0100B01015000000): {nx1_sp_bid or 'MISSING'}
  Multiplayer  (0100B01015002000): {nx1_mp_bid or 'MISSING'}

Switch 2 (OpenBLOPS-NX2.nsp): {nx2_status}
  SP & Zombies (0100B01025000000): {nx2_sp_bid or 'MISSING'}
  Multiplayer  (0100B01025002000): {nx2_mp_bid or 'MISSING'}

Switch 1 NSO Engine Mods (subsdk0 / subsdk1)
--------------------------------------------
{chr(10).join(subsdk_lines)}

Release ZIP Parity
------------------
  [NX1 & 2] OpenBlops-NX.zip  : {combined_zip_status}
  OpenBLOPS-NX-Mods (NSO).zip : {mods_zip_status}

Folder Guide (READY-TO-INSTALL)
-------------------------------
1-Assets-Shared (Install Once - Works With Any Build)
  - OpenBLOPS-Assets.nsp                            : Clean stock game assets DLC (10.33 GiB, distributable). Never needs reinstalling on engine updates.
  - OpenBLOPS-Assets-Personal-Steam-ACv3-13Mods.nsp : Personal Steam DLC (20.62 GiB) — contains edited iw_42.iwd, Animated Camos v3 baked in, and all 13 PC mods.

2-Switch1-Launchers [{nx1_tag}]
  - OpenBLOPS-NX.nsp                  : ~42 MiB Switch 1 SP + MP Home Screen launchers.

3-Switch2-Launchers [{nx2_tag}]
  - OpenBLOPS-NX2.nsp                 : ~42 MiB Switch 2 SP + MP Home Screen launchers.

4-Switch1-NSO-Mods [Matches {nx1_tag}]
  - OpenBLOPS-NX-Mods (NSO).zip       : Full archive (AnimatedCamos + ZMSaver + 13 mods).
  - subsdk-only/atmosphere/...        : JUST the 3 tiny subsdk0/subsdk1 files for fast updates when RomFS assets are already on SD!

5-Release-ZIPs
  - [NX1 & 2] OpenBlops-NX.zip        : Combined release ZIP (Assets + NX1 + NX2).
  - OpenBLOPS-NX-Mods (NSO).zip       : Mods release ZIP.

Rules to Never Mismatch Again
-----------------------------
1. OpenBLOPS-Assets.nsp is permanent: install it ONCE and never reinstall it for code/UI updates.
2. OpenBLOPS-NX.nsp and subsdk0/subsdk1 are a MATCHED PAIR: whenever you update OpenBLOPS-NX.nsp,
   copy subsdk-only/atmosphere/ to sdmc:/ at the same time (and vice versa). Always check the
   [SP-xxxxxxxx MP-xxxxxxxx] tag in both folder names matches!
3. Animated Camos RomFS assets (~1 GB of .kbz + iw_animatedcamos.iwd.lz4) do NOT change on engine
   updates — only subsdk0/subsdk1 (~1.6 MB total) need replacing when updating the launcher NSP!
"""

    (ready / "BUILD-MANIFEST.txt").write_text(manifest, encoding="utf-8")
    if out.is_dir():
        (out / "BUILD-MANIFEST.txt").write_text(manifest, encoding="utf-8")

    print(f"[sync-ready] {overall}", flush=True)
    print(f"  Switch 1 Launchers: {nx1_status}", flush=True)
    print(f"  Switch 2 Launchers: {nx2_status}", flush=True)
    print(f"  Switch 1 Subsdks  : {'MATCH: OK' if subsdks_ok else 'MISMATCH / OMITTED'}", flush=True)
    print(f"  Combined ZIP      : {combined_zip_status}", flush=True)
    print(f"  NSO Mods ZIP      : {mods_zip_status}", flush=True)
    if issues:
        for item in issues:
            print(f"[sync-ready] WARNING: {item}", file=sys.stderr, flush=True)
        if args.strict:
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
