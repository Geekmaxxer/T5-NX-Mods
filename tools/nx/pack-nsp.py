#!/usr/bin/env python3
"""
OpenBLOPS-NX Multi-Title 3-NCA Horizon 12.0+ LZ4 NSP Packaging Pipeline.

Converts a PC Call of Duty: Black Ops install (+ all PC mods under mods/) into
Switch 64-bit .kbz zones (with 0-byte .ff placeholders for language/DLC probing),
cleanly separates any Animated Camos overlay files out of the stock DLC archive
into a modular overlay directory, and packs SP + MP + shared LZ4 DLC into a
single Multi-Title .nsp via tools/nx/nsppack/nsppack.exe.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import os
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

try:
    from compression import zstd as _py_zstd
except ImportError:
    _py_zstd = None

KBZ1_MAGIC = b"KBZ1"
KBZZ_MAGIC = b"KBZZ"
ZSTD_FRAME_MAGIC = b"\x28\xb5\x2f\xfd"
KBZZ_READ_CHUNK = 256 * 1024  # matches src/database/db_kbz_storage.cpp ReadSize

def default_worker_threads() -> int:
    hw = os.cpu_count() or 8
    return min(12, max(2, (hw * 3) // 4))


def _lz4_decompress_block(src: bytes, expected_len: int) -> bytes:
    out = bytearray()
    ip = 0
    n = len(src)
    while ip < n:
        token = src[ip]
        ip += 1
        lit = token >> 4
        if lit == 15:
            while True:
                b = src[ip]
                ip += 1
                lit += b
                if b != 255:
                    break
        if lit:
            out.extend(src[ip : ip + lit])
            ip += lit
        if ip >= n:
            break
        off = src[ip] | (src[ip + 1] << 8)
        ip += 2
        if off == 0 or off > len(out):
            raise ValueError("Invalid LZ4 match offset while decoding NSO .text")
        mlen = (token & 0x0F) + 4
        if (token & 0x0F) == 15:
            while True:
                b = src[ip]
                ip += 1
                mlen += b
                if b != 255:
                    break
        start = len(out) - off
        if off >= mlen:
            out.extend(out[start : start + mlen])
        else:
            for i in range(mlen):
                out.append(out[start + i])
    if len(out) != expected_len:
        raise ValueError(f"LZ4 decoded size mismatch: got {len(out)}, expected {expected_len}")
    return bytes(out)


def read_nso_build_id(nso_path: Path) -> bytes:
    data = nso_path.read_bytes()
    if len(data) < 0x100 or data[:4] != b"NSO0":
        raise ValueError(f"{nso_path}: not a valid NSO0 binary")
    return data[0x40:0x54]


def read_subsdk_header(subsdk_nso: Path) -> tuple[int, int, bytes, str]:
    """Read (abi_ver, target_mode, target_build_id, mod_name) directly from a subsdk NSO."""
    data = subsdk_nso.read_bytes()
    if len(data) < 0x100 or data[:4] != b"NSO0":
        raise ValueError(f"{subsdk_nso}: not a valid NSO0 binary")
    flags = struct.unpack_from("<I", data, 0x0C)[0]
    text_file_off, _text_mem_off, text_decomp_sz = struct.unpack_from("<III", data, 0x10)
    text_comp_sz = struct.unpack_from("<I", data, 0x60)[0]
    if flags & 1:
        text = _lz4_decompress_block(data[text_file_off : text_file_off + text_comp_sz], text_decomp_sz)
    else:
        text = data[text_file_off : text_file_off + text_decomp_sz]
    if len(text) < 0xA8 or text[0x40:0x48] != b"T5NXMOD1":
        raise ValueError(f"{subsdk_nso}: missing T5NXMOD1 header at .text+0x40")
    abi_ver, target_mode = struct.unpack_from("<II", text, 0x48)
    target_bid = text[0x50:0x64]
    mod_name = text[0x64:0x84].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    return abi_ver, target_mode, target_bid, mod_name


def export_verified_subsdks(
    repo_root: Path,
    platform: str,
    sp_nso: Path,
    mp_nso: Path,
    out_dir: Path,
    choice: str,
) -> list[Path]:
    """Validate Build IDs of staged Atmosphere subsdk bundles and copy next to output NSP."""
    if choice == "none":
        return []
    sp_bid = read_nso_build_id(sp_nso)
    mp_bid = read_nso_build_id(mp_nso)
    sp_tid = "0100B01025000000" if platform == "switch2" else "0100B01015000000"
    mp_tid = "0100B01025002000" if platform == "switch2" else "0100B01015002000"

    bundles: list[tuple[str, Path, list[tuple[str, int, bytes]]]] = []
    if choice in ("zmsaver", "both"):
        bundles.append((
            "ZMSaver",
            repo_root / "build-nx" / "out" / "ZMSaver-Atmosphere" / "atmosphere",
            [(f"contents/{sp_tid}/exefs/subsdk1", 1, sp_bid)],
        ))
    if choice in ("animated-camos", "both"):
        bundles.append((
            "AnimatedCamos",
            repo_root / "build-nx" / "out" / "AnimatedCamos-Atmosphere" / "atmosphere",
            [
                (f"contents/{sp_tid}/exefs/subsdk0", 1, sp_bid),
                (f"contents/{mp_tid}/exefs/subsdk0", 2, mp_bid),
            ],
        ))

    # Strict pre-copy verification: fail before copying anything if any Build ID mismatches.
    for label, src_atmo, checks in bundles:
        if not src_atmo.is_dir():
            raise FileNotFoundError(
                f"Missing staged {label} Atmosphere bundle at {src_atmo}. "
                f"Run tools/nx/subsdk/build-all-subsdks.sh first."
            )
        for rel_sub, expected_mode, expected_bid in checks:
            sub_path = src_atmo / rel_sub
            if not sub_path.is_file():
                raise FileNotFoundError(
                    f"Missing {label} subsdk binary: {sub_path}. "
                    f"Run tools/nx/subsdk/build-all-subsdks.sh first."
                )
            abi_ver, target_mode, target_bid, mod_name = read_subsdk_header(sub_path)
            if abi_ver != 1 or target_mode != expected_mode:
                raise RuntimeError(
                    f"{sub_path}: invalid ABI/mode (abi={abi_ver}, mode={target_mode}, expected mode={expected_mode})"
                )
            if target_bid != expected_bid:
                mode_str = "SP" if expected_mode == 1 else "MP"
                raise RuntimeError(
                    f"{label} ({mod_name}) {mode_str} Build ID mismatch! "
                    f"subsdk targets {target_bid.hex()}, but packed {mode_str} NSO is {expected_bid.hex()}. "
                    f"Rebuild/re-stamp with: bash tools/nx/subsdk/build-all-subsdks.sh --restamp"
                )
            print(
                f"[pack-nsp] Verified {mod_name} ({'SP' if expected_mode == 1 else 'MP'}) "
                f"{sub_path.name} -> Build ID {target_bid.hex()} MATCH",
                flush=True,
            )

    dst_atmo = out_dir / "atmosphere"
    copied: list[Path] = []
    for label, src_atmo, _ in bundles:
        for root, _, files in os.walk(src_atmo):
            for fn in files:
                s = Path(root) / fn
                rel = s.relative_to(src_atmo)
                d = dst_atmo / rel
                d.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(s, d)
                copied.append(d)
    print(
        f"[pack-nsp] Exported {len(copied)} Build-ID-verified Atmosphere mod file(s) to {dst_atmo} "
        f"(copy atmosphere/ to your Switch SD root).",
        flush=True,
    )
    return copied

# Animated Camos overlay files that must NEVER contaminate stock base DLC.
# If present in the source game directory, they are converted/staged separately
# into --ac-overlay-dir for modular Atmosphere LayeredFS deployment.
AC_OVERLAY_ZONES = {
    "mod.ff",
    "mp_animatedcamos.ff",
    "patch_ui.ff",
    "zombie_moon_patch_spawn_fix.ff",
}
AC_OVERLAY_MAIN_FILES = {
    "iw_animatedcamos.iwd",
}
# Stray mod-conflict / dev-tool files sometimes left in PC main/ folders (never ship in stock DLC).
SKIP_STOCK_MAIN_FILES = {
    "iw_42.iwd",
    "missingasset.csv",
}

SKIP_MOD_EXTENSIONS = {".log", ".dmp", ".mdmp", ".files", ".bak", ".tmp", ".old"}
RAW_OVERRIDE_EXTENSIONS = {".arena", ".txt", ".cfg", ".json", ".csv", ".gsc", ".csc", ".menu", ".str"}
OPLZ_MAGIC = b"OPLZ"


def is_skipped_main_file(name: str) -> bool:
    low = name.lower()
    if low in AC_OVERLAY_MAIN_FILES or low in SKIP_STOCK_MAIN_FILES:
        return True
    if any(low.endswith(ext) for ext in (".log", ".dmp", ".mdmp", ".tmp", ".bak")):
        return True
    return False


def is_skipped_mod_file(name: str) -> bool:
    low = name.lower()
    if low.startswith("."):
        return True
    if low.endswith(".iwd.tmp") or low.endswith(".iwd.old"):
        return True
    ext = Path(low).suffix
    return ext in SKIP_MOD_EXTENSIONS


def link_or_copy(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists():
        st_s = src.stat()
        st_d = dst.stat()
        if st_s.st_size == st_d.st_size and int(st_s.st_mtime) == int(st_d.st_mtime):
            return
        dst.unlink()
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def write_placeholder(dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists() and dst.stat().st_size == 0:
        return
    dst.write_bytes(b"")


def read_magic4(path: Path) -> bytes:
    try:
        with path.open("rb") as f:
            return f.read(4)
    except OSError:
        return b""


def verify_kbzz_bytes(packed: bytes, expected_raw: bytes | None = None) -> bytes:
    """Strictly validate a KBZZ blob against src/database/db_kbz_storage.cpp (DB_ReadKbz) rules."""
    if len(packed) < 20:
        raise ValueError(f"KBZZ too small ({len(packed)} bytes)")
    if packed[:4] != KBZZ_MAGIC:
        raise ValueError(f"Invalid KBZZ magic: {packed[:4]!r}")
    uncompressed_size = struct.unpack_from("<Q", packed, 4)[0]
    if uncompressed_size < 20:
        raise ValueError(f"Invalid KBZZ uncompressed size: {uncompressed_size}")
    frame = packed[12:]
    if len(frame) < 9 or frame[:4] != ZSTD_FRAME_MAGIC:
        raise ValueError("KBZZ payload missing valid Zstd frame magic")
    fhd = frame[4]
    if (fhd & 0x04) == 0:
        raise ValueError(f"KBZZ Zstd frame missing content checksum flag (FHD=0x{fhd:02x})")
    if _py_zstd is None:
        raise RuntimeError("Python 3.14 compression.zstd is required to verify KBZZ streams")

    decomp = _py_zstd.ZstdDecompressor()
    chunks: list[bytes] = []
    pos = 0
    flen = len(frame)
    while pos < flen:
        if decomp.eof:
            raise ValueError("KBZZ contains trailing bytes after Zstd frame (DB_ReadKbz requires exact EOF)")
        chunk = frame[pos : pos + KBZZ_READ_CHUNK]
        pos += len(chunk)
        out_piece = decomp.decompress(chunk)
        if out_piece:
            chunks.append(out_piece)
    if not decomp.eof:
        raise ValueError("KBZZ Zstd frame truncated before end-of-frame")
    if decomp.unused_data:
        raise ValueError(f"KBZZ contains {len(decomp.unused_data)} trailing byte(s) after Zstd frame")

    unpacked = b"".join(chunks)
    if len(unpacked) != uncompressed_size:
        raise ValueError(f"KBZZ unpacked size mismatch: got {len(unpacked)}, header says {uncompressed_size}")
    if unpacked[:4] != KBZ1_MAGIC:
        raise ValueError(f"KBZZ inner payload missing KBZ1 magic (got {unpacked[:4]!r})")
    if expected_raw is not None and unpacked != expected_raw:
        raise ValueError("KBZZ round-trip payload mismatch")
    return unpacked


def _atomic_write_bytes(dst: Path, data: bytes) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_name(dst.name + f".{os.getpid()}.{id(data):x}.part")
    try:
        tmp.write_bytes(data)
        tmp.replace(dst)
    except Exception:
        tmp.unlink(missing_ok=True)
        raise


def pack_kbzz_file(
    src_kbz: Path,
    dst_kbz: Path,
    level: int = 9,
    kbzpack_exe: Path | None = None,
) -> tuple[bool, int, int]:
    """Compress a KBZ1 file to lossless KBZZ, strictly round-trip verify, and keep the smaller of KBZ1 vs KBZZ.

    Always writes atomically to a temp file and replaces dst_kbz so source files (even if hard-linked)
    are NEVER mutated in place. Returns (used_kbzz, raw_size, final_size).
    """
    raw = src_kbz.read_bytes()
    raw_len = len(raw)
    if raw_len < 20 or raw[:4] != KBZ1_MAGIC:
        if src_kbz.resolve() != dst_kbz.resolve():
            _atomic_write_bytes(dst_kbz, raw)
        return (False, raw_len, raw_len)

    packed: bytes | None = None
    if kbzpack_exe is not None and kbzpack_exe.is_file():
        tmp_exe_out = dst_kbz.with_name(dst_kbz.name + f".{os.getpid()}.kbzpack.part")
        try:
            res = subprocess.run(
                [str(kbzpack_exe), "-l", str(level), str(src_kbz), str(tmp_exe_out)],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                errors="replace",
            )
            if res.returncode == 0 and tmp_exe_out.is_file():
                packed = tmp_exe_out.read_bytes()
        finally:
            tmp_exe_out.unlink(missing_ok=True)

    if packed is None:
        if _py_zstd is None:
            raise RuntimeError(
                "Neither kbzpack.exe nor Python 3.14 compression.zstd is available for KBZZ compression"
            )
        opts = {
            _py_zstd.CompressionParameter.compression_level: int(level),
            _py_zstd.CompressionParameter.checksum_flag: 1,
        }
        comp = _py_zstd.compress(raw, options=opts)
        packed = KBZZ_MAGIC + struct.pack("<Q", raw_len) + comp

    # Strict round-trip + DB_ReadKbz format verification on EVERY packed zone
    verify_kbzz_bytes(packed, expected_raw=raw)

    if len(packed) < raw_len:
        _atomic_write_bytes(dst_kbz, packed)
        return (True, raw_len, len(packed))

    # Incompressible: keep plain KBZ1
    if src_kbz.resolve() != dst_kbz.resolve():
        _atomic_write_bytes(dst_kbz, raw)
    return (False, raw_len, raw_len)


def unpack_kbzz_to_kbz1(src_kbz: Path, dst_kbz: Path) -> int:
    packed = src_kbz.read_bytes()
    if packed[:4] != KBZZ_MAGIC:
        if src_kbz.resolve() != dst_kbz.resolve():
            _atomic_write_bytes(dst_kbz, packed)
        return len(packed)
    raw = verify_kbzz_bytes(packed)
    _atomic_write_bytes(dst_kbz, raw)
    return len(raw)


def convert_one_ff(
    ffconv: Path,
    src_ff: Path,
    dst_kbz: Path,
    rel_label: str,
    kbzz_enabled: bool = True,
    kbzz_level: int = 9,
    kbzpack_exe: Path | None = None,
) -> tuple[str, bool, str, int, int, bool]:
    """Convert .ff -> .kbz (and optionally pack to KBZZ).

    Returns (rel_label, ok, detail, raw_bytes, final_bytes, is_kbzz).
    """
    dst_kbz.parent.mkdir(parents=True, exist_ok=True)
    if dst_kbz.exists() and dst_kbz.stat().st_size >= 20 and dst_kbz.stat().st_mtime >= src_ff.stat().st_mtime:
        magic = read_magic4(dst_kbz)
        if kbzz_enabled:
            if magic == KBZZ_MAGIC:
                with dst_kbz.open("rb") as f:
                    hdr = f.read(12)
                raw_sz = struct.unpack_from("<Q", hdr, 4)[0] if len(hdr) == 12 else dst_kbz.stat().st_size
                cur_sz = dst_kbz.stat().st_size
                if raw_sz >= 20:
                    return (rel_label, True, f"cached-kbzz ({cur_sz:,} B)", raw_sz, cur_sz, True)
            elif magic == KBZ1_MAGIC:
                try:
                    used_kbzz, raw_sz, fin_sz = pack_kbzz_file(dst_kbz, dst_kbz, kbzz_level, kbzpack_exe)
                    tag = "upgraded-kbzz" if used_kbzz else "kept-kbz1"
                    return (rel_label, True, f"{tag} ({raw_sz:,} -> {fin_sz:,} B)", raw_sz, fin_sz, used_kbzz)
                except Exception as exc:
                    return (rel_label, False, f"KBZZ upgrade failed: {exc}", 0, 0, False)
        else:
            if magic == KBZ1_MAGIC:
                cur_sz = dst_kbz.stat().st_size
                return (rel_label, True, f"cached-kbz1 ({cur_sz:,} B)", cur_sz, cur_sz, False)
            elif magic == KBZZ_MAGIC:
                try:
                    raw_sz = unpack_kbzz_to_kbz1(dst_kbz, dst_kbz)
                    return (rel_label, True, f"unpacked-kbz1 ({raw_sz:,} B)", raw_sz, raw_sz, False)
                except Exception as exc:
                    return (rel_label, False, f"KBZZ unpack failed: {exc}", 0, 0, False)

    tmp_kbz = dst_kbz.with_name(dst_kbz.name + ".ffconv.part")
    if tmp_kbz.exists():
        tmp_kbz.unlink()
    res = subprocess.run(
        [str(ffconv), str(src_ff), str(tmp_kbz)],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
    )
    if res.returncode != 0 or not tmp_kbz.exists() or tmp_kbz.stat().st_size == 0:
        if tmp_kbz.exists():
            tmp_kbz.unlink()
        tail = (res.stdout or "").strip().splitlines()[-3:]
        return (rel_label, False, f"exit {res.returncode}: {' | '.join(tail)}", 0, 0, False)

    if kbzz_enabled:
        try:
            used_kbzz, raw_sz, fin_sz = pack_kbzz_file(tmp_kbz, dst_kbz, kbzz_level, kbzpack_exe)
            tmp_kbz.unlink(missing_ok=True)
            tag = "converted-kbzz" if used_kbzz else "converted-kbz1"
            return (rel_label, True, f"{tag} ({raw_sz:,} -> {fin_sz:,} B)", raw_sz, fin_sz, used_kbzz)
        except Exception as exc:
            tmp_kbz.unlink(missing_ok=True)
            return (rel_label, False, f"KBZZ pack failed: {exc}", 0, 0, False)

    raw_sz = tmp_kbz.stat().st_size
    tmp_kbz.replace(dst_kbz)
    return (rel_label, True, f"converted-kbz1 ({raw_sz:,} B)", raw_sz, raw_sz, False)


def stage_prebuilt_kbz(
    src_kbz: Path,
    dst_kbz: Path,
    rel_label: str,
    kbzz_enabled: bool = True,
    kbzz_level: int = 9,
    kbzpack_exe: Path | None = None,
) -> tuple[str, bool, str, int, int, bool]:
    """Stage a pre-converted .kbz (no sibling .ff), upgrading KBZ1 -> KBZZ when enabled."""
    dst_kbz.parent.mkdir(parents=True, exist_ok=True)
    src_magic = read_magic4(src_kbz)
    if dst_kbz.exists() and dst_kbz.stat().st_size >= 20 and dst_kbz.stat().st_mtime >= src_kbz.stat().st_mtime:
        dst_magic = read_magic4(dst_kbz)
        if kbzz_enabled and dst_magic == KBZZ_MAGIC:
            with dst_kbz.open("rb") as f:
                hdr = f.read(12)
            raw_sz = struct.unpack_from("<Q", hdr, 4)[0] if len(hdr) == 12 else dst_kbz.stat().st_size
            cur_sz = dst_kbz.stat().st_size
            return (rel_label, True, f"cached-kbzz ({cur_sz:,} B)", raw_sz, cur_sz, True)
        if (not kbzz_enabled) and dst_magic == KBZ1_MAGIC:
            cur_sz = dst_kbz.stat().st_size
            return (rel_label, True, f"cached-kbz1 ({cur_sz:,} B)", cur_sz, cur_sz, False)

    try:
        if kbzz_enabled and src_magic == KBZ1_MAGIC:
            used_kbzz, raw_sz, fin_sz = pack_kbzz_file(src_kbz, dst_kbz, kbzz_level, kbzpack_exe)
            tag = "packed-kbzz" if used_kbzz else "kept-kbz1"
            return (rel_label, True, f"{tag} ({raw_sz:,} -> {fin_sz:,} B)", raw_sz, fin_sz, used_kbzz)
        if (not kbzz_enabled) and src_magic == KBZZ_MAGIC:
            raw_sz = unpack_kbzz_to_kbz1(src_kbz, dst_kbz)
            return (rel_label, True, f"unpacked-kbz1 ({raw_sz:,} B)", raw_sz, raw_sz, False)
        link_or_copy(src_kbz, dst_kbz)
        cur_sz = dst_kbz.stat().st_size
        is_kbzz = src_magic == KBZZ_MAGIC
        raw_sz = cur_sz
        if is_kbzz:
            with dst_kbz.open("rb") as f:
                hdr = f.read(12)
            if len(hdr) == 12:
                raw_sz = struct.unpack_from("<Q", hdr, 4)[0]
        return (rel_label, True, f"copied ({cur_sz:,} B)", raw_sz, cur_sz, is_kbzz)
    except Exception as exc:
        return (rel_label, False, f"prebuilt KBZ stage failed: {exc}", 0, 0, False)


def stage_assets(
    game_dir: Path,
    stage_dir: Path,
    ac_overlay_dir: Path | None,
    ffconv: Path,
    threads: int,
    extra_dirs: list[Path] | None = None,
    no_mods: bool = False,
    kbzz_enabled: bool = True,
    kbzz_level: int = 9,
    kbzpack_exe: Path | None = None,
) -> tuple[int, list[tuple[str, str]]]:
    t0 = time.monotonic()
    stage_dir.mkdir(parents=True, exist_ok=True)
    if ac_overlay_dir is not None:
        ac_overlay_dir.mkdir(parents=True, exist_ok=True)

    # 1. Root files: localization.txt + any root *.bmp assets (cod.bmp, codlogo.bmp)
    loc = game_dir / "localization.txt"
    if not loc.is_file():
        raise FileNotFoundError(f"Missing localization.txt in game directory: {game_dir}")
    link_or_copy(loc, stage_dir / "localization.txt")
    for root_file in sorted(game_dir.iterdir()):
        if root_file.is_file() and root_file.suffix.lower() == ".bmp":
            link_or_copy(root_file, stage_dir / root_file.name)

    # 2. main/ runtime assets (IWDs, videos, configs — excluding AC overlay & stray dev/mod files)
    source_dirs: list[Path] = [game_dir]
    if extra_dirs:
        for ed in extra_dirs:
            if not ed.is_dir():
                raise FileNotFoundError(f"Extra game directory not found: {ed}")
            source_dirs.append(ed)

    if not (game_dir / "main").is_dir():
        raise FileNotFoundError(f"Missing main/ directory in: {game_dir}")

    copied_main = 0
    for src_root in source_dirs:
        main_dir = src_root / "main"
        if not main_dir.is_dir():
            continue
        for root, dirs, files in os.walk(main_dir):
            dirs[:] = [d for d in dirs if not d.startswith(".") and d.lower() not in ("players", "saves")]
            for fn in files:
                src = Path(root) / fn
                rel = src.relative_to(src_root)
                low = fn.lower()
                if low in AC_OVERLAY_MAIN_FILES:
                    if ac_overlay_dir is not None:
                        link_or_copy(src, ac_overlay_dir / rel)
                    continue
                if is_skipped_main_file(fn):
                    continue
                link_or_copy(src, stage_dir / rel)
                copied_main += 1

    # 3. zone/ FastFiles -> kbz/<name>.kbz + 0-byte zone/<Lang>/<name>.ff placeholders
    if not (game_dir / "zone").is_dir():
        raise FileNotFoundError(f"Missing zone/ directory in: {game_dir}")

    conv_jobs: list[tuple[Path, Path, str]] = []
    seen_base_kbz: set[str] = set()
    for src_root in source_dirs:
        zone_dir = src_root / "zone"
        if not zone_dir.is_dir():
            continue
        for root, dirs, files in os.walk(zone_dir):
            dirs[:] = [d for d in dirs if not d.startswith(".")]
            for fn in sorted(files):
                src = Path(root) / fn
                rel = src.relative_to(src_root)
                low = fn.lower()
                if low.endswith(".ff"):
                    # Skip leftover ZMSaver/LinkerMod dev test fastfiles
                    if low.startswith("zmsaver_"):
                        continue
                    kbz_name = low[:-3] + ".kbz"
                    if low in AC_OVERLAY_ZONES:
                        if ac_overlay_dir is not None:
                            write_placeholder(ac_overlay_dir / rel)
                            conv_jobs.append((src, ac_overlay_dir / "kbz" / kbz_name, f"[AC] {rel.as_posix()}"))
                        continue
                    # Stock base zone
                    write_placeholder(stage_dir / rel)
                    if kbz_name not in seen_base_kbz:
                        seen_base_kbz.add(kbz_name)
                        conv_jobs.append((src, stage_dir / "kbz" / kbz_name, rel.as_posix()))
                elif not is_skipped_mod_file(fn):
                    link_or_copy(src, stage_dir / rel)

    # 4. mods/ auto-discovery: convert every .ff -> sibling .kbz + 0-byte .ff placeholder, copy all non-.ff
    mods_dir = game_dir / "mods"
    mod_folders = 0
    mod_files_copied = 0
    prebuilt_kbz_jobs: list[tuple[Path, Path, str]] = []
    if not no_mods and mods_dir.is_dir():
        for mod_entry in sorted(mods_dir.iterdir()):
            if not mod_entry.is_dir() or mod_entry.name.startswith("."):
                continue
            mod_folders += 1
            for root, dirs, files in os.walk(mod_entry):
                dirs[:] = [d for d in dirs if not d.startswith(".")]
                for fn in sorted(files):
                    if is_skipped_mod_file(fn):
                        continue
                    src = Path(root) / fn
                    rel = src.relative_to(game_dir)
                    low = fn.lower()
                    if low.endswith(".kbz"):
                        # Regenerate cleanly from .ff when sibling .ff exists; otherwise stage/KBZZ-pack pre-converted .kbz
                        sibling_ff = src.with_suffix(".ff")
                        if sibling_ff.exists():
                            continue
                        prebuilt_kbz_jobs.append((src, stage_dir / rel, rel.as_posix()))
                    elif low.endswith(".ff"):
                        write_placeholder(stage_dir / rel)
                        dst_kbz = (stage_dir / rel).with_suffix(".kbz")
                        conv_jobs.append((src, dst_kbz, rel.as_posix()))
                    else:
                        link_or_copy(src, stage_dir / rel)
                        mod_files_copied += 1

    total_kbz_jobs = len(conv_jobs) + len(prebuilt_kbz_jobs)
    kbzz_mode_str = f"KBZZ zstd level {kbzz_level}" if kbzz_enabled else "plain KBZ1 (--no-kbzz)"
    print(
        f"[pack-nsp] Staged {copied_main} main/ files, {mod_folders} mod folder(s) "
        f"({mod_files_copied} non-FF mod files), {len(conv_jobs)} .ff -> .kbz + "
        f"{len(prebuilt_kbz_jobs)} prebuilt .kbz job(s) [{kbzz_mode_str}]...",
        flush=True,
    )

    failures: list[tuple[str, str]] = []
    done = 0
    converted = 0
    upgraded = 0
    cached = 0
    kbzz_count = 0
    kbz1_count = 0
    total_raw_kbz = 0
    total_fin_kbz = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=threads) as pool:
        futs = [
            pool.submit(convert_one_ff, ffconv, s, d, lbl, kbzz_enabled, kbzz_level, kbzpack_exe)
            for (s, d, lbl) in conv_jobs
        ] + [
            pool.submit(stage_prebuilt_kbz, s, d, lbl, kbzz_enabled, kbzz_level, kbzpack_exe)
            for (s, d, lbl) in prebuilt_kbz_jobs
        ]
        for fut in concurrent.futures.as_completed(futs):
            lbl, ok, detail, raw_sz, fin_sz, is_kbzz = fut.result()
            done += 1
            if ok:
                total_raw_kbz += raw_sz
                total_fin_kbz += fin_sz
                if is_kbzz:
                    kbzz_count += 1
                else:
                    kbz1_count += 1
                if detail.startswith("cached"):
                    cached += 1
                elif detail.startswith("upgraded") or detail.startswith("packed"):
                    upgraded += 1
                else:
                    converted += 1
            else:
                failures.append((lbl, detail))
                print(f"  [WARN] Failed converting {lbl}: {detail}", flush=True)
            if done % 25 == 0 or done == total_kbz_jobs:
                print(
                    f"[pack-nsp] FF->KBZ progress: {done}/{total_kbz_jobs} "
                    f"(converted={converted}, upgraded={upgraded}, cached={cached}, failed={len(failures)})",
                    flush=True,
                )

    elapsed = time.monotonic() - t0
    if total_raw_kbz > 0:
        pct = 100.0 * total_fin_kbz / total_raw_kbz
        saved_gib = (total_raw_kbz - total_fin_kbz) / (1024**3)
        print(
            f"[pack-nsp] KBZ summary: {kbzz_count} KBZZ + {kbz1_count} KBZ1 "
            f"({total_raw_kbz / (1024**3):.2f} GiB -> {total_fin_kbz / (1024**3):.2f} GiB, "
            f"{pct:.1f}%, saved {saved_gib:.2f} GiB)",
            flush=True,
        )
    print(f"[pack-nsp] Staging + FF->KBZ finished in {elapsed:.1f}s ({len(failures)} failure(s))", flush=True)
    return total_kbz_jobs, failures


def compress_override_single_file(
    src: Path,
    dst: Path | None,
    ffconv: Path,
    nsppack: Path,
    kbzz_enabled: bool = True,
    kbzz_level: int = 9,
    kbzpack_exe: Path | None = None,
    threads: int = 4,
) -> tuple[Path, str, int, int]:
    """Route a single override file to KBZZ (.kbz / .ff) or OPLZ .lz4 (.iwd, .bmp, etc.).

    Returns (final_dst, action_tag, orig_bytes, final_bytes).
    """
    src = src.resolve()
    if not src.is_file():
        raise FileNotFoundError(f"Input file not found: {src}")
    ext = src.suffix.lower()

    # Case A: .kbz -> KBZZ (keep .kbz extension, NO .lz4 suffix; never double-compress)
    if ext == ".kbz":
        target = (dst / src.name) if (dst is not None and dst.is_dir()) else (dst if dst is not None else src)
        target = target.resolve()
        magic = read_magic4(src)
        cur_sz = src.stat().st_size
        if magic == KBZZ_MAGIC:
            verify_kbzz_bytes(src.read_bytes())
            if target != src:
                _atomic_write_bytes(target, src.read_bytes())
            return (target, "already-kbzz", cur_sz, cur_sz)
        if magic != KBZ1_MAGIC:
            raise ValueError(f"Unrecognized .kbz header in {src}: {magic!r}")
        if not kbzz_enabled:
            if target != src:
                _atomic_write_bytes(target, src.read_bytes())
            return (target, "kept-kbz1", cur_sz, cur_sz)
        used_kbzz, raw_sz, fin_sz = pack_kbzz_file(src, target, kbzz_level, kbzpack_exe)
        return (target, "kbzz" if used_kbzz else "kept-kbz1", raw_sz, fin_sz)

    # Case B: .ff -> ffconv -> KBZZ .kbz (NO .lz4 suffix)
    if ext == ".ff":
        if not ffconv.is_file():
            raise FileNotFoundError(f"Missing ffconv convert.exe: {ffconv}")
        if dst is not None and dst.is_dir():
            target = (dst / (src.stem + ".kbz")).resolve()
        elif dst is not None:
            target = dst.resolve()
        else:
            target = src.with_suffix(".kbz").resolve()
        target.parent.mkdir(parents=True, exist_ok=True)
        tmp_kbz = target.with_name(target.name + f".{os.getpid()}.ffconv.part")
        try:
            res = subprocess.run(
                [str(ffconv), str(src), str(tmp_kbz)],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                errors="replace",
            )
            if res.returncode != 0 or not tmp_kbz.is_file() or tmp_kbz.stat().st_size == 0:
                tail = (res.stdout or "").strip().splitlines()[-3:]
                raise RuntimeError(f"ffconv failed on {src} (exit {res.returncode}): {' | '.join(tail)}")
            if kbzz_enabled:
                used_kbzz, raw_sz, fin_sz = pack_kbzz_file(tmp_kbz, target, kbzz_level, kbzpack_exe)
                return (target, "ff->kbzz" if used_kbzz else "ff->kbz1", raw_sz, fin_sz)
            raw_sz = tmp_kbz.stat().st_size
            tmp_kbz.replace(target)
            return (target, "ff->kbz1", raw_sz, raw_sz)
        finally:
            tmp_kbz.unlink(missing_ok=True)

    # Case C: Non-.kbz / non-.ff -> OPLZ .lz4 (skip if already .lz4 / OPLZ)
    cur_sz = src.stat().st_size
    if ext == ".lz4" or read_magic4(src) == OPLZ_MAGIC:
        target = (dst / src.name) if (dst is not None and dst.is_dir()) else (dst if dst is not None else src)
        target = target.resolve()
        if target != src:
            _atomic_write_bytes(target, src.read_bytes())
        return (target, "already-oplz", cur_sz, cur_sz)

    if not nsppack.is_file():
        raise FileNotFoundError(f"Missing nsppack.exe: {nsppack}")
    if dst is not None and dst.is_dir():
        target = (dst / (src.name + ".lz4")).resolve()
    elif dst is not None:
        target = dst.resolve()
    else:
        target = Path(str(src) + ".lz4").resolve()
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp_lz4 = target.with_name(target.name + f".{os.getpid()}.oplz.part")
    try:
        subprocess.run(
            [str(nsppack), "compress-override", "--in", str(src), "--out", str(tmp_lz4), "--threads", str(threads)],
            check=True,
        )
        fin_sz = tmp_lz4.stat().st_size
        tmp_lz4.replace(target)
        return (target, "oplz", cur_sz, fin_sz)
    finally:
        tmp_lz4.unlink(missing_ok=True)


def compress_override_directory(
    src_dir: Path,
    dst_dir: Path | None,
    ffconv: Path,
    nsppack: Path,
    kbzz_enabled: bool = True,
    kbzz_level: int = 9,
    kbzpack_exe: Path | None = None,
    threads: int = 4,
) -> dict[str, int]:
    """Compress an entire override / mod folder, routing .ff/.kbz -> KBZZ and other assets -> OPLZ .lz4."""
    src_dir = src_dir.resolve()
    out_dir = (dst_dir.resolve() if dst_dir is not None else src_dir.with_name(src_dir.name + "_compressed"))
    out_dir.mkdir(parents=True, exist_ok=True)

    zone_jobs: list[tuple[Path, Path, bool]] = []  # (src, dst, is_ff)
    asset_jobs: list[tuple[Path, Path]] = []
    counts = {"ff->kbzz": 0, "kbzz": 0, "already-kbzz": 0, "oplz": 0, "raw": 0, "failed": 0}
    total_orig = 0
    total_final = 0

    for root, dirs, files in os.walk(src_dir):
        dirs[:] = [d for d in dirs if not d.startswith(".")]
        for fn in sorted(files):
            if is_skipped_mod_file(fn):
                continue
            s = Path(root) / fn
            rel = s.relative_to(src_dir)
            low = fn.lower()
            if low.endswith(".ff"):
                write_placeholder(out_dir / rel)
                zone_jobs.append((s, (out_dir / rel).with_suffix(".kbz"), True))
            elif low.endswith(".kbz"):
                if s.with_suffix(".ff").exists():
                    continue
                zone_jobs.append((s, out_dir / rel, False))
            else:
                asset_jobs.append((s, out_dir / rel))

    # 1. Process all .ff and .kbz zones in parallel
    def _run_zone(src_p: Path, dst_p: Path, is_ff: bool) -> tuple[str, int, int]:
        _, tag, o_sz, f_sz = compress_override_single_file(
            src_p, dst_p, ffconv, nsppack, kbzz_enabled, kbzz_level, kbzpack_exe, threads=1
        )
        return tag, o_sz, f_sz

    with concurrent.futures.ThreadPoolExecutor(max_workers=threads) as pool:
        futs = [pool.submit(_run_zone, s, d, is_ff) for (s, d, is_ff) in zone_jobs]
        for fut in concurrent.futures.as_completed(futs):
            tag, o_sz, f_sz = fut.result()
            total_orig += o_sz
            total_final += f_sz
            if tag.startswith("ff->"):
                counts["ff->kbzz"] += 1
            elif tag == "already-kbzz":
                counts["already-kbzz"] += 1
            else:
                counts["kbzz"] += 1

    # 2. Process non-.kbz/.ff assets: small/text -> raw, larger binary -> OPLZ .lz4 (keep smaller)
    for s, d in asset_jobs:
        sz = s.stat().st_size
        ext = s.suffix.lower()
        total_orig += sz
        if ext == ".lz4" or read_magic4(s) == OPLZ_MAGIC:
            if d.resolve() != s.resolve():
                _atomic_write_bytes(d, s.read_bytes())
            total_final += sz
            counts["oplz"] += 1
            continue
        if sz < 4096 or ext in RAW_OVERRIDE_EXTENSIONS or s.name.lower() == "settings-v1":
            if d.resolve() != s.resolve():
                _atomic_write_bytes(d, s.read_bytes())
            total_final += sz
            counts["raw"] += 1
            continue
        dst_lz4 = d.with_name(d.name + ".lz4")
        _, _, o_sz, f_sz = compress_override_single_file(
            s, dst_lz4, ffconv, nsppack, kbzz_enabled, kbzz_level, kbzpack_exe, threads=threads
        )
        if f_sz < o_sz:
            total_final += f_sz
            counts["oplz"] += 1
        else:
            dst_lz4.unlink(missing_ok=True)
            if d.resolve() != s.resolve():
                _atomic_write_bytes(d, s.read_bytes())
            total_final += o_sz
            counts["raw"] += 1

    pct = (100.0 * total_final / total_orig) if total_orig else 100.0
    print(
        f"[compress-override] Folder '{src_dir.name}' -> '{out_dir}': "
        f"ff->kbzz={counts['ff->kbzz']}, kbzz={counts['kbzz']}, already-kbzz={counts['already-kbzz']}, "
        f"oplz={counts['oplz']}, raw={counts['raw']} "
        f"({total_orig / (1024**2):.2f} MiB -> {total_final / (1024**2):.2f} MiB, {pct:.1f}%)",
        flush=True,
    )
    return counts


def main() -> int:
    repo = Path(__file__).resolve().parents[2]
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--platform", choices=("switch1", "switch2", "both"), default="switch1",
                   help="Target console(s): switch1, switch2, or both (ignored for --pack-mode assets)")
    p.add_argument("--pack-mode", choices=("all", "split", "launchers", "assets"), default="all",
                   help="NSP layout: all (combined SP+MP+DLC), split (shared Assets DLC + Launcher NSPs), launchers (SP+MP only), or assets (shared DLC only)")
    p.add_argument("--compress-override", action="store_true",
                   help="Compress a post-install override file or mod folder (.kbz/.ff -> KBZZ; other assets -> OPLZ .lz4)")
    p.add_argument("--in", dest="in_path", type=Path, default=None,
                   help="Input file or folder for --compress-override")
    p.add_argument("--game-dir", type=Path, default=None, help="PC Black Ops directory (containing main/, zone/, localization.txt, optional mods/)")
    p.add_argument("--out", type=Path, default=None, help="Output .nsp file path (or destination file/folder for --compress-override)")
    p.add_argument("--keys", type=Path, default=None, help="Path to Switch prod.keys")
    def resolve_default_icon(name: str) -> Path:
        candidates = [
            repo / "switch-meta" / name,
            repo / "build-nx" / "scratch" / "icons" / name,
        ]
        dkp = os.environ.get("DEVKITPRO")
        if dkp:
            candidates.append(Path(dkp) / "libnx" / "default_icon.jpg")
        for c in candidates:
            if c.is_file():
                return c
        return candidates[0]

    p.add_argument("--sp-nso", type=Path, default=None)
    p.add_argument("--mp-nso", type=Path, default=None)
    p.add_argument("--sp-icon", type=Path, default=resolve_default_icon("icon_sp.jpg"))
    p.add_argument("--mp-icon", type=Path, default=resolve_default_icon("icon_mp.jpg"))
    p.add_argument("--ffconv", type=Path, default=repo / "tools" / "ffconv" / "build" / "convert.exe")
    p.add_argument("--kbzpack", type=Path, default=repo / "tools" / "ffconv" / "build" / "kbzpack.exe")
    p.add_argument("--nsppack", type=Path, default=repo / "tools" / "nx" / "nsppack" / "nsppack.exe")
    p.add_argument("--stage-dir", type=Path, default=repo / "build-nx" / "scratch" / "nsp-stage")
    p.add_argument("--ac-overlay-dir", type=Path, default=repo / "build-nx" / "scratch" / "ac-overlay-stage")
    p.add_argument("--work-dir", type=Path, default=None)
    p.add_argument("--threads", type=int, default=default_worker_threads())
    p.add_argument("--lz4-chain", type=int, default=12)
    p.add_argument("--kbz-zstd-level", type=int, default=9, help="Lossless KBZZ Zstd compression level for .kbz zones (1..19, default: 9)")
    p.add_argument("--no-kbzz", action="store_true", help="Disable lossless KBZZ (Zstd) compression on .kbz zones (keep plain KBZ1)")
    p.add_argument("--version", default="1.1.1")
    p.add_argument("--all-cores", action="store_true", help="Unlock all 4 CPU cores (0..3) in SP & MP main.npdm KAC (experimental)")
    p.add_argument("--no-mods", action="store_true", help="Exclude mods/ folder (pack clean base game assets only)")
    p.add_argument("--extra-dir", action="append", type=Path, default=[], help="Additional clean BO1 asset directory (e.g. DLC pack) to overlay main/ and zone/ from")
    p.add_argument("--with-subsdks", choices=("none", "zmsaver", "animated-camos", "both"), default="none",
                   help="Verify Build IDs and export matching Atmosphere subsdk mod bundle(s) next to output NSP")
    p.add_argument("--skip-verify", action="store_true")
    args = p.parse_args()

    if not (1 <= args.kbz_zstd_level <= 19):
        sys.exit(f"[pack-nsp] ERROR: --kbz-zstd-level must be between 1 and 19 (got {args.kbz_zstd_level})")

    kbzpack_path = args.kbzpack.resolve() if args.kbzpack and args.kbzpack.is_file() else None

    if args.compress_override:
        if args.in_path is None or not args.in_path.exists():
            sys.exit(f"[compress-override] ERROR: Missing --in file or directory: {args.in_path}")
        if args.in_path.is_dir():
            compress_override_directory(
                src_dir=args.in_path,
                dst_dir=args.out,
                ffconv=args.ffconv.resolve(),
                nsppack=args.nsppack.resolve(),
                kbzz_enabled=not args.no_kbzz,
                kbzz_level=args.kbz_zstd_level,
                kbzpack_exe=kbzpack_path,
                threads=args.threads,
            )
        else:
            out_p, tag, o_sz, f_sz = compress_override_single_file(
                src=args.in_path,
                dst=args.out,
                ffconv=args.ffconv.resolve(),
                nsppack=args.nsppack.resolve(),
                kbzz_enabled=not args.no_kbzz,
                kbzz_level=args.kbz_zstd_level,
                kbzpack_exe=kbzpack_path,
                threads=args.threads,
            )
            pct = (100.0 * f_sz / o_sz) if o_sz else 100.0
            print(
                f"[compress-override] {tag}: {args.in_path.name} -> {out_p} "
                f"({o_sz / (1024**2):.2f} MiB -> {f_sz / (1024**2):.2f} MiB, {pct:.1f}%)",
                flush=True,
            )
        return 0

    mode = args.pack_mode
    need_assets = mode in ("all", "split", "assets")
    need_launchers = mode in ("all", "split", "launchers")

    if args.out is None or args.keys is None:
        sys.exit("[pack-nsp] ERROR: --out and --keys are required")
    if need_assets and args.game_dir is None:
        sys.exit(f"[pack-nsp] ERROR: --game-dir is required for --pack-mode {mode}")

    def resolve_default_nso(plat: str, suffix: str) -> Path:
        base = "OpenBLOPS-NX2" if plat == "switch2" else "OpenBLOPS-NX"
        primary_dir = "NX2-build" if plat == "switch2" else "NX-build"
        primary = repo / "build-nx" / primary_dir / f"{base}{suffix}.nso"
        if primary.is_file():
            return primary
        fallback = repo / "build-nx" / "NX-build" / f"{base}{suffix}.nso"
        return fallback if fallback.is_file() else primary

    custom_nso = (args.sp_nso is not None) or (args.mp_nso is not None)
    target_platforms: list[str] = ["switch1", "switch2"] if args.platform == "both" else [args.platform]
    if custom_nso and len(target_platforms) > 1:
        sys.exit("[pack-nsp] ERROR: --sp-nso / --mp-nso cannot be combined with --platform both")

    nso_by_plat: dict[str, tuple[Path, Path]] = {}
    if need_launchers:
        for plat in target_platforms:
            sp_p = args.sp_nso if (custom_nso and args.sp_nso is not None) else resolve_default_nso(plat, "")
            mp_p = args.mp_nso if (custom_nso and args.mp_nso is not None) else resolve_default_nso(plat, "-MP")
            nso_by_plat[plat] = (sp_p, mp_p)

    def default_combined_name(plat: str) -> str:
        suffix = "Base-Clean-LZ4.nsp" if args.no_mods else "Complete-LZ4.nsp"
        return f"OpenBLOPS-NX2-{suffix}" if plat == "switch2" else f"OpenBLOPS-NX-{suffix}"

    def default_assets_name() -> str:
        return "OpenBLOPS-Assets.nsp"

    def default_launchers_name(plat: str) -> str:
        return "OpenBLOPS-NX2.nsp" if plat == "switch2" else "OpenBLOPS-NX.nsp"

    def is_dir_arg(pth: Path) -> bool:
        return pth.is_dir() or str(pth).endswith(("/", "\\")) or pth.suffix.lower() != ".nsp"

    required_files: list[tuple[str, Path]] = [
        ("prod.keys", args.keys),
        ("nsppack.exe", args.nsppack),
    ]
    if need_assets:
        required_files.append(("ffconv convert.exe", args.ffconv))
    if need_launchers:
        for plat in target_platforms:
            sp_p, mp_p = nso_by_plat[plat]
            required_files.append((f"{plat} SP NSO", sp_p))
            required_files.append((f"{plat} MP NSO", mp_p))
        required_files.extend([
            ("SP icon", args.sp_icon),
            ("MP icon", args.mp_icon),
        ])
    for label, path in required_files:
        if not path.is_file():
            sys.exit(f"[pack-nsp] ERROR: Missing {label}: {path}")

    def run_pack_and_verify(
        nsp_mode: str,
        plat: str,
        out_nsp: Path,
        sp_nso_p: Path | None,
        mp_nso_p: Path | None,
    ) -> Path:
        out_nsp.parent.mkdir(parents=True, exist_ok=True)
        work_dir = args.work_dir or (out_nsp.parent / (out_nsp.stem + ".work"))
        cmd = [
            str(args.nsppack),
            "pack",
            "--mode", nsp_mode,
            "--platform", plat,
            "--keys", str(args.keys),
            "--out", str(out_nsp),
            "--work-dir", str(work_dir),
            "--threads", str(args.threads),
            "--lz4-chain", str(args.lz4_chain),
            "--version", args.version,
        ]
        if nsp_mode in ("all", "launchers"):
            assert sp_nso_p is not None and mp_nso_p is not None
            cmd.extend([
                "--sp-nso", str(sp_nso_p),
                "--mp-nso", str(mp_nso_p),
                "--sp-icon", str(args.sp_icon),
                "--mp-icon", str(args.mp_icon),
            ])
            if args.all_cores:
                cmd.append("--all-cores")
        if nsp_mode in ("all", "assets"):
            cmd.extend(["--assets-dir", str(args.stage_dir.resolve())])
        print(f"[pack-nsp] Launching nsppack.exe pack (--mode {nsp_mode}, platform={plat})...", flush=True)
        subprocess.run(cmd, check=True)
        if not args.skip_verify:
            verify_cmd = [
                str(args.nsppack),
                "verify",
                "--keys", str(args.keys),
                "--nsp", str(out_nsp),
                "--threads", str(args.threads),
                "--sample-files", "64",
            ]
            print(f"[pack-nsp] Launching nsppack.exe verify on {out_nsp.name}...", flush=True)
            subprocess.run(verify_cmd, check=True)
        if work_dir.exists() and args.work_dir is None:
            shutil.rmtree(work_dir, ignore_errors=True)
        return out_nsp

    # Determine output folder / paths
    multi_output = (mode == "split") or (need_launchers and len(target_platforms) > 1)
    if multi_output:
        out_dir = args.out if is_dir_arg(args.out) else args.out.parent
        out_dir.mkdir(parents=True, exist_ok=True)
        single_out = None
    else:
        if is_dir_arg(args.out):
            if mode == "all":
                single_out = args.out / default_combined_name(target_platforms[0])
            elif mode == "assets":
                single_out = args.out / default_assets_name()
            else:
                single_out = args.out / default_launchers_name(target_platforms[0])
        else:
            single_out = args.out
        single_out.parent.mkdir(parents=True, exist_ok=True)
        out_dir = single_out.parent

    # Print Build IDs & fail fast on subsdk Build-ID mismatch BEFORE multi-minute staging/packing!
    if need_launchers:
        for plat in target_platforms:
            sp_p, mp_p = nso_by_plat[plat]
            sp_bid_hex = read_nso_build_id(sp_p).hex()
            mp_bid_hex = read_nso_build_id(mp_p).hex()
            print(
                f"[pack-nsp] Mode={mode} | Target Build IDs ({plat}): "
                f"SP={sp_bid_hex} | MP={mp_bid_hex} (workers={args.threads})",
                flush=True,
            )
            if args.with_subsdks != "none":
                if len(target_platforms) == 1 or plat == "switch1":
                    export_verified_subsdks(repo, plat, sp_p, mp_p, out_dir, args.with_subsdks)
                else:
                    sw2_zms = repo / "build-nx" / "out" / "ZMSaver-Atmosphere" / "atmosphere" / "contents" / "0100B01025000000" / "exefs" / "subsdk1"
                    sw2_ac = repo / "build-nx" / "out" / "AnimatedCamos-Atmosphere" / "atmosphere" / "contents" / "0100B01025000000" / "exefs" / "subsdk0"
                    if sw2_zms.is_file() or sw2_ac.is_file():
                        export_verified_subsdks(repo, plat, sp_p, mp_p, out_dir, args.with_subsdks)
                    else:
                        print("[pack-nsp] NOTE: No Switch 2 subsdks staged under 0100B01025000000; exported Switch 1 subsdks only.", flush=True)
    else:
        print(f"[pack-nsp] Mode={mode} | Shared Assets DLC 0100b01015001001 (workers={args.threads})", flush=True)

    # Stage assets once when needed (all / split / assets)
    if need_assets:
        assert args.game_dir is not None
        ac_dir = None if (args.no_mods or not args.ac_overlay_dir or str(args.ac_overlay_dir) == "") else args.ac_overlay_dir.resolve()
        _, failures = stage_assets(
            game_dir=args.game_dir.resolve(),
            stage_dir=args.stage_dir.resolve(),
            ac_overlay_dir=ac_dir,
            ffconv=args.ffconv.resolve(),
            threads=args.threads,
            extra_dirs=[d.resolve() for d in args.extra_dir],
            no_mods=args.no_mods,
            kbzz_enabled=not args.no_kbzz,
            kbzz_level=args.kbz_zstd_level,
            kbzpack_exe=kbzpack_path,
        )
        if failures:
            print(f"[pack-nsp] NOTE: {len(failures)} zone(s) failed conversion (non-fatal if unused PC-only files):", flush=True)
            for lbl, detail in failures:
                print(f"  - {lbl}: {detail}", flush=True)

    produced: list[Path] = []
    if mode == "all":
        for plat in target_platforms:
            sp_p, mp_p = nso_by_plat[plat]
            dst_nsp = single_out if single_out is not None else (out_dir / default_combined_name(plat))
            produced.append(run_pack_and_verify("all", plat, dst_nsp, sp_p, mp_p))
    elif mode == "assets":
        assert single_out is not None
        produced.append(run_pack_and_verify("assets", "switch1", single_out, None, None))
    elif mode == "launchers":
        for plat in target_platforms:
            sp_p, mp_p = nso_by_plat[plat]
            dst_nsp = single_out if single_out is not None else (out_dir / default_launchers_name(plat))
            produced.append(run_pack_and_verify("launchers", plat, dst_nsp, sp_p, mp_p))
    elif mode == "split":
        assets_nsp = out_dir / default_assets_name()
        produced.append(run_pack_and_verify("assets", "switch1", assets_nsp, None, None))
        for plat in target_platforms:
            sp_p, mp_p = nso_by_plat[plat]
            launchers_nsp = out_dir / default_launchers_name(plat)
            produced.append(run_pack_and_verify("launchers", plat, launchers_nsp, sp_p, mp_p))

    for p_out in produced:
        sz = p_out.stat().st_size
        if sz >= (1024**3):
            print(f"[pack-nsp] DONE: {p_out} ({sz / (1024**3):.2f} GiB)", flush=True)
        else:
            print(f"[pack-nsp] DONE: {p_out} ({sz / (1024**2):.2f} MiB)", flush=True)

    # Keep build-nx/READY-TO-INSTALL/ synchronized whenever packing into build-nx/out/
    repo_out = (repo / "build-nx" / "out").resolve()
    sync_script = repo / "tools" / "nx" / "sync-ready-bundle.py"
    if sync_script.is_file() and any(p.resolve().parent == repo_out for p in produced):
        sync_cmd = [sys.executable, str(sync_script), "--repo", str(repo)]
        if args.keys and args.keys.is_file():
            sync_cmd += ["--keys", str(args.keys.resolve())]
        rc = subprocess.run(sync_cmd).returncode
        if rc != 0:
            print("[pack-nsp] WARNING: sync-ready-bundle.py reported a parity warning", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
