#!/usr/bin/env python3
"""Host C++20 unit test suite for OpenBLOPS-NX NSP/VFS/Profile/Interop/Subsdk subsystems."""
import argparse
import importlib.util
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HARNESS_CPP = r'''
#include <nx/nx_lz4_vfs.h>
#include <nx/nx_mod_hooks.h>
#include <nx/nx_mod_interop.h>
#include <nx/nx_mod_loader.h>
#include <nx/nx_profile.h>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

extern "C" {
const char *nx_get_install_dir(void) { return "."; }
void nx_normalize_path(const char *in, char *out, size_t outSize) {
    if (!out || !outSize) return;
    std::snprintf(out, outSize, "%s", in ? in : "");
}
bool NX_VfsHasRomfs(void) { return false; }
bool NX_VfsHasAssets(void) { return false; }
size_t NX_ModExports_Keep(void) { return 0; }
}

static std::vector<uint8_t> readFile(const fs::path &p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    assert(f.good());
    auto sz = f.tellg();
    std::vector<uint8_t> out(static_cast<size_t>(sz));
    f.seekg(0);
    if (sz > 0) f.read(reinterpret_cast<char *>(out.data()), sz);
    return out;
}

static std::vector<uint8_t> decodeOplzSlice(const std::vector<uint8_t> &oplz, uint64_t off, size_t len) {
    assert(oplz.size() >= sizeof(NxOplzHeader));
    NxOplzHeader hdr{};
    std::memcpy(&hdr, oplz.data(), sizeof(hdr));
    assert(std::memcmp(hdr.magic, NX_OPLZ_MAGIC, 4) == 0);
    assert(hdr.version == NX_OPLZ_VERSION);
    assert(hdr.blockSize > 0 && hdr.blockSize <= NX_OPLZ_MAX_BLOCK_SIZE);
    assert(off + len <= hdr.uncompressedSize);

    const auto *tbl = reinterpret_cast<const NxOplzBlockEntry *>(oplz.data() + sizeof(NxOplzHeader));
    std::vector<uint8_t> out(len);
    std::vector<uint8_t> blk(hdr.blockSize);
    size_t written = 0;
    while (written < len) {
        uint64_t pos = off + written;
        uint32_t bi = static_cast<uint32_t>(pos / hdr.blockSize);
        size_t boff = static_cast<size_t>(pos % hdr.blockSize);
        assert(bi < hdr.blockCount);
        size_t blkRawLen = static_cast<size_t>(std::min<uint64_t>(hdr.blockSize, hdr.uncompressedSize - static_cast<uint64_t>(bi) * hdr.blockSize));
        const NxOplzBlockEntry &e = tbl[bi];
        if (e.blockFlags & NX_OPLZ_BLK_ZERO) {
            std::memset(blk.data(), 0, blkRawLen);
        } else if (e.blockFlags & NX_OPLZ_BLK_LZ4) {
            assert(e.physOffset + e.compSize <= oplz.size());
            int got = NX_Lz4DecodeBlock(oplz.data() + e.physOffset, static_cast<int>(e.compSize),
                                        blk.data(), static_cast<int>(blkRawLen));
            assert(got == static_cast<int>(blkRawLen));
        } else {
            assert(e.compSize == blkRawLen);
            assert(e.physOffset + e.compSize <= oplz.size());
            std::memcpy(blk.data(), oplz.data() + e.physOffset, blkRawLen);
        }
        size_t take = std::min(len - written, blkRawLen - boff);
        std::memcpy(out.data() + written, blk.data() + boff, take);
        written += take;
    }
    return out;
}

static void testOplz(const fs::path &origPath, const fs::path &lz4Path) {
    auto orig = readFile(origPath);
    auto oplz = readFile(lz4Path);
    assert(oplz.size() < orig.size());

    // Full decode
    auto full = decodeOplzSlice(oplz, 0, orig.size());
    assert(full == orig);

    // Cross-block seeks across LZ4, zero, and incompressible raw blocks
    const uint64_t probes[][2] = {
        {0, 17},
        {65530, 20},          // straddles block 0 -> 1
        {65536, 65536},       // exact zero block
        {131060, 4096},       // straddles zero -> incompressible raw block
        {orig.size() - 123, 123},
    };
    for (const auto &pr : probes) {
        auto got = decodeOplzSlice(oplz, pr[0], static_cast<size_t>(pr[1]));
        assert(std::memcmp(got.data(), orig.data() + pr[0], static_cast<size_t>(pr[1])) == 0);
    }
    std::printf("PASS: OPLZ v1 LZ4 container round-trip (orig=%zu B -> oplz=%zu B, seeks OK)\n",
                orig.size(), oplz.size());
}

static void testProfileSanitizer() {
    char out[128] = {};

    NX_SanitizeAccountFolderName("PlayerOne", 1, 2, out, sizeof(out));
    assert(std::string(out) == "PlayerOne");

    NX_SanitizeAccountFolderName("A<B>C:D\"E/F\\G|H?I*J", 1, 2, out, sizeof(out));
    for (char c : std::string(out)) {
        assert(std::strchr("<>:\"/\\|?*", c) == nullptr);
    }

    NX_SanitizeAccountFolderName("  trailing...  ", 1, 2, out, sizeof(out));
    assert(!std::string(out).empty() && out[std::strlen(out) - 1] != '.' && out[std::strlen(out) - 1] != ' ');

    NX_SanitizeAccountFolderName("", 0, 0, out, sizeof(out));
    assert(std::string(out) == "Default");

    NX_SanitizeAccountFolderName("...", 0x1234, 0, out, sizeof(out));
    assert(std::strlen(out) > 0 && out[0] != '.');

    NX_SanitizeAccountFolderName("Player_\xE3\x81\x82_01", 0xABCD, 0, out, sizeof(out));
    assert(std::strlen(out) > 0);

    NX_ProfileSetAccount("PlayerOne", 42, 0);
    assert(std::string(NX_GetAccountProfileName()) == "PlayerOne");
    assert(std::string(NX_GetPlayersDir()) == "players/PlayerOne");
    char saveRoot[256] = {};
    NX_GetAccountSaveRoot(saveRoot, sizeof(saveRoot));
    assert(std::string(saveRoot).find("players/PlayerOne/saves") != std::string::npos);

    std::printf("PASS: NX_SanitizeAccountFolderName & per-account profile paths\n");
}

static void testModInterop(const fs::path &modsDir, const fs::path &scratchDir) {
    // 1. Unmodded session: both ZMSaver and AnimatedCamos allowed
    NX_ModInterop_Evaluate("");
    assert(NX_ModInterop_IsZMSaverAllowed() == true);
    assert(NX_ModInterop_IsAnimatedCamosAllowed() == true);

    // 2. Test ALL real PC mods in assets/mods/
    int modCount = 0;
    for (const auto &entry : fs::directory_iterator(modsDir)) {
        if (!entry.is_directory()) continue;
        std::string reason;
        bool acOk = NX_ModInterop_InspectModDirectories({entry.path().string()}, reason);
        std::printf("  [mod-interop] %-35s -> AC=%s (%s)\n",
                    entry.path().filename().string().c_str(),
                    acOk ? "ALLOW" : "BLOCK", reason.c_str());
        assert(!acOk && "Expected real BO1 PC map/overhaul/weapon mod to block AnimatedCamos");
        ++modCount;
    }
    assert(modCount >= 13);

    // 3. Synthetic pure-UI/script-only mod: ZMSaver MUST be blocked, AnimatedCamos ALLOWED
    fs::path pureUiMod = scratchDir / "pure_ui_mod";
    fs::create_directories(pureUiMod / "maps");
    {
        std::ofstream f(pureUiMod / "maps" / "hud_tweaks.gsc");
        f << "init() { level.hud_tweak = 1; }\n";
    }
    std::string pureReason;
    bool pureAc = NX_ModInterop_InspectModDirectories({pureUiMod.string()}, pureReason);
    assert(pureAc == true);

    // Evaluating any non-empty fs_game MUST always disable ZMSaver
    NX_ModInterop_Evaluate("mods/pure_ui_mod");
    assert(NX_ModInterop_IsZMSaverAllowed() == false);

    // Reset to unmodded
    NX_ModInterop_Evaluate("");
    assert(NX_ModInterop_IsZMSaverAllowed() == true);

    std::printf("PASS: NX_ModInterop (%d real PC mods all blocked AC; pure-UI mod allowed AC & blocked ZMSaver)\n",
                modCount);
}

static void testModLoaderHeader() {
    uint8_t fakeImage[0x200] = {};
    uint8_t buildId[20];
    for (int i = 0; i < 20; ++i) buildId[i] = static_cast<uint8_t>(0xA0 + i);

    auto *hdr = reinterpret_cast<T5NxModHeader *>(fakeImage + 0x40);
    std::memcpy(hdr->magic, "T5NXMOD1", 8);
    hdr->abiVersion = T5_NX_MOD_ABI_VERSION;
    hdr->targetMode = T5_NX_TARGET_SP;
    std::memcpy(hdr->targetBuildId, buildId, 20);
    std::snprintf(hdr->modName, sizeof(hdr->modName), "test-mod");
    hdr->dynamicOffset = 0x1000;
    hdr->initArrayStart = 0x2000;
    hdr->initArrayEnd = 0x2000;
    hdr->registerFnOffset = 0x100;

    char err[192] = {};
    assert(NX_ModLoader_ValidateHeader(fakeImage, T5_NX_TARGET_SP, buildId, err, sizeof(err)) == true);

    // Wrong mode (MP vs SP)
    assert(NX_ModLoader_ValidateHeader(fakeImage, T5_NX_TARGET_MP, buildId, err, sizeof(err)) == false);
    assert(std::strstr(err, "mode") != nullptr);

    // Mismatched Build ID
    uint8_t badBuildId[20];
    std::memcpy(badBuildId, buildId, 20);
    badBuildId[19] ^= 0xFF;
    assert(NX_ModLoader_ValidateHeader(fakeImage, T5_NX_TARGET_SP, badBuildId, err, sizeof(err)) == false);
    assert(std::strstr(err, "Build ID") != nullptr);

    // Wrong ABI version
    hdr->abiVersion = 99;
    assert(NX_ModLoader_ValidateHeader(fakeImage, T5_NX_TARGET_SP, buildId, err, sizeof(err)) == false);
    assert(std::strstr(err, "ABI") != nullptr);

    std::printf("PASS: NX_ModLoader_ValidateHeader (Build ID, SP/MP mode, ABI version)\n");
}

int main(int argc, char **argv) {
    assert(argc == 5);
    testOplz(argv[1], argv[2]);
    testProfileSanitizer();
    testModInterop(argv[3], argv[4]);
    testModLoaderHeader();
    std::printf("ALL NSP SUBSYSTEM TESTS PASSED!\n");
    return 0;
}
'''

def test_kbzz_pipeline(repo: Path, out_dir: Path) -> None:
    """Verify lossless KBZZ format, checksum rejection, DB_ReadKbz streaming contract, and cache upgrade."""
    spec = importlib.util.spec_from_file_location("pack_nsp", repo / "tools" / "nx" / "pack-nsp.py")
    assert spec and spec.loader
    pack_nsp = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(pack_nsp)

    with tempfile.TemporaryDirectory(dir=out_dir) as tmp:
        tmp_dir = Path(tmp)

        # 1. Use a real converted stock .kbz if staged (plus synthetic valid KBZ1 fallback)
        real_kbz = repo / "build-nx" / "scratch" / "nsp-stage-clean" / "kbz" / "code_post_gfx.kbz"
        sample_kbz = tmp_dir / "sample.kbz"
        used_real = False
        if real_kbz.is_file():
            raw_probe = real_kbz.read_bytes()
            if raw_probe[:4] == b"KBZZ":
                raw_probe = pack_nsp.verify_kbzz_bytes(raw_probe)
            if raw_probe[:4] == b"KBZ1":
                sample_kbz.write_bytes(raw_probe)
                used_real = True
        if not used_real:
            # Valid minimal KBZ1 v1 payload (blockCount=1, size=262144, relocCount=0, assetCount=0)
            body = (b"OpenBLOPS-NX-KBZ1-DATA-BLOCK-PATTERN-" * 7500)[:262144]
            hdr = b"KBZ1" + struct.pack("<IIIII", 1, 1, len(body), 0, 0)
            sample_kbz.write_bytes(hdr + body)

        orig_raw = sample_kbz.read_bytes()
        packed_kbz = tmp_dir / "sample_packed.kbz"
        used_kbzz, raw_sz, fin_sz = pack_nsp.pack_kbzz_file(sample_kbz, packed_kbz, level=9)
        assert used_kbzz and raw_sz == len(orig_raw) and fin_sz < raw_sz, "Expected compressible KBZ1 to pack to KBZZ"

        packed_bytes = packed_kbz.read_bytes()
        # Exact DB_ReadKbz header layout: "KBZZ" + uint64_le(raw_size) + zstd frame w/ checksum
        assert packed_bytes[:4] == b"KBZZ"
        assert struct.unpack_from("<Q", packed_bytes, 4)[0] == len(orig_raw)
        assert packed_bytes[12:16] == b"\x28\xb5\x2f\xfd"
        assert (packed_bytes[16] & 0x04) != 0, "Missing Zstd content checksum flag"
        unpacked = pack_nsp.verify_kbzz_bytes(packed_bytes, expected_raw=orig_raw)
        assert unpacked == orig_raw

        # Independent libzstd CLI check (zstd -t) if available on PATH
        zstd_bin = shutil.which("zstd")
        if zstd_bin:
            raw_zst = tmp_dir / "frame.zst"
            raw_zst.write_bytes(packed_bytes[12:])
            subprocess.run([zstd_bin, "-t", "-q", str(raw_zst)], check=True)

        # Validate unpacked KBZ1 against kbzdump.exe when using a real converted zone
        kbzdump_exe = repo / "tools" / "ffconv" / "build" / "kbzdump.exe"
        if used_real and kbzdump_exe.is_file():
            unpacked_file = tmp_dir / "unpacked.kbz"
            unpacked_file.write_bytes(unpacked)
            subprocess.run([str(kbzdump_exe), str(unpacked_file)], stdout=subprocess.DEVNULL, check=True)

        # 2. Negative tests matching every DB_ReadKbz rejection path
        def expect_reject(mutated: bytes, label: str) -> None:
            try:
                pack_nsp.verify_kbzz_bytes(mutated)
            except Exception:
                return
            raise AssertionError(f"KBZZ verifier failed to reject: {label}")

        # (a) Corrupted payload byte -> Zstd content checksum mismatch
        bad_payload = bytearray(packed_bytes)
        bad_payload[len(bad_payload) // 2] ^= 0x01
        expect_reject(bytes(bad_payload), "corrupted payload byte")

        # (b) Corrupted 4-byte checksum trailer
        bad_cksum = bytearray(packed_bytes)
        bad_cksum[-1] ^= 0x80
        expect_reject(bytes(bad_cksum), "corrupted checksum trailer")

        # (c) Truncated Zstd frame
        expect_reject(packed_bytes[:-5], "truncated frame")

        # (d) Trailing junk byte after Zstd frame (DB_ReadKbz::finish requires fgetc == EOF)
        expect_reject(packed_bytes + b"\x00", "trailing byte after Zstd frame")

        # (e) Wrong uncompressed size in header bytes 4..12
        bad_len = bytearray(packed_bytes)
        struct.pack_into("<Q", bad_len, 4, len(orig_raw) + 1)
        expect_reject(bytes(bad_len), "mismatched uint64_le length")

        # 3. Incompressible KBZ1 must stay plain KBZ1 (never expand)
        rng = bytearray()
        s = 0x9E3779B9
        for _ in range(4096):
            s = (1664525 * s + 1013904223) & 0xFFFFFFFF
            rng.append((s >> 24) & 0xFF)
        incomp_src = tmp_dir / "incomp.kbz"
        incomp_src.write_bytes(b"KBZ1" + struct.pack("<IIIII", 1, 1, len(rng), 0, 0) + bytes(rng))
        incomp_dst = tmp_dir / "incomp_out.kbz"
        used_z, r_sz, f_sz = pack_nsp.pack_kbzz_file(incomp_src, incomp_dst, level=9)
        assert (not used_z) and f_sz == r_sz and incomp_dst.read_bytes()[:4] == b"KBZ1"

        # 4. Cache upgrade check: cached KBZ1 upgrades to KBZZ without mutating hard-linked source or calling convert.exe
        fake_ff = tmp_dir / "zone.ff"
        fake_ff.write_bytes(b"FAKEFF")
        src_orig = tmp_dir / "src_hardlink.kbz"
        src_orig.write_bytes(orig_raw)
        cached_kbz = tmp_dir / "cached.kbz"
        pack_nsp.link_or_copy(src_orig, cached_kbz)
        os.utime(cached_kbz, (fake_ff.stat().st_atime + 10, fake_ff.stat().st_mtime + 10))

        # Pass nonexistent ffconv path to prove upgrade does NOT re-run convert.exe!
        _, ok, detail, _, _, is_z = pack_nsp.convert_one_ff(
            tmp_dir / "nonexistent_ffconv.exe", fake_ff, cached_kbz, "zone.ff", kbzz_enabled=True, kbzz_level=9
        )
        assert ok and is_z and detail.startswith("upgraded-kbzz"), f"Unexpected upgrade result: {detail}"
        assert cached_kbz.read_bytes()[:4] == b"KBZZ"
        assert src_orig.read_bytes()[:4] == b"KBZ1", "Hard-linked source file was mutated in place!"

        # Second run sees cached KBZZ immediately
        _, ok2, detail2, _, _, is_z2 = pack_nsp.convert_one_ff(
            tmp_dir / "nonexistent_ffconv.exe", fake_ff, cached_kbz, "zone.ff", kbzz_enabled=True, kbzz_level=9
        )
        assert ok2 and is_z2 and detail2.startswith("cached-kbzz"), f"Unexpected cache hit: {detail2}"

        # --no-kbzz unpacks cached KBZZ back to plain KBZ1
        _, ok3, detail3, _, _, is_z3 = pack_nsp.convert_one_ff(
            tmp_dir / "nonexistent_ffconv.exe", fake_ff, cached_kbz, "zone.ff", kbzz_enabled=False
        )
        assert ok3 and (not is_z3) and detail3.startswith("unpacked-kbz1"), f"Unexpected unpack: {detail3}"
        assert cached_kbz.read_bytes() == orig_raw

    print(
        f"PASS: KBZZ pipeline (DB_ReadKbz contract, checksum/truncation/EOF rejection, "
        f"hardlink-safe cache upgrade: {raw_sz:,} -> {fin_sz:,} B, {100.0 * fin_sz / raw_sz:.1f}%)"
    )


def test_compress_override_routing(repo: Path, out_dir: Path) -> None:
    """Verify pack-nsp.ps1 -CompressOverride routes .kbz/.ff -> KBZZ, non-.kbz -> OPLZ .lz4, and mod folders -> both."""
    spec = importlib.util.spec_from_file_location("pack_nsp", repo / "tools" / "nx" / "pack-nsp.py")
    assert spec and spec.loader
    pack_nsp = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(pack_nsp)
    ps1 = repo / "tools" / "nx" / "pack-nsp.ps1"

    def run_ps1(*extra_args: str) -> None:
        subprocess.run(
            ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps1), "-CompressOverride", *extra_args],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
        )

    with tempfile.TemporaryDirectory(dir=out_dir) as tmp:
        td = Path(tmp)

        # Build a small compressible synthetic KBZ1 file
        body = (b"OpenBLOPS-NX-OVERRIDE-ROUTING-TEST-BLOCK-" * 4000)[:131072]
        kbz1_bytes = b"KBZ1" + struct.pack("<IIIII", 1, 1, len(body), 0, 0) + body

        # 1. Single KBZ1 .kbz -> KBZZ .kbz (NO .lz4 suffix!)
        single_kbz = td / "custom_zone.kbz"
        single_kbz.write_bytes(kbz1_bytes)
        run_ps1("-InFile", str(single_kbz))
        assert not (td / "custom_zone.kbz.lz4").exists(), "Must NOT wrap .kbz in .kbz.lz4!"
        kbzz_bytes = single_kbz.read_bytes()
        assert kbzz_bytes[:4] == b"KBZZ" and len(kbzz_bytes) < len(kbz1_bytes)
        assert pack_nsp.verify_kbzz_bytes(kbzz_bytes, expected_raw=kbz1_bytes) == kbz1_bytes

        # 2. Already-KBZZ .kbz -> skipped/copied cleanly without double-compression
        already_copy = td / "already_kbzz_out.kbz"
        run_ps1("-InFile", str(single_kbz), "-OutFile", str(already_copy))
        assert not Path(str(already_copy) + ".lz4").exists()
        assert already_copy.read_bytes() == kbzz_bytes, "Already-KBZZ file must not be double-compressed!"

        # 3. Single .ff -> ffconv -> KBZZ .kbz (NO .lz4 suffix!)
        real_ff = repo / "assets" / "zone" / "Common" / "code_pre_gfx.ff"
        if real_ff.is_file():
            ff_copy = td / "code_pre_gfx.ff"
            ff_copy.write_bytes(real_ff.read_bytes())
            run_ps1("-InFile", str(ff_copy))
            ff_out = td / "code_pre_gfx.kbz"
            assert ff_out.is_file() and not (td / "code_pre_gfx.kbz.lz4").exists()
            assert ff_out.read_bytes()[:4] == b"KBZZ"
            pack_nsp.verify_kbzz_bytes(ff_out.read_bytes())

        # 4. Single non-.kbz asset (.iwd) -> OPLZ .iwd.lz4
        sample_iwd = td / "test_mod.iwd"
        sample_iwd.write_bytes((b"PK\x03\x04TEST_IWD_DATA_PAYLOAD_" * 4000)[:131072])
        run_ps1("-InFile", str(sample_iwd))
        iwd_lz4 = td / "test_mod.iwd.lz4"
        assert iwd_lz4.is_file() and iwd_lz4.read_bytes()[:4] == b"OPLZ"
        assert iwd_lz4.stat().st_size < sample_iwd.stat().st_size

        # 5. Whole mod folder routing: .ff -> 0-byte .ff + KBZZ .kbz; .kbz -> KBZZ; already-KBZZ -> unchanged; .iwd -> OPLZ .lz4; .arena -> raw
        mod_in = td / "sample_mod"
        mod_out = td / "sample_mod_out"
        mod_in.mkdir()
        (mod_in / "standalone.kbz").write_bytes(kbz1_bytes)
        (mod_in / "prepacked.kbz").write_bytes(kbzz_bytes)
        (mod_in / "assets.iwd").write_bytes(sample_iwd.read_bytes())
        (mod_in / "mod.arena").write_text("{ map \"sample_mod\" }\n", encoding="utf-8")
        if real_ff.is_file():
            (mod_in / "mod_zone.ff").write_bytes(real_ff.read_bytes())

        run_ps1("-InFile", str(mod_in), "-OutFile", str(mod_out))

        assert (mod_out / "standalone.kbz").read_bytes()[:4] == b"KBZZ"
        assert not (mod_out / "standalone.kbz.lz4").exists()
        assert (mod_out / "prepacked.kbz").read_bytes() == kbzz_bytes
        assert not (mod_out / "prepacked.kbz.lz4").exists()
        assert (mod_out / "assets.iwd.lz4").read_bytes()[:4] == b"OPLZ"
        assert not (mod_out / "assets.iwd").exists()
        assert (mod_out / "mod.arena").is_file() and not (mod_out / "mod.arena.lz4").exists()
        if real_ff.is_file():
            assert (mod_out / "mod_zone.ff").stat().st_size == 0
            assert (mod_out / "mod_zone.kbz").read_bytes()[:4] == b"KBZZ"
            assert not (mod_out / "mod_zone.kbz.lz4").exists()
            pack_nsp.verify_kbzz_bytes((mod_out / "mod_zone.kbz").read_bytes())

    print("PASS: -CompressOverride routing (.kbz->KBZZ, already-KBZZ skip, .ff->KBZZ, .iwd->OPLZ .lz4, mod folder)")


def _find_prod_keys() -> Path | None:
    env_k = os.environ.get("SWITCH_KEYS")
    candidates = []
    if env_k:
        candidates.append(Path(env_k))
    candidates.append(Path.home() / ".switch" / "prod.keys")
    appdata = os.environ.get("APPDATA")
    if appdata:
        candidates.append(Path(appdata) / "eden" / "keys" / "prod.keys")
    for c in candidates:
        if c.is_file():
            return c
    return None


def test_split_nsp_layouts(repo: Path, out_dir: Path) -> None:
    """Verify Combined (2P/2C/3M/1D), Launchers-Only (2P/2C/2M/0D, Sw1 & Sw2), Assets-DLC-Only (0P/0C/1M/1D), and Split mode."""
    keys = _find_prod_keys()
    if keys is None:
        print("SKIP: test_split_nsp_layouts (prod.keys not present)")
        return
    nsppack = repo / "tools" / "nx" / "nsppack" / "nsppack.exe"
    sp_nso = repo / "build-nx" / "NX-build" / "OpenBLOPS-NX.nso"
    mp_nso = repo / "build-nx" / "NX-build" / "OpenBLOPS-NX-MP.nso"
    sp_icon = repo / "build-nx" / "scratch" / "icons" / "icon_sp.jpg"
    mp_icon = repo / "build-nx" / "scratch" / "icons" / "icon_mp.jpg"
    ps1 = repo / "tools" / "nx" / "pack-nsp.ps1"

    with tempfile.TemporaryDirectory(dir=out_dir) as tmp:
        td = Path(tmp)
        mini_game = td / "mini_game"
        (mini_game / "main").mkdir(parents=True)
        (mini_game / "zone" / "Common").mkdir(parents=True)
        (mini_game / "localization.txt").write_text("english\n", encoding="utf-8")
        (mini_game / "main" / "tiny.bin").write_bytes(b"\x00" * 131072)

        def run_verify(nsp_file: Path) -> str:
            res = subprocess.run(
                [str(nsppack), "verify", "--keys", str(keys), "--nsp", str(nsp_file), "--sample-files", "4"],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                errors="replace",
            )
            return res.stdout

        # 1. Switch 1 Launchers-Only (3-core + 4-core) — zero assets dir required!
        sw1_l3 = td / "sw1_launchers.nsp"
        subprocess.run([
            str(nsppack), "pack", "--mode", "launchers", "--platform", "switch1",
            "--keys", str(keys), "--sp-nso", str(sp_nso), "--mp-nso", str(mp_nso),
            "--sp-icon", str(sp_icon), "--mp-icon", str(mp_icon),
            "--out", str(sw1_l3), "--work-dir", str(td / "w_l3"),
        ], check=True, stdout=subprocess.DEVNULL)
        out_l3 = run_verify(sw1_l3)
        assert "PASS [Launchers-Only]" in out_l3
        assert "Cores=0..2" in out_l3
        assert "ACID=[0100b01015000000..0100b01025002fff]" in out_l3
        assert "FAC=[0000000000000000..0000000000000000]" in out_l3
        assert "0100b01015001001" in out_l3
        assert "AddOnContentBaseId=0100b01015001000" in out_l3
        assert "AddOnContentBaseId=0100b01015003000" in out_l3

        sw1_l4 = td / "sw1_launchers_4c.nsp"
        subprocess.run([
            str(nsppack), "pack", "--mode", "launchers", "--platform", "switch1", "--all-cores",
            "--keys", str(keys), "--sp-nso", str(sp_nso), "--mp-nso", str(mp_nso),
            "--sp-icon", str(sp_icon), "--mp-icon", str(mp_icon),
            "--out", str(sw1_l4), "--work-dir", str(td / "w_l4"),
        ], check=True, stdout=subprocess.DEVNULL)
        out_l4 = run_verify(sw1_l4)
        assert "PASS [Launchers-Only]" in out_l4 and "Cores=0..3" in out_l4

        # 2. Switch 2 Launchers-Only — verifies Sw2 TIDs 0100b01025000000/2000 authorize shared DLC 0100b01015001001!
        sw2_l = td / "sw2_launchers.nsp"
        subprocess.run([
            str(nsppack), "pack", "--mode", "launchers", "--platform", "switch2",
            "--keys", str(keys), "--sp-nso", str(sp_nso), "--mp-nso", str(mp_nso),
            "--sp-icon", str(sp_icon), "--mp-icon", str(mp_icon),
            "--out", str(sw2_l), "--work-dir", str(td / "w_sw2"),
        ], check=True, stdout=subprocess.DEVNULL)
        out_sw2 = run_verify(sw2_l)
        assert "PASS [Launchers-Only]" in out_sw2
        assert "TID=0100b01025000000" in out_sw2 and "TID=0100b01025002000" in out_sw2
        assert "ACID=[0100b01015000000..0100b01025002fff]" in out_sw2
        assert "FAC=[0000000000000000..0000000000000000]" in out_sw2
        assert "0100b01015001001" in out_sw2
        assert "AddOnContentBaseId=0100b01025001000" in out_sw2
        assert "AddOnContentBaseId=0100b01025003000" in out_sw2

        # 3. Shared Assets-DLC-Only — zero NSOs required!
        assets_nsp = td / "shared_assets.nsp"
        subprocess.run([
            str(nsppack), "pack", "--mode", "assets",
            "--keys", str(keys), "--assets-dir", str(mini_game),
            "--out", str(assets_nsp), "--work-dir", str(td / "w_assets"),
        ], check=True, stdout=subprocess.DEVNULL)
        out_assets = run_verify(assets_nsp)
        assert "PASS [Assets-DLC-Only]" in out_assets
        assert "TID=0100b01015001001" in out_assets

        # 4. End-to-end pack-nsp.ps1 -PackMode Split (and -PackMode Launchers without -GameDir)
        split_out = td / "split_out"
        subprocess.run([
            "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps1),
            "-PackMode", "Split", "-Platform", "switch1",
            "-GameDir", str(mini_game), "-NoMods",
            "-StageDir", str(td / "split_stage"),
            "-OutPath", str(split_out), "-KeysPath", str(keys),
        ], check=True, stdout=subprocess.DEVNULL)
        assert (split_out / "OpenBLOPS-Assets.nsp").is_file()
        assert (split_out / "OpenBLOPS-NX.nsp").is_file()
        assert not (split_out / "OpenBLOPS-NX2.nsp").exists(), "switch1 split must not emit OpenBLOPS-NX2.nsp"
        assert "PASS [Assets-DLC-Only]" in run_verify(split_out / "OpenBLOPS-Assets.nsp")
        assert "PASS [Launchers-Only]" in run_verify(split_out / "OpenBLOPS-NX.nsp")

        # Launchers-only via pack-nsp.ps1 with NO -GameDir and -WithSubsdks both
        l_only_dir = td / "launchers_only_out"
        subprocess.run([
            "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps1),
            "-PackMode", "Launchers", "-Platform", "switch1",
            "-WithSubsdks", "both",
            "-OutPath", str(l_only_dir), "-KeysPath", str(keys),
        ], check=True, stdout=subprocess.DEVNULL)
        assert (l_only_dir / "OpenBLOPS-NX.nsp").is_file()
        assert (l_only_dir / "atmosphere" / "contents" / "0100B01015000000" / "exefs" / "subsdk1").is_file()
        assert (l_only_dir / "atmosphere" / "contents" / "0100B01015000000" / "exefs" / "subsdk0").is_file()

        # If Switch 2 NSOs are built, also verify -Platform switch2 and -Platform both end-to-end
        sw2_sp_real = repo / "build-nx" / "NX2-build" / "OpenBLOPS-NX2.nso"
        sw2_mp_real = repo / "build-nx" / "NX2-build" / "OpenBLOPS-NX2-MP.nso"
        if sw2_sp_real.is_file() and sw2_mp_real.is_file():
            sw2_only_dir = td / "sw2_only_out"
            subprocess.run([
                "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps1),
                "-PackMode", "Launchers", "-Platform", "switch2",
                "-OutPath", str(sw2_only_dir), "-KeysPath", str(keys),
            ], check=True, stdout=subprocess.DEVNULL)
            assert (sw2_only_dir / "OpenBLOPS-NX2.nsp").is_file()
            assert "PASS [Launchers-Only]" in run_verify(sw2_only_dir / "OpenBLOPS-NX2.nsp")

            both_dir = td / "both_launchers_out"
            subprocess.run([
                "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps1),
                "-PackMode", "Launchers", "-Platform", "both",
                "-OutPath", str(both_dir), "-KeysPath", str(keys),
            ], check=True, stdout=subprocess.DEVNULL)
            assert (both_dir / "OpenBLOPS-NX.nsp").is_file()
            assert (both_dir / "OpenBLOPS-NX2.nsp").is_file()
            assert "PASS [Launchers-Only]" in run_verify(both_dir / "OpenBLOPS-NX.nsp")
            assert "PASS [Launchers-Only]" in run_verify(both_dir / "OpenBLOPS-NX2.nsp")

    print("PASS: Split-NSP layouts (Sw1/Sw2 Launchers-Only + Shared Assets-DLC-Only + Split mode + FAC/FAH 0100b01015001001)")


def test_fov_and_ac_ui(repo: Path, out_dir: Path, compiler: str) -> None:
    """Verify unmodded live FOV slider sync and Animated Camos UI move (Graphics -> Game)."""
    cg_main_src = (repo / "src" / "cgame" / "cg_main.cpp").read_text(encoding="utf-8")
    cg_cam_src = (repo / "src" / "cgame" / "cg_camera.cpp").read_text(encoding="utf-8")
    assert "if ( !NX_Mod_AcFovEnabled() && cg_fov_default )" in cg_main_src
    assert "Dvar_ClearModified((dvar_s *)cg_fov_default);" in cg_main_src
    assert "if ( !NX_Mod_AcFovEnabled() && cg_fov_default && cg_fov_default->modified )" in cg_cam_src
    assert "CG_UpdateFov(cg_fov_default->current.value);" in cg_cam_src

    ac_src = (repo / "AnimatedCamos-NSO" / "src" / "animated_camos_subsdk.cpp").read_text(encoding="utf-8")
    start_marker = "static bool acIsHiddenHighlight("
    end_marker = "} // namespace"
    s_idx = ac_src.index(start_marker)
    e_idx = ac_src.index(end_marker, s_idx)
    ac_ui_code = ac_src[s_idx:e_idx]

    fov_harness = r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int I_stricmp(const char *a, const char *b) {
    if (!a || !b) return a == b ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b + 32) : *b;
        if (ca != cb) return static_cast<unsigned char>(ca) - static_cast<unsigned char>(cb);
        ++a; ++b;
    }
    return static_cast<unsigned char>(*a) - static_cast<unsigned char>(*b);
}

struct rectDef_s { float x = 0, y = 0, w = 0, h = 0; int horzAlign = 0, vertAlign = 0; };
struct editFieldDef_s { float minVal = 0, maxVal = 0, defVal = 0, range = 0; };
struct multiDef_s { const char *dvarList[32]; const char *dvarStr[32]; float dvarValue[32]; int count; };
struct focusItemDef_s { union { editFieldDef_s *editField; multiDef_s *multi; } focusTypeData; };
struct textDef_s {
    rectDef_s textRect[1];
    const char *text = nullptr;
    void *textExpData = nullptr;
    struct { focusItemDef_s *focusItemDef = nullptr; } textTypeData;
};
struct GenericEventScript { const char *action = nullptr; };
struct GenericEventHandler { const char *name = nullptr; GenericEventScript *script = nullptr; GenericEventHandler *next = nullptr; };
struct menuDef_t;
struct itemDef_s {
    int type = 0;
    struct { const char *name = nullptr; rectDef_s rect, rectClient; } window;
    const char *dvar = nullptr;
    const char *dvarTest = nullptr;
    const char *enableDvar = nullptr;
    int dvarFlags = 0;
    struct { int numRpn = 0; } visibleExp;
    unsigned long long showBits = 0, hideBits = ~0ULL;
    struct { textDef_s *textDef = nullptr; } typeData;
    GenericEventHandler *onEvent = nullptr;
    menuDef_t *parent = nullptr;
};
struct menuDef_t {
    struct { const char *name = nullptr; } window;
    int itemCount = 0;
    itemDef_s **items = nullptr;
};
struct UiContext { std::vector<menuDef_t *> menus; };

static menuDef_t *Menus_FindByName(const UiContext *dc, const char *name) {
    if (!dc || !name) return nullptr;
    for (menuDef_t *m : dc->menus)
        if (m && m->window.name && !I_stricmp(m->window.name, name)) return m;
    return nullptr;
}
static bool Item_IsTextDefType(const itemDef_s *item) {
    return item && (item->type == 1 || item->type == 8 || item->type == 10);
}
static textDef_s *Item_GetTextDef(itemDef_s *item) {
    return Item_IsTextDefType(item) ? item->typeData.textDef : nullptr;
}
static editFieldDef_s *Item_GetEditFieldDef(itemDef_s *item) {
    if (!item || item->type != 8 || !item->typeData.textDef || !item->typeData.textDef->textTypeData.focusItemDef)
        return nullptr;
    return item->typeData.textDef->textTypeData.focusItemDef->focusTypeData.editField;
}

static std::vector<void *> s_allocs;
static void *NX_UiMenuAlloc(const menuDef_t *, size_t sz) {
    void *p = std::calloc(1, sz);
    s_allocs.push_back(p);
    return p;
}
static itemDef_s *NX_UiFindItemByDvar(menuDef_t *menu, const char *dvar) {
    for (int i = 0; i < menu->itemCount; ++i)
        if (menu->items[i] && menu->items[i]->dvar && !I_stricmp(menu->items[i]->dvar, dvar))
            return menu->items[i];
    return nullptr;
}
static void NX_UiMoveItem(itemDef_s *item, float dy) {
    item->window.rect.y += dy;
    item->window.rectClient.y += dy;
    if (Item_IsTextDefType(item) && item->typeData.textDef)
        item->typeData.textDef->textRect[0].y += dy;
}
static itemDef_s *NX_UiCloneItem(menuDef_t *menu, const itemDef_s *src, const char *name, float dy, bool focusable) {
    auto *item = static_cast<itemDef_s *>(NX_UiMenuAlloc(menu, sizeof(itemDef_s)));
    *item = *src;
    if (Item_IsTextDefType(src) && src->typeData.textDef) {
        auto *td = static_cast<textDef_s *>(NX_UiMenuAlloc(menu, sizeof(textDef_s)));
        *td = *src->typeData.textDef;
        item->typeData.textDef = td;
    }
    item->window.name = name;
    item->onEvent = nullptr;
    for (GenericEventHandler *h = focusable ? src->onEvent : nullptr; h; h = h->next) {
        if (h->name && !I_stricmp(h->name, "leavefocus")) {
            auto *l = static_cast<GenericEventHandler *>(NX_UiMenuAlloc(menu, sizeof(GenericEventHandler)));
            *l = *h;
            l->next = nullptr;
            item->onEvent = l;
            break;
        }
    }
    item->parent = menu;
    NX_UiMoveItem(item, dy);
    return item;
}

enum AcOption : unsigned {
    AC_MASTER = 1u << 0, AC_TVS = 1u << 1, AC_BOX = 1u << 2,
    AC_GEORGE = 1u << 3, AC_TRAPS = 1u << 4, AC_INSTALLED = 1u << 5,
};
struct AcSetting { AcOption option; const char *dvar; const char *label; const char *highlight; };
constexpr AcSetting kAcSettings[] = {
    {AC_MASTER, "ac_visual_master", "Animated Textures (restart)", "ac_visual_master_hl"},
    {AC_TVS,    "ac_visual_tvs",    "Main Menu TVs (restart)",      "ac_visual_tvs_hl"},
    {AC_BOX,    "ac_visual_box",    "Mystery Box (restart)",        "ac_visual_box_hl"},
    {AC_GEORGE, "ac_visual_george", "George Romero (restart)",      "ac_visual_george_hl"},
    {AC_TRAPS,  "ac_visual_traps",  "Trap Switches (restart)",      "ac_visual_traps_hl"},
};
static bool g_hasSettings = true;
static bool g_interopAllowed = true;
static bool acHasSettings() { return g_hasSettings; }
static bool NX_ModInterop_IsAnimatedCamosAllowed() { return g_interopAllowed; }

''' + ac_ui_code + r'''

static itemDef_s *makeLayer(menuDef_t *m, int type, const char *name, float x, float y, float w, float h,
                            int ha, int va, int rpn, const char *text = nullptr, const char *dvar = nullptr) {
    auto *it = static_cast<itemDef_s *>(NX_UiMenuAlloc(m, sizeof(itemDef_s)));
    it->type = type;
    it->window.name = name;
    it->window.rect = {x, y, w, h, ha, va};
    it->window.rectClient = {x, y, w, h, ha, va};
    it->visibleExp.numRpn = rpn;
    it->dvar = dvar;
    it->parent = m;
    if (Item_IsTextDefType(it)) {
        auto *td = static_cast<textDef_s *>(NX_UiMenuAlloc(m, sizeof(textDef_s)));
        td->textRect[0] = {x, y, w, h, ha, va};
        td->text = text;
        it->typeData.textDef = td;
    }
    return it;
}

struct MockMenus {
    menuDef_t graphics;
    menuDef_t game;
    UiContext dc;
    GenericEventScript gfxLeaveScript{"execnow ui_animate options_graphics options_graphics_36 highlightOff 0"};
    GenericEventHandler gfxLeave{"leavefocus", &gfxLeaveScript, nullptr};
    GenericEventScript gameLeaveScript{"setLocalVarInt ui_highlight 0"};
    GenericEventHandler gameLeave{"leavefocus", &gameLeaveScript, nullptr};
    editFieldDef_s stockFovEdit{65.0f, 80.0f, 65.0f, 15.0f};
    focusItemDef_s stockFovFocus{};
    multiDef_s hudMulti{};
    focusItemDef_s hudFocus{};

    MockMenus() {
        graphics.window.name = "options_graphics";
        game.window.name = "options_game";
        stockFovFocus.focusTypeData.editField = &stockFovEdit;
        hudFocus.focusTypeData.multi = &hudMulti;

        // options_graphics: 1 preceding row (r_gamma) + 5-layer cg_fov_default row (slightly offset X to test normalization)
        std::vector<itemDef_s *> gitems;
        gitems.push_back(makeLayer(&graphics, 8, "options_graphics_35", -96.0f, 120.0f, 220.0f, 17.0f, 2, 2, 1, nullptr, "r_gamma"));
        gitems.push_back(makeLayer(&graphics, 0, nullptr, -96.0f, 139.0f, 220.0f, 17.0f, 2, 2, 1));
        gitems.push_back(makeLayer(&graphics, 1, nullptr, -96.0f, 139.0f, 220.0f, 17.0f, 2, 2, 1, "@PLATFORM_FOV_CAPS"));
        gitems.push_back(makeLayer(&graphics, 0, nullptr, -96.0f, 139.0f, 220.0f, 17.0f, 2, 2, 7));
        gitems.push_back(makeLayer(&graphics, 1, nullptr, -96.0f, 139.0f, 220.0f, 17.0f, 2, 2, 7, "@PLATFORM_FOV_CAPS"));
        itemDef_s *fovCtrl = makeLayer(&graphics, 8, "options_graphics_36", -96.0f, 139.0f, 220.0f, 17.0f, 2, 2, 1, nullptr, "cg_fov_default");
        fovCtrl->typeData.textDef->textTypeData.focusItemDef = &stockFovFocus;
        fovCtrl->onEvent = &gfxLeave;
        gitems.push_back(fovCtrl);
        graphics.itemCount = static_cast<int>(gitems.size());
        graphics.items = static_cast<itemDef_s **>(NX_UiMenuAlloc(&graphics, gitems.size() * sizeof(itemDef_s *)));
        std::memcpy(graphics.items, gitems.data(), gitems.size() * sizeof(itemDef_s *));

        // options_game: 5-layer hud_enable row at x=-92, y=-58
        std::vector<itemDef_s *> mitems;
        mitems.push_back(makeLayer(&game, 0, nullptr, -92.0f, -58.0f, 220.0f, 17.0f, 2, 2, 1));
        mitems.push_back(makeLayer(&game, 1, nullptr, -92.0f, -58.0f, 220.0f, 17.0f, 2, 2, 1, "@MENU_DRAW_HUD_CAPS"));
        mitems.push_back(makeLayer(&game, 0, nullptr, -92.0f, -58.0f, 220.0f, 17.0f, 2, 2, 7));
        mitems.push_back(makeLayer(&game, 1, nullptr, -92.0f, -58.0f, 220.0f, 17.0f, 2, 2, 7, "@MENU_DRAW_HUD_CAPS"));
        itemDef_s *hudCtrl = makeLayer(&game, 10, "options_game_24", -92.0f, -58.0f, 220.0f, 17.0f, 2, 2, 1, nullptr, "hud_enable");
        hudCtrl->typeData.textDef->textTypeData.focusItemDef = &hudFocus;
        hudCtrl->onEvent = &gameLeave;
        mitems.push_back(hudCtrl);
        game.itemCount = static_cast<int>(mitems.size());
        game.items = static_cast<itemDef_s **>(NX_UiMenuAlloc(&game, mitems.size() * sizeof(itemDef_s *)));
        std::memcpy(game.items, mitems.data(), mitems.size() * sizeof(itemDef_s *));

        dc.menus = {&graphics, &game};
    }
};

static void verifyPrepared(MockMenus &m, bool expectCamoToggles) {
    // 1. options_graphics must have NO cg_fov_default and NO cg_fovScale (only r_gamma remains)
    assert(NX_UiFindItemByDvar(&m.graphics, "cg_fov_default") == nullptr);
    assert(NX_UiFindItemByDvar(&m.graphics, "cg_fovScale") == nullptr);
    assert(NX_UiFindItemByDvar(&m.graphics, "r_gamma") != nullptr);
    assert(m.graphics.itemCount == 1);
    // Stock editFieldDef in graphics was not mutated
    assert(m.stockFovEdit.minVal == 65.0f && m.stockFovEdit.maxVal == 80.0f);

    // 2. options_game has hud_enable, cg_fov_default (55..130), cg_fovScale (0.8..2.0), and optionally 5 camo toggles
    const int expectedCount = 5 + 10 + (expectCamoToggles ? 25 : 0);
    assert(m.game.itemCount == expectedCount);

    std::vector<std::string> expectedDvars = {"hud_enable", "cg_fov_default", "cg_fovScale"};
    if (expectCamoToggles) {
        for (const auto &s : kAcSettings) expectedDvars.push_back(s.dvar);
    }
    std::vector<std::string> foundDvars;
    float prevY = -1e9f;
    const rectDef_s hudRect = NX_UiFindItemByDvar(&m.game, "hud_enable")->window.rectClient;
    for (int i = 0; i < m.game.itemCount; ++i) {
        itemDef_s *it = m.game.items[i];
        // ZMSaver column filter compatibility: every added row shares x, horzAlign, vertAlign with hud_enable
        assert(it->window.rectClient.x == hudRect.x);
        assert(it->window.rectClient.horzAlign == hudRect.horzAlign);
        assert(it->window.rectClient.vertAlign == hudRect.vertAlign);
        if (it->dvar) {
            foundDvars.push_back(it->dvar);
            assert(it->window.rectClient.y > prevY);
            prevY = it->window.rectClient.y;
        }
    }
    assert(foundDvars == expectedDvars);

    itemDef_s *fov = NX_UiFindItemByDvar(&m.game, "cg_fov_default");
    itemDef_s *scale = NX_UiFindItemByDvar(&m.game, "cg_fovScale");
    assert(fov && fov->type == 8 && !I_stricmp(fov->window.name, "options_game_fov"));
    assert(scale && scale->type == 8 && !I_stricmp(scale->window.name, "options_game_fov_scale"));
    assert(Item_GetEditFieldDef(fov)->minVal == 55.0f && Item_GetEditFieldDef(fov)->maxVal == 130.0f);
    assert(Item_GetEditFieldDef(scale)->minVal == 0.8f && Item_GetEditFieldDef(scale)->maxVal == 2.0f);
    // Cloned sliders adopted options_game leavefocus, not deleted options_graphics_36
    assert(fov->onEvent && fov->onEvent->script && std::strstr(fov->onEvent->script->action, "options_graphics_36") == nullptr);
    assert(scale->onEvent && scale->onEvent->script && std::strstr(scale->onEvent->script->action, "options_graphics_36") == nullptr);
}

static void verifyStockFovLiveSyncModel() {
    // Mirrors cg_main.cpp (CG_SetThirdPerson) + cg_camera.cpp (CG_GetViewFov) when !NX_Mod_AcFovEnabled()
    float cg_fov = 65.0f, cg_fov_default = 80.0f;
    bool cg_fov_default_modified = true; // e.g. loaded from config.cfg at boot
    bool thirdPerson = false;

    auto setThirdPerson = [&](bool tp) {
        thirdPerson = tp;
        cg_fov = tp ? 40.0f : cg_fov_default;
        cg_fov_default_modified = false;
    };
    auto getViewFov = [&]() {
        if (cg_fov_default_modified) {
            cg_fov_default_modified = false;
            if (!thirdPerson) cg_fov = cg_fov_default;
        }
        return cg_fov;
    };

    // 1. Map start / checkpoint restore: respawn sets default & clears modified, then script sets 45 -> preserved!
    setThirdPerson(false);
    assert(cg_fov == 80.0f && !cg_fov_default_modified);
    cg_fov = 45.0f; // WMD cockpit scripted FOV
    assert(getViewFov() == 45.0f);

    // 2. User moves FOV slider in Pause > Graphics -> takes effect immediately on next frame!
    cg_fov_default = 75.0f;
    cg_fov_default_modified = true;
    assert(getViewFov() == 75.0f && cg_fov == 75.0f && !cg_fov_default_modified);

    // 3. Third-person camera is not overwritten by first-person slider
    setThirdPerson(true);
    cg_fov_default = 80.0f;
    cg_fov_default_modified = true;
    assert(getViewFov() == 40.0f);
}

int main() {
    verifyStockFovLiveSyncModel();

    // Order A: options_graphics first, then options_game, plus idempotent re-calls
    {
        g_hasSettings = true; g_interopAllowed = true;
        MockMenus m;
        acPrepareSettingsMenu(&m.dc, &m.graphics);
        acPrepareSettingsMenu(&m.dc, &m.game);
        acPrepareSettingsMenu(&m.dc, &m.graphics);
        acPrepareSettingsMenu(&m.dc, &m.game);
        verifyPrepared(m, true);
    }

    // Order B: options_game first, then options_graphics, plus idempotent re-calls
    {
        g_hasSettings = true; g_interopAllowed = true;
        MockMenus m;
        acPrepareSettingsMenu(&m.dc, &m.game);
        acPrepareSettingsMenu(&m.dc, &m.graphics);
        acPrepareSettingsMenu(&m.dc, &m.game);
        acPrepareSettingsMenu(&m.dc, &m.graphics);
        verifyPrepared(m, true);
    }

    // Order C: custom mod disables Animated Camos textures -> FOV & FOV Scale still move to Game; 5 toggles omitted
    {
        g_hasSettings = true; g_interopAllowed = false;
        MockMenus m;
        acPrepareSettingsMenu(&m.dc, &m.graphics);
        acPrepareSettingsMenu(&m.dc, &m.game);
        verifyPrepared(m, false);
    }

    // Highlight resolution checks
    {
        itemDef_s it{};
        const char *choice = nullptr;
        it.window.name = "options_game_fov_hl";
        assert(acIsHiddenHighlight(&it, &choice) && !I_stricmp(choice, "options_game_fov"));
        it.window.name = "options_game_fov_scale_hl";
        assert(acIsHiddenHighlight(&it, &choice) && !I_stricmp(choice, "options_game_fov_scale"));
        it.window.name = "options_graphics_fov_scale_hl";
        assert(!acIsHiddenHighlight(&it, &choice));
        for (const auto &s : kAcSettings) {
            it.window.name = s.highlight;
            assert(acIsHiddenHighlight(&it, &choice) && !I_stricmp(choice, s.dvar));
        }
    }

    for (void *p : s_allocs) std::free(p);
    std::printf("PASS: Stock FOV live-sync & Animated Camos UI move (Graphics -> Game, both orders, interop, ZMSaver safe)\n");
    return 0;
}
'''
    src_path = out_dir / "fov_ac_ui_test.cpp"
    exe_path = out_dir / "fov_ac_ui_test.exe"
    src_path.write_text(fov_harness, encoding="utf-8")
    subprocess.run([compiler, "-std=c++20", "-O2", str(src_path), "-o", str(exe_path)], check=True)
    subprocess.run([str(exe_path)], check=True)


def test_real_elf_mod_loader(repo: Path, out_dir: Path, compiler: str) -> None:
    """Verify nx_mod_loader.cpp has no SHN_ABS __start__ bug and relocates real built ELFs cleanly."""
    loader_src = (repo / "src" / "nx" / "nx_mod_loader.cpp").read_text(encoding="utf-8")
    assert "__start__" not in loader_src, "nx_mod_loader.cpp must not reference SHN_ABS __start__"
    assert "svcQueryMemory(&textInfo" in loader_src, "nx_mod_loader.cpp must resolve mainBase via svcQueryMemory"
    assert "0x30444F4Du" in loader_src, "nx_mod_loader.cpp must resolve host .dynamic via MOD0"

    # Extract exact ELF structures + parseDynamic/lookupSymbol/applyRelr/applyRelaTable from nx_mod_loader.cpp
    start_idx = loader_src.index("struct Elf64Dyn")
    end_idx = loader_src.index("static uint8_t s_mainBuildId[20]")
    loader_core = loader_src[start_idx:end_idx]

    harness = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "nx/nx_mod_hooks.h"
#include "nx/nx_mod_loader.h"

extern "C" size_t NX_ModExports_Keep(void) { return 0; }

namespace {
''' + loader_core + r'''
} // namespace

struct Elf64Ehdr {
    uint8_t  e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version;
    uint64_t e_entry, e_phoff, e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
};
struct Elf64Phdr {
    uint32_t p_type, p_flags;
    uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
};
struct Elf64Shdr {
    uint32_t sh_name, sh_type;
    uint64_t sh_flags, sh_addr, sh_offset, sh_size;
    uint32_t sh_link, sh_info;
    uint64_t sh_addralign, sh_entsize;
};

struct LoadedElf {
    std::vector<uint8_t> mem;
    uint64_t textEnd = 0;
    uint8_t buildId[20] = {};
    bool hasBuildId = false;
    uintptr_t base() const { return reinterpret_cast<uintptr_t>(mem.data()); }
    size_t size() const { return mem.size(); }
};

static LoadedElf loadElfImage(const std::string &path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    assert(f && "failed to open ELF");
    const size_t sz = static_cast<size_t>(f.tellg());
    f.seekg(0);
    std::vector<uint8_t> raw(sz);
    assert(f.read(reinterpret_cast<char *>(raw.data()), sz));

    Elf64Ehdr eh{};
    std::memcpy(&eh, raw.data(), sizeof(eh));
    assert(std::memcmp(eh.e_ident, "\x7f""ELF", 4) == 0);

    uint64_t maxEnd = 0;
    LoadedElf out;
    for (uint16_t i = 0; i < eh.e_phnum; ++i) {
        Elf64Phdr ph{};
        std::memcpy(&ph, raw.data() + eh.e_phoff + i * eh.e_phentsize, sizeof(ph));
        if (ph.p_type != 1 /* PT_LOAD */) continue;
        if (ph.p_vaddr + ph.p_memsz > maxEnd) maxEnd = ph.p_vaddr + ph.p_memsz;
        if ((ph.p_flags & 1u) && ph.p_vaddr == 0) out.textEnd = ph.p_memsz;
    }
    assert(maxEnd > 0);
    out.mem.assign(static_cast<size_t>(maxEnd), 0);
    for (uint16_t i = 0; i < eh.e_phnum; ++i) {
        Elf64Phdr ph{};
        std::memcpy(&ph, raw.data() + eh.e_phoff + i * eh.e_phentsize, sizeof(ph));
        if (ph.p_type != 1) continue;
        assert(ph.p_offset + ph.p_filesz <= raw.size());
        std::memcpy(out.mem.data() + ph.p_vaddr, raw.data() + ph.p_offset, static_cast<size_t>(ph.p_filesz));
    }

    // Extract NT_GNU_BUILD_ID from SHT_NOTE section
    for (uint16_t i = 0; i < eh.e_shnum; ++i) {
        Elf64Shdr sh{};
        std::memcpy(&sh, raw.data() + eh.e_shoff + i * eh.e_shentsize, sizeof(sh));
        if (sh.sh_type == 7 /* SHT_NOTE */ && sh.sh_size >= 36 && sh.sh_offset + sh.sh_size <= raw.size()) {
            const uint8_t *p = raw.data() + sh.sh_offset;
            uint32_t namesz = 0, descsz = 0, type = 0;
            std::memcpy(&namesz, p + 0, 4);
            std::memcpy(&descsz, p + 4, 4);
            std::memcpy(&type,   p + 8, 4);
            if (namesz == 4 && descsz == 20 && type == 3 && std::memcmp(p + 12, "GNU\0", 4) == 0) {
                std::memcpy(out.buildId, p + 16, 20);
                out.hasBuildId = true;
                break;
            }
        }
    }
    return out;
}

static size_t verifyRelocTable(const LoadedElf &mainImg, const LoadedElf &modImg,
                               const DynTableInfo &modDyn, const Elf64Rela *tbl, size_t sz) {
    if (!tbl || sz == 0) return 0;
    const size_t n = sz / sizeof(Elf64Rela);
    const uintptr_t mainLo = mainImg.base(), mainHi = mainLo + mainImg.size();
    const uintptr_t modLo  = modImg.base(),  modHi  = modLo  + modImg.size();
    for (size_t i = 0; i < n; ++i) {
        const Elf64Rela &r = tbl[i];
        const uint32_t type = static_cast<uint32_t>(r.r_info & 0xFFFFFFFFu);
        const uint32_t symIdx = static_cast<uint32_t>(r.r_info >> 32);
        const uint64_t val = *reinterpret_cast<const uint64_t *>(modLo + r.r_offset);
        if (type == kRAarch64Relative) {
            assert(val >= modLo && val <= modHi);
        } else {
            const Elf64Sym &sym = modDyn.symtab[symIdx];
            const bool isWeak = (sym.st_info >> 4) == 2;
            if (val == 0) {
                assert(isWeak);
            } else {
                const bool inMain = (val >= mainLo && val < mainHi);
                const bool inMod  = (val >= modLo  && val < modHi);
                assert(inMain || inMod);
            }
        }
    }
    return n;
}

static void verifyPair(const std::string &mainElfPath, const std::string &subsdkElfPath,
                       uint32_t expectedMode, const char *label) {
    LoadedElf mainImg = loadElfImage(mainElfPath);
    assert(mainImg.hasBuildId);
    const uintptr_t mainBase = mainImg.base();
    assert(mainBase != 0);

    // Resolve main .dynamic via MOD0 (identical to NX_ModLoader_Init on Switch)
    uint32_t mod0Off = 0;
    std::memcpy(&mod0Off, mainImg.mem.data() + 4, 4);
    assert(mod0Off >= 8 && mod0Off + sizeof(Mod0Header) <= mainImg.textEnd);
    const auto *mod0 = reinterpret_cast<const Mod0Header *>(mainBase + mod0Off);
    assert(mod0->magic == 0x30444F4Du && mod0->dynamicOff != 0);
    const auto *hostDynPtr = reinterpret_cast<const Elf64Dyn *>(
        reinterpret_cast<const uint8_t *>(mod0) + mod0->dynamicOff);

    DynTableInfo hostDyn{};
    assert(parseDynamic(mainBase, hostDynPtr, hostDyn));
    const uintptr_t mainLo = mainBase, mainHi = mainBase + mainImg.size();
    assert(reinterpret_cast<uintptr_t>(hostDyn.symtab) >= mainLo && reinterpret_cast<uintptr_t>(hostDyn.symtab) < mainHi);
    assert(reinterpret_cast<uintptr_t>(hostDyn.strtab) >= mainLo && reinterpret_cast<uintptr_t>(hostDyn.strtab) < mainHi);
    assert(reinterpret_cast<uintptr_t>(hostDyn.gnuHash) >= mainLo && reinterpret_cast<uintptr_t>(hostDyn.gnuHash) < mainHi);

    // Verify parseDynamic also handles pre-relocated pointer values idempotently
    std::vector<Elf64Dyn> preRelocDyn;
    for (const Elf64Dyn *d = hostDynPtr; ; ++d) {
        Elf64Dyn c = *d;
        if (c.d_tag == kDtSymTab || c.d_tag == kDtStrTab || c.d_tag == kDtGnuHash || c.d_tag == kDtHash)
            c.d_val += mainBase;
        preRelocDyn.push_back(c);
        if (c.d_tag == kDtNull) break;
    }
    DynTableInfo hostDyn2{};
    assert(parseDynamic(mainBase, preRelocDyn.data(), hostDyn2));
    assert(hostDyn2.symtab == hostDyn.symtab && hostDyn2.strtab == hostDyn.strtab && hostDyn2.gnuHash == hostDyn.gnuHash);

    // Load subsdk at a distinct non-zero base and run full validation + relocation
    LoadedElf modImg = loadElfImage(subsdkElfPath);
    const uintptr_t modBase = modImg.base();
    assert(modBase != 0 && modBase != mainBase);

    char err[192] = {};
    assert(NX_ModLoader_ValidateHeader(modImg.mem.data(), expectedMode, mainImg.buildId, err, sizeof(err)));

    const auto *hdr = reinterpret_cast<const T5NxModHeader *>(modBase + 0x40);
    const auto *modDynPtr = reinterpret_cast<const Elf64Dyn *>(modBase + hdr->dynamicOffset);
    DynTableInfo modDyn{};
    assert(parseDynamic(modBase, modDynPtr, modDyn));
    assert(applyRelr(modBase, modDyn.relr, modDyn.relrSz));
    assert(applyRelaTable(hostDyn, modDyn, modDyn.rela, modDyn.relaSz, label));
    assert(applyRelaTable(hostDyn, modDyn, modDyn.jmprel, modDyn.jmprelSz, label));

    const size_t relaCnt = verifyRelocTable(mainImg, modImg, modDyn, modDyn.rela, modDyn.relaSz);
    const size_t jmpCnt  = verifyRelocTable(mainImg, modImg, modDyn, modDyn.jmprel, modDyn.jmprelSz);
    assert(relaCnt + jmpCnt > 0);

    // Verify relocated .init_array function pointers fall inside subsdk .text
    for (uint64_t off = hdr->initArrayStart; off + 8 <= hdr->initArrayEnd; off += 8) {
        const uint64_t fn = *reinterpret_cast<const uint64_t *>(modBase + off);
        assert(fn >= modBase && fn < modBase + modImg.textEnd);
    }

    std::printf("  OK %s: MOD0+parseDynamic+reloc verified (%zu rela + %zu jmprel, init=%llu bytes)\n",
                label, relaCnt, jmpCnt, (unsigned long long)(hdr->initArrayEnd - hdr->initArrayStart));
}

int main(int argc, char **argv) {
    assert(argc == 6);
    verifyPair(argv[1], argv[3], T5_NX_TARGET_SP, "SP subsdk0 (AnimatedCamos)");
    verifyPair(argv[1], argv[4], T5_NX_TARGET_SP, "SP subsdk1 (ZMSaver)");
    verifyPair(argv[2], argv[5], T5_NX_TARGET_MP, "MP subsdk0 (AnimatedCamos)");
    std::printf("PASS: Real-ELF dynamic mod loader relocation simulation (SP subsdk0/subsdk1 + MP subsdk0)\n");
    return 0;
}
'''
    sp_elf = repo / "build-nx" / "NX-build" / "sp" / "KisakBlack.elf"
    mp_elf = repo / "build-nx" / "NX-build" / "mp" / "KisakBlack.elf"
    s0_sp  = repo / "build-nx" / "out" / "subsdk" / "sp" / "subsdk0_sp.elf"
    s1_sp  = repo / "build-nx" / "out" / "subsdk" / "sp" / "subsdk1_sp.elf"
    s0_mp  = repo / "build-nx" / "out" / "subsdk" / "mp" / "subsdk0_mp.elf"
    if not all(p.is_file() for p in (sp_elf, mp_elf, s0_sp, s1_sp, s0_mp)):
        print("SKIP: Real-ELF mod loader simulation (built ELFs not all present)")
        return

    src_path = out_dir / "real_elf_mod_loader_test.cpp"
    exe_path = out_dir / "real_elf_mod_loader_test.exe"
    src_path.write_text(harness, encoding="utf-8")
    subprocess.run([
        compiler, "-std=c++20", "-O2", "-D_CRT_SECURE_NO_WARNINGS",
        "-I" + str(repo / "src"),
        str(src_path),
        str(repo / "src" / "nx" / "nx_mod_loader.cpp"),
        "-o", str(exe_path),
    ], check=True)
    subprocess.run([str(exe_path), str(sp_elf), str(mp_elf), str(s0_sp), str(s1_sp), str(s0_mp)], check=True)


def test_zmsaver_settings_destination(repo: Path) -> None:
    """Verify UI_NX_SettingsDestination and UI_NX_SettingsCategoryMenu recognize ZMSaver's options_zmsaver page."""
    ui_src = (repo / "src" / "ui" / "ui_shared.cpp").read_text(encoding="utf-8")
    cat_start = ui_src.index("static const char *UI_NX_SettingsCategoryMenu(")
    cat_end = ui_src.index("\n}\n", cat_start)
    cat_body = ui_src[cat_start:cat_end]
    assert "NX_Mod_UiIsCustomSettingsPage(menu)" in cat_body

    dst_start = ui_src.index("static const char *UI_NX_SettingsDestination(")
    dst_end = ui_src.index("\n}\n", dst_start)
    dst_body = ui_src[dst_start:dst_end]
    assert "NX_Mod_UiIsSyntheticCategory(item)" in dst_body
    assert '"options_zmsaver"' in dst_body
    print("PASS: ZMSaver settings destination & custom page hooks (UI_NX_SettingsDestination -> options_zmsaver)")


def main() -> int:
    default_cc = (
        shutil.which("clang++")
        or shutil.which("g++")
        or r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang++.exe"
    )
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=default_cc)
    args = parser.parse_args()

    repo = Path(__file__).resolve().parents[3]
    with tempfile.TemporaryDirectory(prefix="t5nx_subsys_test_") as tmp_root:
        out_dir = Path(tmp_root)
        harness = out_dir / "harness.cpp"
        exe = out_dir / "test_nsp_subsystems.exe"
        harness.write_text(HARNESS_CPP, encoding="utf-8")

        # Build a synthetic multi-block test file: LZ4 block + 64 KiB zeros + incompressible PRNG block + tail
        orig_bin = out_dir / "sample.bin"
        lz4_bin = out_dir / "sample.bin.lz4"
        rng = bytearray()
        s = 0x12345678
        for _ in range(65536):
            s = (1664525 * s + 1013904223) & 0xFFFFFFFF
            rng.append((s >> 24) & 0xFF)
        payload = (b"OpenBLOPS-NX LZ4 VFS TEST BLOCK! " * 2048)[:65536] + (b"\x00" * 65536) + bytes(rng) + (b"TAIL_PATTERN_" * 100)
        orig_bin.write_bytes(payload)

        nsppack = repo / "tools" / "nx" / "nsppack" / "nsppack.exe"
        subprocess.run([str(nsppack), "compress-override", "--in", str(orig_bin), "--out", str(lz4_bin)], check=True)

        sources = [
            str(harness),
            str(repo / "src" / "nx" / "nx_lz4_vfs.cpp"),
            str(repo / "src" / "nx" / "nx_profile.cpp"),
            str(repo / "src" / "nx" / "nx_mod_interop.cpp"),
            str(repo / "src" / "nx" / "nx_mod_loader.cpp"),
            str(repo / "src" / "nx" / "nx_mod_hooks.cpp"),
        ]
        cmd = [
            args.compiler, "-std=c++20", "-O2", "-D_CRT_SECURE_NO_WARNINGS", "-DNX_MOD_INTEROP_HOST_TEST",
            "-I" + str(repo / "src"),
            *sources,
            "-o", str(exe),
        ]
        subprocess.run(cmd, check=True)

        mods_dir = repo / "assets" / "mods"
        if not mods_dir.is_dir():
            alt_mods = repo.parents[1] / "BO1-Tools" / "bo1-pc-mods"
            mods_dir = alt_mods if alt_mods.is_dir() else (out_dir / "empty_mods")
            mods_dir.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=out_dir) as scratch:
            subprocess.run([str(exe), str(orig_bin), str(lz4_bin), str(mods_dir), scratch], check=True)
        test_kbzz_pipeline(repo, out_dir)
        test_compress_override_routing(repo, out_dir)
        test_split_nsp_layouts(repo, out_dir)
        test_fov_and_ac_ui(repo, out_dir, args.compiler)
        test_zmsaver_settings_destination(repo)
        # Regression checks for v1.2.0 audit fixes + loose-GSC coexistence
        db_kbz_src = (repo / "src" / "database" / "db_kbz.cpp").read_text(encoding="utf-8")
        assert "if (!besideFirst && NX_Mod_AcSkipZone(zoneName))" in db_kbz_src, "db_kbz.cpp must guard NX_Mod_AcSkipZone with !besideFirst"
        hooks_src = (repo / "src" / "nx" / "nx_mod_hooks.cpp").read_text(encoding="utf-8")
        zp_block = hooks_src[hooks_src.index("NX_Mod_AcZoneProfile("):hooks_src.index("NX_Mod_AcAllowSearchPath(")]
        assert "NX_Mod_AcActive()" not in zp_block and "g_nxModHost.ac.zoneProfile(zoneName)" in zp_block, "NX_Mod_AcZoneProfile must delegate even when AC is disabled by a mod"
        exports_list = (repo / "tools" / "nx" / "subsdk" / "main_exports.list").read_text(encoding="utf-8")
        exports_cpp = (repo / "src" / "nx" / "nx_mod_exports.cpp").read_text(encoding="utf-8")
        zms_sp_src = (repo / "ZMSaver-NSO" / "src" / "game_mp" / "g_zmsaver_sp.cpp").read_text(encoding="utf-8")
        assert "T5_Pluto_HasActiveScripts;" in exports_list and "&T5_Pluto_HasActiveScripts" in exports_cpp
        assert "T5_Pluto_HasActiveScripts()" in zms_sp_src
        print("PASS: v1.2.0 mod-interop audit guards (!besideFirst, AcZoneProfile delegation, T5_Pluto_HasActiveScripts export & ZMSaver gating)")
        test_real_elf_mod_loader(repo, out_dir, args.compiler)
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
