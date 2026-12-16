// nsppack -- Native Win64 Multi-Title 3-NCA Horizon 12.0+ LZ4 RomFS NSP Packer,
// Verifier, and OPLZ Seekable Override Compressor for OpenBLOPS-NX.
//
// Commands:
//   nsppack pack --platform switch1|switch2 --keys <prod.keys>
//                --sp-nso <sp.nso> --mp-nso <mp.nso>
//                --sp-icon <sp.jpg> --mp-icon <mp.jpg>
//                --assets-dir <dir> --out <output.nsp>
//                [--work-dir <tmp>] [--threads <N>] [--lz4-chain <N>] [--version <1.1.1>]
//   nsppack verify --keys <prod.keys> --nsp <file.nsp> [--sample-files <N>]
//   nsppack compress-override --in <file> --out <file.lz4> [--lz4-chain <N>]

#include "crypto.h"
#include "formats.h"
#include "lz4.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#ifdef _MSC_VER
#pragma comment(lib, "bcrypt.lib")
#endif
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace nsppack;

namespace {

// Polite default worker count: uses ~75% of logical cores capped at 12 so the PC
// stays responsive and RAM remains strictly bounded (override with --threads N).
int defaultWorkerThreads() {
    int hw = (int)std::thread::hardware_concurrency();
    if (hw <= 0) hw = 4;
    return std::clamp((hw * 3) / 4, 2, 12);
}

// Persistent lightweight thread pool (eliminates thousands of per-batch thread spawns).
class ThreadPool {
public:
    explicit ThreadPool(int numThreads) {
        int n = std::max(1, numThreads);
        workers_.reserve((size_t)n);
        for (int w = 0; w < n; ++w) {
            workers_.emplace_back([this, w]() { workerLoop(w); });
        }
    }
    ~ThreadPool() {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            stop_ = true;
            ++gen_;
        }
        cvStart_.notify_all();
        for (auto &t : workers_) if (t.joinable()) t.join();
    }

    int size() const { return (int)workers_.size(); }

    // Runs fn(workerId, index) for index in [0, count) using atomic dynamic stealing.
    template <typename Fn>
    void parallelFor(size_t count, Fn &&fn) {
        if (count == 0) return;
        if (workers_.size() <= 1 || count == 1) {
            for (size_t i = 0; i < count; ++i) fn(0, i);
            return;
        }
        std::function<void(int)> task = [&](int wid) {
            while (true) {
                size_t i = nextIdx_.fetch_add(1, std::memory_order_relaxed);
                if (i >= count) break;
                fn(wid, i);
            }
        };
        runWorkers(task);
    }

    // Runs fn(workerId, start, end) partitioning [0, count) into contiguous ranges.
    template <typename Fn>
    void parallelRanges(size_t count, Fn &&fn) {
        if (count == 0) return;
        const size_t nW = workers_.size();
        if (nW <= 1 || count < 4) {
            fn(0, 0, count);
            return;
        }
        std::function<void(int)> task = [&](int wid) {
            const size_t a = (count * (size_t)wid) / nW;
            const size_t b = (count * (size_t)(wid + 1)) / nW;
            if (a < b) fn(wid, a, b);
        };
        runWorkers(task);
    }

private:
    void runWorkers(std::function<void(int)> &task) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            nextIdx_.store(0, std::memory_order_relaxed);
            curTask_ = &task;
            pending_ = workers_.size();
            ++gen_;
        }
        cvStart_.notify_all();
        std::unique_lock<std::mutex> lk(mtx_);
        cvDone_.wait(lk, [&]() { return pending_ == 0; });
        curTask_ = nullptr;
    }

    void workerLoop(int wid) {
        u64 seenGen = 0;
        for (;;) {
            std::function<void(int)> *taskPtr = nullptr;
            {
                std::unique_lock<std::mutex> lk(mtx_);
                cvStart_.wait(lk, [&]() { return gen_ != seenGen; });
                seenGen = gen_;
                if (stop_) return;
                taskPtr = curTask_;
            }
            if (taskPtr) (*taskPtr)(wid);
            {
                std::lock_guard<std::mutex> lk(mtx_);
                if (--pending_ == 0) cvDone_.notify_one();
            }
        }
    }

    std::vector<std::thread> workers_;
    std::mutex mtx_;
    std::condition_variable cvStart_;
    std::condition_variable cvDone_;
    std::atomic<size_t> nextIdx_{0};
    std::function<void(int)> *curTask_ = nullptr;
    size_t pending_ = 0;
    u64 gen_ = 0;
    bool stop_ = false;
};

constexpr u64 kSw1SpTid        = 0x0100B01015000000ull;
constexpr u64 kSw1MpTid        = 0x0100B01015002000ull;
constexpr u64 kSw2SpTid        = 0x0100B01025000000ull;
constexpr u64 kSw2MpTid        = 0x0100B01025002000ull;
// Unified console-agnostic Shared Assets DLC Title ID & cross-console FAC COI range
constexpr u64 kSharedAocBaseId = 0x0100B01015001000ull;
constexpr u64 kSharedAocDlcId  = 0x0100B01015001001ull;
constexpr u64 kSharedCoiMin    = 0x0100B01015000000ull;
constexpr u64 kSharedCoiMax    = 0x0100B01025002FFFull;

constexpr u32 kLz4BlockSize      = 0x10000u; // 64 KiB Horizon LZ4 & OPLZ block size
constexpr int kPhysAlign         = 0x10;
constexpr int kMaxStoredRun      = 0x1000000; // 16 MiB
constexpr u64 kFirstSectionStart = 0x4000ull; // Retail NCA3 / HacBrewPackLZ / NSZ / Eden standard
constexpr u32 kSdkAddonVersion   = 0x000C1100u; // SDK 0.12.17.0 (HacBrewPackLZ Horizon 12.0+ default)

constexpr u8 kNcaTypeProgram    = 0;
constexpr u8 kNcaTypeMeta       = 1;
constexpr u8 kNcaTypeControl    = 2;
constexpr u8 kNcaTypeData       = 4;
constexpr u8 kNcaTypePublicData = 5;

#ifdef _WIN32
bool verifyRsa2048PssSha256(const u8 modulus[256], const u8 *msg, size_t msgLen, const u8 sig[256]) {
    auto sha = Sha256::hash(msg, msgLen);
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    bool ok = false;
    do {
        if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0) break;
        const u8 pubExp[3] = { 0x01, 0x00, 0x01 };
        std::vector<u8> blob(sizeof(BCRYPT_RSAKEY_BLOB) + sizeof(pubExp) + 256, 0);
        auto *hdr = reinterpret_cast<BCRYPT_RSAKEY_BLOB *>(blob.data());
        hdr->Magic = BCRYPT_RSAPUBLIC_MAGIC;
        hdr->BitLength = 2048;
        hdr->cbPublicExp = sizeof(pubExp);
        hdr->cbModulus = 256;
        std::memcpy(blob.data() + sizeof(BCRYPT_RSAKEY_BLOB), pubExp, sizeof(pubExp));
        std::memcpy(blob.data() + sizeof(BCRYPT_RSAKEY_BLOB) + sizeof(pubExp), modulus, 256);
        if (BCryptImportKeyPair(hAlg, nullptr, BCRYPT_RSAPUBLIC_BLOB, &hKey, blob.data(), (ULONG)blob.size(), 0) != 0)
            break;
        BCRYPT_PSS_PADDING_INFO pssInfo{};
        pssInfo.pszAlgId = BCRYPT_SHA256_ALGORITHM;
        pssInfo.cbSalt = 32;
        NTSTATUS st = BCryptVerifySignature(hKey, &pssInfo, sha.data(), 32,
                                            const_cast<PUCHAR>(sig), 256, BCRYPT_PAD_PSS);
        ok = (st == 0);
    } while (false);
    if (hKey) BCryptDestroyKey(hKey);
    if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
    return ok;
}

struct Rsa2048KeyPair {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    std::array<u8, 256> modulus{};

    Rsa2048KeyPair() {
        if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0)
            throw std::runtime_error("BCryptOpenAlgorithmProvider(RSA) failed");
        if (BCryptGenerateKeyPair(hAlg, &hKey, 2048, 0) != 0)
            throw std::runtime_error("BCryptGenerateKeyPair(2048) failed");
        if (BCryptFinalizeKeyPair(hKey, 0) != 0)
            throw std::runtime_error("BCryptFinalizeKeyPair failed");
        ULONG blobSz = 0;
        if (BCryptExportKey(hKey, nullptr, BCRYPT_RSAPUBLIC_BLOB, nullptr, 0, &blobSz, 0) != 0 || blobSz < sizeof(BCRYPT_RSAKEY_BLOB) + 256)
            throw std::runtime_error("BCryptExportKey(RSAPUBLIC_BLOB size) failed");
        std::vector<u8> blob(blobSz);
        if (BCryptExportKey(hKey, nullptr, BCRYPT_RSAPUBLIC_BLOB, blob.data(), blobSz, &blobSz, 0) != 0)
            throw std::runtime_error("BCryptExportKey(RSAPUBLIC_BLOB) failed");
        auto *hdr = reinterpret_cast<const BCRYPT_RSAKEY_BLOB *>(blob.data());
        if (hdr->Magic != BCRYPT_RSAPUBLIC_MAGIC || hdr->cbModulus != 256 || hdr->cbPublicExp != 3)
            throw std::runtime_error("Unexpected RSA public blob layout");
        const u8 *expPtr = blob.data() + sizeof(BCRYPT_RSAKEY_BLOB);
        if (expPtr[0] != 0x01 || expPtr[1] != 0x00 || expPtr[2] != 0x01)
            throw std::runtime_error("Unexpected RSA public exponent (expected 65537)");
        std::memcpy(modulus.data(), expPtr + hdr->cbPublicExp, 256);
    }
    ~Rsa2048KeyPair() {
        if (hKey) BCryptDestroyKey(hKey);
        if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    Rsa2048KeyPair(const Rsa2048KeyPair &) = delete;
    Rsa2048KeyPair &operator=(const Rsa2048KeyPair &) = delete;

    void signPssSha256(const u8 *msg, size_t msgLen, u8 sigOut[256]) const {
        auto sha = Sha256::hash(msg, msgLen);
        BCRYPT_PSS_PADDING_INFO pssInfo{};
        pssInfo.pszAlgId = BCRYPT_SHA256_ALGORITHM;
        pssInfo.cbSalt = 32;
        ULONG outLen = 0;
        if (BCryptSignHash(hKey, &pssInfo, sha.data(), 32, sigOut, 256, &outLen, BCRYPT_PAD_PSS) != 0 || outLen != 256)
            throw std::runtime_error("BCryptSignHash(RSA-PSS SHA-256) failed");
        if (!verifyRsa2048PssSha256(modulus.data(), msg, msgLen, sigOut))
            throw std::runtime_error("RSA-PSS self-verification failed immediately after signing");
    }
};
#else
bool verifyRsa2048PssSha256(const u8[256], const u8 *, size_t, const u8[256]) { return true; }
struct Rsa2048KeyPair {
    std::array<u8, 256> modulus{};
    void signPssSha256(const u8 *, size_t, u8 sigOut[256]) const { std::memset(sigOut, 0, 256); }
};
#endif

void encryptKeyAreaCtr(const Aes128 &aesKak, const std::array<u8, 16> &ctrKey, u8 dstKeyArea64[0x40]) {
    u8 plain[0x40] = {};
    std::memcpy(plain + 0x20, ctrKey.data(), 16);
    for (int slot = 0; slot < 4; ++slot)
        aesKak.encryptBlock(plain + slot * 16, dstKeyArea64 + slot * 16);
}

std::vector<u8> readFileAll(const fs::path &path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("Cannot open file: " + path.string());
    auto sz = f.tellg();
    if (sz < 0) throw std::runtime_error("Cannot stat file: " + path.string());
    std::vector<u8> buf((size_t)sz);
    f.seekg(0);
    if (sz > 0 && !f.read(reinterpret_cast<char *>(buf.data()), sz))
        throw std::runtime_error("Read failed: " + path.string());
    return buf;
}

std::array<u8, 16> deterministicCtrKey(u64 titleId, u8 contentType) {
    u8 seed[16] = {};
    std::memcpy(seed, "T5NXKEY1", 8);
    wr64(seed + 8, titleId ^ ((u64)contentType << 56));
    auto h = Sha256::hash(seed, sizeof(seed));
    std::array<u8, 16> k{};
    std::memcpy(k.data(), h.data(), 16);
    return k;
}

// Build a PFS0 NCA section (Layer 0 SHA-256 hash table + Layer 1 PFS0 data),
// returning plaintext padded to 0x200 and filling FSHeader[0x00..0x200].
std::vector<u8> buildPfs0Section(const std::vector<u8> &pfs0Data, u8 fsHdr[0x200], u32 hashBlockSize = 0x10000u) {
    const u64 blockCount = pfs0Data.empty() ? 1 : (pfs0Data.size() + hashBlockSize - 1) / hashBlockSize;
    const u64 hashTableSize = blockCount * 32ull;
    const u64 pfs0Offset = hashTableSize + (0x200ull - (hashTableSize % 0x200ull));
    const u64 totalSize = alignUp(pfs0Offset + pfs0Data.size(), 0x200);

    std::vector<u8> sec((size_t)totalSize, 0);
    if (!pfs0Data.empty())
        std::memcpy(sec.data() + pfs0Offset, pfs0Data.data(), pfs0Data.size());

    for (u64 b = 0; b < blockCount; ++b) {
        u64 off = b * hashBlockSize;
        size_t len = (size_t)std::min<u64>(hashBlockSize, pfs0Data.size() > off ? pfs0Data.size() - off : 0);
        auto h = Sha256::hash(sec.data() + pfs0Offset + off, len);
        std::memcpy(sec.data() + b * 32, h.data(), 32);
    }
    auto masterHash = Sha256::hash(sec.data(), (size_t)hashTableSize);

    std::memset(fsHdr, 0, 0x200);
    wr16(fsHdr + 0x00, 2); // version
    fsHdr[0x02] = 1;       // fsType = PFS0
    fsHdr[0x03] = 2;       // hashType = HierarchicalSha256
    fsHdr[0x04] = 3;       // encryptionType = AesCtr
    std::memcpy(fsHdr + 0x08, masterHash.data(), 32);
    wr32(fsHdr + 0x28, hashBlockSize);
    wr32(fsHdr + 0x2C, 2); // layerCount
    wr64(fsHdr + 0x30, 0);
    wr64(fsHdr + 0x38, hashTableSize);
    wr64(fsHdr + 0x40, pfs0Offset);
    wr64(fsHdr + 0x48, pfs0Data.size());
    wr64(fsHdr + 0x140, 0); // upperIv = 0 (matches hacBrewPack / HacBrewPackLZ)
    return sec;
}

// Build an uncompressed RomFS NCA section (IVFC levels 0..4 followed by RomFS data).
std::vector<u8> buildUncompressedRomFsSection(const std::vector<RomFsSourceFile> &files, u8 fsHdr[0x200]) {
    auto plan = buildRomFsPlan(files);
    std::vector<u8> romfs((size_t)plan.totalVirtualSize, 0);
    std::memcpy(romfs.data(), plan.headerAndTables.data(), plan.headerAndTables.size());
    for (const auto &f : plan.files) {
        if (f.size == 0) continue;
        if (!f.diskPath.empty()) {
            auto bytes = readFileAll(f.diskPath);
            std::memcpy(romfs.data() + plan.fileDataOff + f.romfsDataOff, bytes.data(), std::min<size_t>(bytes.size(), (size_t)f.size));
        } else if (!f.memData.empty()) {
            std::memcpy(romfs.data() + plan.fileDataOff + f.romfsDataOff, f.memData.data(), std::min<size_t>(f.memData.size(), (size_t)f.size));
        }
    }

    IvfcBuilder ivfc;
    ivfc.add(romfs.data(), romfs.size());
    auto res = ivfc.finish((i64)romfs.size(), false); // hash levels first, then data

    const u64 totalSize = alignUp(res.hashLevels.size() + romfs.size(), 0x200);
    std::vector<u8> sec((size_t)totalSize, 0);
    std::memcpy(sec.data(), res.hashLevels.data(), res.hashLevels.size());
    std::memcpy(sec.data() + res.hashLevels.size(), romfs.data(), romfs.size());

    std::memset(fsHdr, 0, 0x200);
    wr16(fsHdr + 0x00, 2);
    fsHdr[0x02] = 0; // RomFS
    fsHdr[0x03] = 3; // IVFC
    fsHdr[0x04] = 3; // AesCtr
    IvfcBuilder::writeIvfcHeader(fsHdr, res);
    wr64(fsHdr + 0x140, 0); // upperIv = 0
    return sec;
}

struct BuiltNcaInfo {
    std::string path;
    std::string filename; // <32hex>.nca or <32hex>.cnmt.nca
    std::array<u8, 32> sha256{};
    u64 size = 0;
};

// Assemble an in-memory multi-section NCA (Program, Control, or Meta) and write it to workDir.
BuiltNcaInfo writeSmallNca(
    const Keyset &ks,
    u64 titleId,
    u8 contentType, // 0=Program, 1=Meta, 2=Control
    const std::vector<std::pair<std::vector<u8>, std::array<u8, 0x200>>> &sections,
    const std::string &workDir,
    bool isCnmtMeta,
    const Rsa2048KeyPair *sig2Signer = nullptr)
{
    auto ctrKey = deterministicCtrKey(titleId, contentType);
    Aes128 aesCtr(ctrKey.data());
    Aes128 aesKak(ks.kakApp.at(0).data());
    AesXtsNintendo xts(ks.headerKey.data());

    u64 curOff = kFirstSectionStart;
    std::vector<u64> secOffs;
    for (const auto &s : sections) {
        secOffs.push_back(curOff);
        curOff += alignUp(s.first.size(), 0x200);
    }
    const u64 ncaSize = curOff;

    std::vector<u8> hdr(kFirstSectionStart, 0);
    std::memcpy(hdr.data() + 0x200, "NCA3", 4);
    hdr[0x204] = 0; // Download
    hdr[0x205] = contentType;
    hdr[0x206] = 0; // cryptoType 0 (keyGeneration 1 -> key_area_key_application_00)
    hdr[0x207] = 0; // keyIndex Application
    wr64(hdr.data() + 0x208, ncaSize);
    wr64(hdr.data() + 0x210, titleId);
    wr32(hdr.data() + 0x218, 0);
    wr32(hdr.data() + 0x21C, kSdkAddonVersion);
    hdr[0x220] = 0; // cryptoType2

    // Encrypt full 0x40-byte keyArea (slots 0,1,3=0; slot 2=ctrKey) with key_area_key_application_00
    encryptKeyAreaCtr(aesKak, ctrKey, hdr.data() + 0x300);

    for (size_t i = 0; i < sections.size(); ++i) {
        const u64 start = secOffs[i];
        const u64 end = start + alignUp(sections[i].first.size(), 0x200);
        u8 *ent = hdr.data() + 0x240 + i * 16;
        wr32(ent + 0, (u32)(start / 0x200));
        wr32(ent + 4, (u32)(end / 0x200));
        wr32(ent + 8, 1);
        wr32(ent + 12, 0);

        std::memcpy(hdr.data() + 0x400 + i * 0x200, sections[i].second.data(), 0x200);
        auto fh = Sha256::hash(sections[i].second.data(), 0x200);
        std::memcpy(hdr.data() + 0x280 + i * 32, fh.data(), 32);
    }

    // Sign Program NCA header_sign_2 (hdr[0x100..0x200]) over hdr[0x200..0x400] using ACID RSA-2048 key
    if (sig2Signer) {
        sig2Signer->signPssSha256(hdr.data() + 0x200, 0x200, hdr.data() + 0x100);
    }

    // Only the first 0xC00 bytes are XTS-encrypted; 0xC00..0x4000 remain zeros.
    xts.encryptHeader(hdr.data(), 0xC00, 0);

    // Hash full NCA while writing to temp file, then rename to <ncaId>.nca
    std::string tmpPath = workDir + "/tmp_" + hexU64(titleId) + "_" + std::to_string((int)contentType) + ".nca";
    std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot create " + tmpPath);

    Sha256 fullHash;
    out.write(reinterpret_cast<const char *>(hdr.data()), (std::streamsize)hdr.size());
    fullHash.update(hdr.data(), hdr.size());

    for (size_t i = 0; i < sections.size(); ++i) {
        std::vector<u8> enc = sections[i].first;
        enc.resize((size_t)alignUp(enc.size(), 0x200), 0);
        const u64 upperIv = rd64(sections[i].second.data() + 0x140);
        aesCtr.cryptCtr(enc.data(), enc.size(), upperIv, secOffs[i]);
        out.write(reinterpret_cast<const char *>(enc.data()), (std::streamsize)enc.size());
        fullHash.update(enc.data(), enc.size());
    }
    out.close();

    BuiltNcaInfo info;
    fullHash.finish(info.sha256.data());
    info.size = ncaSize;
    info.filename = hexStr(info.sha256.data(), 16) + (isCnmtMeta ? ".cnmt.nca" : ".nca");
    info.path = workDir + "/" + info.filename;
    if (fs::exists(info.path)) fs::remove(info.path);
    fs::rename(tmpPath, info.path);
    return info;
}

// ---- Streaming Horizon 12.0+ LZ4 Compressed RomFS Data NCA Builder ----------
struct CompressedStats {
    u64 virtualBytes = 0;
    u64 physicalBytes = 0;
    u64 zeroBlocks = 0;
    u64 dedupBlocks = 0;
    u64 lz4Blocks = 0;
    u64 rawBlocks = 0;
    u64 fileCount = 0;
};

struct BlockHashKey {
    std::array<u8, 32> sha{};
    bool operator==(const BlockHashKey &o) const { return sha == o.sha; }
};
struct BlockHashHasher {
    size_t operator()(const BlockHashKey &k) const noexcept {
        size_t h = 0; std::memcpy(&h, k.sha.data(), sizeof(h)); return h;
    }
};
struct StoredBlockRef {
    i64 physOff = 0;
    u8  type = 0;       // 0=None, 3=Lz4
    int physSize = -1;  // compLen for Lz4, blockLen for None
};

BuiltNcaInfo writeCompressedRomFsDataNca(
    const Keyset &ks,
    u64 dlcTitleId,
    const std::string &assetsDir,
    const std::string &workDir,
    int numThreads,
    int lz4Chain,
    CompressedStats &statsOut)
{
    auto tStart = std::chrono::steady_clock::now();

    // 1. Walk assetsDir and collect all regular files
    std::vector<RomFsSourceFile> srcFiles;
    fs::path base(assetsDir);
    for (auto it = fs::recursive_directory_iterator(base); it != fs::recursive_directory_iterator(); ++it) {
        if (!it->is_regular_file()) continue;
        auto u8rel = fs::relative(it->path(), base).generic_u8string();
        std::string rel(reinterpret_cast<const char *>(u8rel.data()), u8rel.size());
        if (rel.empty() || rel[0] == '.') continue;
        // Skip hidden dotfiles in subdirs
        if (rel.find("/.") != std::string::npos) continue;
        RomFsSourceFile rf;
        rf.relPath = std::move(rel);
        rf.diskPath = it->path();
        rf.size = it->file_size();
        srcFiles.push_back(std::move(rf));
    }
    statsOut.fileCount = srcFiles.size();

    auto plan = buildRomFsPlan(std::move(srcFiles));
    statsOut.virtualBytes = plan.totalVirtualSize;
    std::printf("[nsppack] Shared DLC RomFS plan: %llu files, %.2f MiB virtual image (header/tables %.2f MiB)\n",
                (unsigned long long)plan.files.size(),
                plan.totalVirtualSize / (1024.0 * 1024.0),
                plan.headerAndTables.size() / (1024.0 * 1024.0));
    std::fflush(stdout);

    // 2. Prepare streaming virtual block reader (64 KiB blocks)
    const u64 totalBlocks = (plan.totalVirtualSize + kLz4BlockSize - 1) / kLz4BlockSize;
    size_t curFileIdx = 0;
    std::ifstream curStream;
    u64 curStreamPos = 0;

    auto readVirtualBlock = [&](u64 blkIdx, std::vector<u8> &dst, size_t &outLen) {
        const u64 vStart = blkIdx * kLz4BlockSize;
        const size_t want = (size_t)std::min<u64>(kLz4BlockSize, plan.totalVirtualSize - vStart);
        dst.assign(want, 0);
        outLen = want;

        size_t pos = 0;
        // Part A: headerAndTables [0 .. fileDataOff)
        if (vStart < plan.fileDataOff) {
            size_t n = (size_t)std::min<u64>(want, plan.fileDataOff - vStart);
            std::memcpy(dst.data(), plan.headerAndTables.data() + vStart, n);
            pos += n;
        }
        // Part B: file payloads [fileDataOff .. totalVirtualSize)
        while (pos < want && curFileIdx < plan.files.size()) {
            const auto &f = plan.files[curFileIdx];
            const u64 fStart = plan.fileDataOff + f.romfsDataOff;
            const u64 fEnd   = fStart + f.size;
            const u64 curV   = vStart + pos;
            if (curV >= fEnd) {
                if (curStream.is_open()) curStream.close();
                ++curFileIdx;
                continue;
            }
            if (curV < fStart) {
                // Alignment padding gap (zeros)
                size_t gap = (size_t)std::min<u64>(want - pos, fStart - curV);
                pos += gap;
                continue;
            }
            // Inside file f
            const u64 inFileOff = curV - fStart;
            const size_t take = (size_t)std::min<u64>(want - pos, fEnd - curV);
            if (!curStream.is_open()) {
                curStream.open(f.diskPath, std::ios::binary);
                if (!curStream) throw std::runtime_error("Cannot open asset file: " + f.diskPath.string());
                curStreamPos = 0;
            }
            if (curStreamPos != inFileOff) {
                curStream.seekg((std::streamoff)inFileOff);
                curStreamPos = inFileOff;
            }
            if (!curStream.read(reinterpret_cast<char *>(dst.data() + pos), (std::streamsize)take))
                throw std::runtime_error("Short read on asset file: " + f.diskPath.string());
            curStreamPos += take;
            pos += take;
            if (curStreamPos >= f.size) {
                curStream.close();
                ++curFileIdx;
            }
        }
    };

    // 3. Open output NCA file, reserve 0x4000 header region, stream AES-CTR encrypted compressed section + IVFC
    const u64 sectionStart = kFirstSectionStart;
    const u64 upperIv = 0;
    auto ctrKey = deterministicCtrKey(dlcTitleId, kNcaTypePublicData);
    Aes128 aesCtr(ctrKey.data());
    Aes128 aesKak(ks.kakApp.at(0).data());
    AesXtsNintendo xts(ks.headerKey.data());

    std::string tmpPath = workDir + "/tmp_dlc_" + hexU64(dlcTitleId) + ".nca";
    std::fstream out(tmpPath, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot create " + tmpPath);

    std::vector<u8> zeroHdr(kFirstSectionStart, 0);
    out.write(reinterpret_cast<const char *>(zeroHdr.data()), (std::streamsize)zeroHdr.size());

    // Persistent worker pool + buffered parallel IVFC + AES-CTR flush (bounded ~48 MiB RAM)
    if (numThreads < 1) numThreads = defaultWorkerThreads();
    ThreadPool pool(numThreads);
    const size_t batchSize = (size_t)std::clamp(numThreads * 8, 64, 128); // 4..8 MiB per compression wave
    std::printf("[nsppack] Workers: %d thread(s), batch=%zu blocks, crypto=%s%s\n",
                numThreads, batchSize,
                cpuHasAesNi() ? "AES-NI" : "AES-scalar",
                cpuHasShaNi() ? "+SHA-NI" : "+SHA-scalar");
    std::fflush(stdout);

    // Buffered streaming plaintext writer -> parallel IVFC SHA-256 + parallel AES-CTR -> sequential disk write
    constexpr size_t kFlushBytes = 8u << 20; // 8 MiB flush chunks (512 x 16 KiB IVFC blocks)
    IvfcBuilder ivfc;
    i64 physPos = 0;
    i64 flushedPhysPos = 0;
    std::vector<u8> plainBuf;
    plainBuf.reserve(kFlushBytes + kLz4BlockSize);
    std::vector<u8> chunkHashes;

    auto flushPlainBuf = [&](bool feedIvfc, bool flushAll) {
        if (plainBuf.empty()) return;
        if (feedIvfc) {
            const size_t nBlks = plainBuf.size() / IvfcBuilder::BlockSize;
            const size_t flushLen = nBlks * IvfcBuilder::BlockSize;
            if (flushLen > 0) {
                chunkHashes.resize(nBlks * IvfcBuilder::HashSize);
                const u64 baseNcaOff = sectionStart + (u64)flushedPhysPos;
                pool.parallelRanges(nBlks, [&](int, size_t b0, size_t b1) {
                    u8 *slicePtr = plainBuf.data() + b0 * IvfcBuilder::BlockSize;
                    for (size_t b = b0; b < b1; ++b) {
                        auto h = Sha256::hash(plainBuf.data() + b * IvfcBuilder::BlockSize, IvfcBuilder::BlockSize);
                        std::memcpy(chunkHashes.data() + b * IvfcBuilder::HashSize, h.data(), IvfcBuilder::HashSize);
                    }
                    aesCtr.cryptCtr(slicePtr, (b1 - b0) * IvfcBuilder::BlockSize,
                                    upperIv, baseNcaOff + (u64)b0 * IvfcBuilder::BlockSize);
                });
                ivfc.appendBlockHashes(chunkHashes.data(), nBlks);
                out.write(reinterpret_cast<const char *>(plainBuf.data()), (std::streamsize)flushLen);
                flushedPhysPos += (i64)flushLen;
                const size_t rem = plainBuf.size() - flushLen;
                if (rem > 0) std::memmove(plainBuf.data(), plainBuf.data() + flushLen, rem);
                plainBuf.resize(rem);
            }
            if (flushAll && !plainBuf.empty()) {
                // Only reached if caller did not align to 0x4000 (should never happen before ivfc.finish)
                ivfc.add(plainBuf.data(), plainBuf.size());
                aesCtr.cryptCtr(plainBuf.data(), plainBuf.size(), upperIv, sectionStart + (u64)flushedPhysPos);
                out.write(reinterpret_cast<const char *>(plainBuf.data()), (std::streamsize)plainBuf.size());
                flushedPhysPos += (i64)plainBuf.size();
                plainBuf.clear();
            }
        } else {
            const size_t flushLen = plainBuf.size();
            const u64 baseNcaOff = sectionStart + (u64)flushedPhysPos;
            // Encrypt in 16-byte-aligned ranges across the worker pool
            const size_t nAesBlks = (flushLen + 15) / 16;
            pool.parallelRanges(nAesBlks, [&](int, size_t b0, size_t b1) {
                const size_t off0 = b0 * 16;
                const size_t off1 = std::min(flushLen, b1 * 16);
                if (off0 < off1)
                    aesCtr.cryptCtr(plainBuf.data() + off0, off1 - off0, upperIv, baseNcaOff + off0);
            });
            out.write(reinterpret_cast<const char *>(plainBuf.data()), (std::streamsize)flushLen);
            flushedPhysPos += (i64)flushLen;
            plainBuf.clear();
        }
    };
    auto emitSectionBytes = [&](const u8 *data, size_t len, bool feedIvfc) {
        if (len == 0) return;
        size_t oldSz = plainBuf.size();
        plainBuf.resize(oldSz + len);
        std::memcpy(plainBuf.data() + oldSz, data, len);
        physPos += (i64)len;
        if (plainBuf.size() >= kFlushBytes) flushPlainBuf(feedIvfc, false);
    };
    auto alignPhys = [&](int alignment, bool feedIvfc) {
        static const u8 zeros[IvfcBuilder::BlockSize] = {};
        int pad = (int)((-physPos) & (alignment - 1));
        if (pad > 0) emitSectionBytes(zeros, (size_t)pad, feedIvfc);
    };

    // Per-worker persistent scratch buffers (allocated ONCE instead of 240,000+ times)
    struct WorkerScratch {
        Lz4Scratch lz4;
        std::vector<u8> verifyBuf;
        std::vector<u8> tmpComp;
        WorkerScratch()
            : verifyBuf(kLz4BlockSize),
              tmpComp((size_t)lz4MaxCompressedSize((int)kLz4BlockSize)) {}
    };
    std::vector<WorkerScratch> workerScratch((size_t)pool.size());

    struct BatchItem {
        u64 blkIdx = 0;
        std::vector<u8> raw;
        std::vector<u8> comp;
        std::array<u8, 32> sha{};
        bool isZero = false;
        bool useLz4 = false;
    };

    std::vector<CompressionEntry> entries;
    entries.reserve((size_t)totalBlocks);
    std::unordered_map<BlockHashKey, StoredBlockRef, BlockHashHasher> dedupMap;
    dedupMap.reserve((size_t)totalBlocks / 2 + 1024);

    i64 storedRunEnd = -1;
    int storedRunSize = 0;
    u64 lastProgressPct = 999;

    std::vector<BatchItem> batch(batchSize);

    for (u64 b0 = 0; b0 < totalBlocks; b0 += batchSize) {
        const size_t count = (size_t)std::min<u64>(batchSize, totalBlocks - b0);
        for (size_t i = 0; i < count; ++i) {
            batch[i].blkIdx = b0 + i;
            size_t len = 0;
            readVirtualBlock(b0 + i, batch[i].raw, len);
        }

        // Parallel compress + hash + round-trip verify on persistent ThreadPool
        std::atomic<bool> hadError{false};
        std::string errMsg;
        std::mutex errMtx;

        pool.parallelFor(count, [&](int wid, size_t i) {
            if (hadError.load(std::memory_order_relaxed)) return;
            auto &ws = workerScratch[(size_t)wid];
            auto &item = batch[i];
            const u8 *raw = item.raw.data();
            const size_t rawLen = item.raw.size();

            bool allZero = true;
            const u64 *w64 = reinterpret_cast<const u64 *>(raw);
            size_t n64 = rawLen / 8;
            for (size_t k = 0; k < n64; ++k) { if (w64[k] != 0) { allZero = false; break; } }
            if (allZero) {
                for (size_t k = n64 * 8; k < rawLen; ++k) { if (raw[k] != 0) { allZero = false; break; } }
            }
            item.isZero = allZero;
            item.useLz4 = false;
            item.comp.clear();
            if (allZero) return;

            item.sha = Sha256::hash(raw, rawLen);
            int cLen = lz4CompressBlock(raw, (int)rawLen, ws.tmpComp.data(), (int)ws.tmpComp.size(), lz4Chain, &ws.lz4);
            // Only store LZ4 if it saves at least 64 bytes (worth decompression overhead)
            if (cLen > 0 && cLen + 64 < (int)rawLen) {
                // Strict round-trip verification!
                int dec = lz4DecompressBlock(ws.tmpComp.data(), cLen, ws.verifyBuf.data(), (int)rawLen);
                if (dec != (int)rawLen || std::memcmp(ws.verifyBuf.data(), raw, rawLen) != 0) {
                    std::lock_guard<std::mutex> lk(errMtx);
                    hadError.store(true);
                    errMsg = "LZ4 round-trip verification failed on block " + std::to_string(item.blkIdx);
                    return;
                }
                item.comp.assign(ws.tmpComp.begin(), ws.tmpComp.begin() + cLen);
                item.useLz4 = true;
            }
        });
        if (hadError.load()) throw std::runtime_error(errMsg);

        // Sequential commit into BucketTree + physical stream + dedup table
        for (size_t i = 0; i < count; ++i) {
            const auto &item = batch[i];
            const i64 vOff = (i64)(item.blkIdx * kLz4BlockSize);
            if (item.isZero) {
                entries.push_back(CompressionEntry{vOff, 0, 1 /* Zero */, 0});
                storedRunEnd = -1;
                statsOut.zeroBlocks++;
                continue;
            }
            BlockHashKey key{item.sha};
            auto it = dedupMap.find(key);
            if (it != dedupMap.end()) {
                const auto &ref = it->second;
                statsOut.dedupBlocks++;
                if (ref.type == 3) {
                    entries.push_back(CompressionEntry{vOff, ref.physOff, 3, ref.physSize});
                    storedRunEnd = -1;
                } else {
                    if (storedRunEnd == ref.physOff && storedRunSize + (int)item.raw.size() <= kMaxStoredRun) {
                        storedRunSize += (int)item.raw.size();
                    } else {
                        entries.push_back(CompressionEntry{vOff, ref.physOff, 0, -1});
                        storedRunSize = (int)item.raw.size();
                    }
                    storedRunEnd = ref.physOff + (i64)item.raw.size();
                }
                continue;
            }

            if (item.useLz4) {
                alignPhys(kPhysAlign, true);
                const i64 pOff = physPos;
                entries.push_back(CompressionEntry{vOff, pOff, 3, (int)item.comp.size()});
                emitSectionBytes(item.comp.data(), item.comp.size(), true);
                dedupMap.emplace(key, StoredBlockRef{pOff, 3, (int)item.comp.size()});
                storedRunEnd = -1;
                statsOut.lz4Blocks++;
            } else {
                if (storedRunEnd == physPos && storedRunSize + (int)item.raw.size() <= kMaxStoredRun) {
                    storedRunSize += (int)item.raw.size();
                } else {
                    alignPhys(kPhysAlign, true);
                    entries.push_back(CompressionEntry{vOff, physPos, 0, -1});
                    storedRunSize = (int)item.raw.size();
                }
                const i64 pOff = physPos;
                emitSectionBytes(item.raw.data(), item.raw.size(), true);
                dedupMap.emplace(key, StoredBlockRef{pOff, 0, (int)item.raw.size()});
                storedRunEnd = physPos;
                statsOut.rawBlocks++;
            }
        }

        u64 pct = ((b0 + count) * 100) / std::max<u64>(1, totalBlocks);
        if (pct / 5 != lastProgressPct / 5 || b0 + count == totalBlocks) {
            lastProgressPct = pct;
            double ratio = plan.totalVirtualSize ? (100.0 * (double)physPos / (double)((b0 + count) * kLz4BlockSize)) : 100.0;
            std::printf("[nsppack] Compressing DLC RomFS: %3llu%% (%llu/%llu blocks, phys %.2f MiB, ratio %.1f%%)\n",
                        (unsigned long long)pct,
                        (unsigned long long)(b0 + count),
                        (unsigned long long)totalBlocks,
                        physPos / (1024.0 * 1024.0), ratio);
            std::fflush(stdout);
        }
    }
    if (curStream.is_open()) curStream.close();

    // 4. Append BucketTree (BKTR) aligned to 0x4000, fed into IVFC
    alignPhys((int)IvfcBuilder::BlockSize, true);
    const i64 bktrOffset = physPos;
    auto bktrTable = BucketTree::build(entries, (i64)plan.totalVirtualSize);
    emitSectionBytes(bktrTable.data(), bktrTable.size(), true);
    flushPlainBuf(true, true);
    const i64 dataSize = physPos; // covers compressed payload + padding + BKTR table

    // 5. Finalize IVFC (dataFirst=true) and append hash levels 0..4 (NOT fed back into IVFC!)
    auto ivfcRes = ivfc.finish(dataSize, true);
    emitSectionBytes(ivfcRes.hashLevels.data(), ivfcRes.hashLevels.size(), false);
    alignPhys(0x200, false);
    flushPlainBuf(false, true);

    const u64 ncaSize = sectionStart + (u64)physPos;
    statsOut.physicalBytes = ncaSize;

    // 6. Build NCA3 header with CompressionInfo at FSHeader[0x178] and write at offset 0
    std::array<u8, 0x200> fsHdr{};
    wr16(fsHdr.data() + 0x00, 2); // version
    fsHdr[0x02] = 0;              // fsType = RomFS
    fsHdr[0x03] = 3;              // hashType = IVFC
    fsHdr[0x04] = 3;              // encryptionType = AesCtr
    IvfcBuilder::writeIvfcHeader(fsHdr.data(), ivfcRes);
    wr64(fsHdr.data() + 0x140, upperIv);
    // CompressionInfo at 0x178
    wr64(fsHdr.data() + 0x178, (u64)bktrOffset);
    wr64(fsHdr.data() + 0x180, (u64)bktrTable.size());
    BucketTree::writeHeader(fsHdr.data() + 0x188, (int)entries.size());

    std::vector<u8> hdr(0xC00, 0);
    std::memcpy(hdr.data() + 0x200, "NCA3", 4);
    hdr[0x204] = 0; // Download
    hdr[0x205] = kNcaTypePublicData; // ContentType = 5 (PublicData — mandatory for AddOnContent DLC!)
    hdr[0x206] = 0; // cryptoType = 0
    hdr[0x207] = 0; // keyIndex = Application
    wr64(hdr.data() + 0x208, ncaSize);
    wr64(hdr.data() + 0x210, dlcTitleId);
    wr32(hdr.data() + 0x218, 0);
    wr32(hdr.data() + 0x21C, kSdkAddonVersion);
    hdr[0x220] = 0;

    encryptKeyAreaCtr(aesKak, ctrKey, hdr.data() + 0x300);

    wr32(hdr.data() + 0x240 + 0, (u32)(sectionStart / 0x200));
    wr32(hdr.data() + 0x240 + 4, (u32)(ncaSize / 0x200));
    wr32(hdr.data() + 0x240 + 8, 1);
    wr32(hdr.data() + 0x240 + 12, 0);

    std::memcpy(hdr.data() + 0x400, fsHdr.data(), 0x200);
    auto fh = Sha256::hash(fsHdr.data(), 0x200);
    std::memcpy(hdr.data() + 0x280, fh.data(), 32);

    xts.encryptHeader(hdr.data(), 0xC00, 0);

    out.seekp(0);
    out.write(reinterpret_cast<const char *>(hdr.data()), 0xC00);
    out.flush();

    // 7. Compute full SHA-256 of the finished DLC NCA by streaming back
    out.seekg(0);
    Sha256 fullHash;
    std::vector<u8> ioBuf(4u << 20);
    u64 remain = ncaSize;
    while (remain > 0) {
        size_t chunk = (size_t)std::min<u64>(remain, ioBuf.size());
        if (!out.read(reinterpret_cast<char *>(ioBuf.data()), (std::streamsize)chunk))
            throw std::runtime_error("Failed hashing DLC NCA");
        fullHash.update(ioBuf.data(), chunk);
        remain -= chunk;
    }
    out.close();

    BuiltNcaInfo info;
    fullHash.finish(info.sha256.data());
    info.size = ncaSize;
    info.filename = hexStr(info.sha256.data(), 16) + ".nca";
    info.path = workDir + "/" + info.filename;
    if (fs::exists(info.path)) fs::remove(info.path);
    fs::rename(tmpPath, info.path);

    auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
    std::printf("[nsppack] DLC NCA built in %.1fs: %s (%.2f MiB -> %.2f MiB, %.1f%% | lz4=%llu raw=%llu zero=%llu dedup=%llu)\n",
                elapsed, info.filename.c_str(),
                statsOut.virtualBytes / (1024.0 * 1024.0),
                statsOut.physicalBytes / (1024.0 * 1024.0),
                100.0 * statsOut.physicalBytes / std::max<u64>(1, statsOut.virtualBytes),
                (unsigned long long)statsOut.lz4Blocks,
                (unsigned long long)statsOut.rawBlocks,
                (unsigned long long)statsOut.zeroBlocks,
                (unsigned long long)statsOut.dedupBlocks);
    return info;
}

// Stream final multi-title NSP PFS0 directly from disk files + XML strings
void writeStreamingNsp(
    const std::string &outPath,
    const std::vector<std::pair<std::string, std::string>> &diskFiles, // (pfsName, diskPath)
    const std::vector<std::pair<std::string, std::string>> &memTextFiles) // (pfsName, content)
{
    struct Entry {
        std::string name;
        std::string diskPath;
        std::string memData;
        u64 size = 0;
        u32 strOff = 0;
    };
    std::vector<Entry> entries;
    for (const auto &df : diskFiles) {
        entries.push_back({df.first, df.second, "", fs::file_size(df.second), 0});
    }
    for (const auto &mf : memTextFiles) {
        entries.push_back({mf.first, "", mf.second, mf.second.size(), 0});
    }

    std::string strTab;
    for (auto &e : entries) {
        e.strOff = (u32)strTab.size();
        strTab += e.name;
        strTab.push_back('\0');
    }
    const size_t baseHdr = 0x10 + entries.size() * 0x18;
    const size_t alignedHdr = (size_t)alignUp(baseHdr + strTab.size(), 0x20);
    const size_t strTabPadded = alignedHdr - baseHdr;
    strTab.resize(strTabPadded, '\0');

    std::vector<u8> hdr(alignedHdr, 0);
    std::memcpy(hdr.data(), "PFS0", 4);
    wr32(hdr.data() + 4, (u32)entries.size());
    wr32(hdr.data() + 8, (u32)strTabPadded);
    wr32(hdr.data() + 12, 0);

    u64 dataOff = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        u8 *p = hdr.data() + 0x10 + i * 0x18;
        wr64(p + 0, dataOff);
        wr64(p + 8, entries[i].size);
        wr32(p + 16, entries[i].strOff);
        wr32(p + 20, 0);
        dataOff += entries[i].size;
    }
    std::memcpy(hdr.data() + baseHdr, strTab.data(), strTab.size());

    if (auto p = fs::path(outPath).parent_path(); !p.empty())
        fs::create_directories(p);
    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot create output NSP: " + outPath);
    out.write(reinterpret_cast<const char *>(hdr.data()), (std::streamsize)hdr.size());

    std::vector<u8> buf(8u << 20);
    for (const auto &e : entries) {
        if (!e.diskPath.empty()) {
            std::ifstream in(e.diskPath, std::ios::binary);
            if (!in) throw std::runtime_error("Cannot open NCA for NSP packing: " + e.diskPath);
            u64 rem = e.size;
            while (rem > 0) {
                size_t chunk = (size_t)std::min<u64>(rem, buf.size());
                if (!in.read(reinterpret_cast<char *>(buf.data()), (std::streamsize)chunk))
                    throw std::runtime_error("Read failed while packing NSP: " + e.diskPath);
                out.write(reinterpret_cast<const char *>(buf.data()), (std::streamsize)chunk);
                rem -= chunk;
            }
        } else if (!e.memData.empty()) {
            out.write(e.memData.data(), (std::streamsize)e.memData.size());
        }
    }
    out.close();
}

// ---- `pack` Command ---------------------------------------------------------
int cmdPack(const std::map<std::string, std::string> &args) {
    const std::string packMode = args.count("mode") ? args.at("mode") : "all";
    if (packMode != "all" && packMode != "launchers" && packMode != "assets")
        throw std::runtime_error("Invalid --mode '" + packMode + "' (expected all, launchers, or assets)");
    const bool includeLaunchers = (packMode == "all" || packMode == "launchers");
    const bool includeAssets    = (packMode == "all" || packMode == "assets");

    const std::string platform = args.count("platform") ? args.at("platform") : "switch1";
    const bool isSw2 = (platform == "switch2");
    const u64 spTid     = isSw2 ? kSw2SpTid : kSw1SpTid;
    const u64 mpTid     = isSw2 ? kSw2MpTid : kSw1MpTid;
    const u64 aocBaseId = kSharedAocBaseId;
    const u64 aocDlcId  = kSharedAocDlcId;
    const u64 coiMin    = kSharedCoiMin;
    const u64 coiMax    = kSharedCoiMax;

    const std::string keysPath  = args.at("keys");
    const std::string outNsp    = args.at("out");
    const std::string version   = args.count("version") ? args.at("version") : "1.1.1";
    const int threads           = args.count("threads") ? std::stoi(args.at("threads")) : 0;
    const int lz4Chain          = args.count("lz4-chain") ? std::stoi(args.at("lz4-chain")) : 12;
    const bool allCores         = args.count("all-cores") && args.at("all-cores") != "0" && args.at("all-cores") != "false";
    const std::string workDir   = args.count("work-dir") ? args.at("work-dir") : (outNsp + ".work");

    std::printf("[nsppack] Pack mode: %s (platform=%s, shared DLC=%s)\n",
                packMode.c_str(), includeLaunchers ? platform.c_str() : "shared", hexU64(aocDlcId).c_str());
    if (includeLaunchers) {
        std::printf("[nsppack] CPU core allocation: 0..%u (%s)\n",
                    allCores ? 3u : 2u, allCores ? "all 4 cores enabled" : "default 3 app cores");
    }

    fs::create_directories(workDir);
    auto ks = Keyset::load(keysPath);

    std::vector<std::pair<std::string, std::string>> nspFiles;
    std::vector<std::pair<std::string, std::string>> nspXmls;

    if (includeLaunchers) {
        const std::string spNsoPath = args.at("sp-nso");
        const std::string mpNsoPath = args.at("mp-nso");
        const std::string spIcon    = args.at("sp-icon");
        const std::string mpIcon    = args.at("mp-icon");

        auto spNso = readFileAll(spNsoPath);
        auto mpNso = readFileAll(mpNsoPath);
        if (spNso.size() < 0x100 || std::memcmp(spNso.data(), "NSO0", 4) != 0)
            throw std::runtime_error("Invalid SP NSO: " + spNsoPath);
        if (mpNso.size() < 0x100 || std::memcmp(mpNso.data(), "NSO0", 4) != 0)
            throw std::runtime_error("Invalid MP NSO: " + mpNsoPath);

        auto spIconBytes = readFileAll(spIcon);
        auto mpIconBytes = readFileAll(mpIcon);
        const std::vector<u64> sharedCois = { spTid, aocDlcId, mpTid };

        auto buildAppTitle = [&](const std::string &appName, const std::string &displayName,
                                 u64 tid, const std::vector<u8> &nsoBytes, const std::vector<u8> &iconBytes) {
            // 1. Program NCA (Section 0: ExeFS, Section 1: Minimal RomFS) with valid RSA-2048 PSS header_sign_2
            Rsa2048KeyPair sig2Key;
            auto npdm = generateMainNpdm(appName, tid, coiMin, coiMax, sharedCois, allCores, sig2Key.modulus.data());
            auto exefsPfs0 = buildPfs0Memory({{"main", nsoBytes}, {"main.npdm", npdm}});
            std::array<u8, 0x200> exefsHdr{}, romfsHdr{};
            auto exefsSec = buildPfs0Section(exefsPfs0, exefsHdr.data(), 0x10000u);
            std::string marker = displayName + " (" + hexU64(tid) + ")\n";
            RomFsSourceFile mf;
            mf.relPath = ".openblops_title";
            mf.memData.assign(marker.begin(), marker.end());
            mf.size = mf.memData.size();
            auto romfsSec = buildUncompressedRomFsSection({mf}, romfsHdr.data());
            auto progNca = writeSmallNca(ks, tid, kNcaTypeProgram,
                                         {{exefsSec, exefsHdr}, {romfsSec, romfsHdr}}, workDir, false, &sig2Key);
            std::printf("[nsppack] Built %s Program NCA: %s (%llu bytes, BuildID=%s)\n",
                        appName.c_str(), progNca.filename.c_str(), (unsigned long long)progNca.size,
                        hexStr(nsoBytes.data() + 0x40, 20).c_str());

            // 2. Control NCA (Section 0: RomFS with control.nacp + icon_AmericanEnglish.dat)
            // Standard Switch NACP invariant: AddOnContentBaseId == tid + 0x1000.
            // Both SP & MP mount the shared Assets DLC (0100B01015001001) directly via FAH ContentOwnerIds.
            auto nacp = generateControlNacp(displayName, "HDErick, NaGa, TheGabr0", version, tid, tid + 0x1000ull);
            RomFsSourceFile fNacp; fNacp.relPath = "control.nacp"; fNacp.memData = nacp; fNacp.size = nacp.size();
            RomFsSourceFile fIcon; fIcon.relPath = "icon_AmericanEnglish.dat"; fIcon.memData = iconBytes; fIcon.size = iconBytes.size();
            std::array<u8, 0x200> ctrlHdr{};
            auto ctrlSec = buildUncompressedRomFsSection({fNacp, fIcon}, ctrlHdr.data());
            auto ctrlNca = writeSmallNca(ks, tid, kNcaTypeControl, {{ctrlSec, ctrlHdr}}, workDir, false);

            // 3. Meta NCA (0x80 Application CNMT + .cnmt.xml)
            CnmtContentRecord recProg{progNca.sha256, progNca.size, 1, "Program", 0};
            CnmtContentRecord recCtrl{ctrlNca.sha256, ctrlNca.size, 3, "Control", 0};
            auto cnmtBin = generateCnmtBinary(tid, 0, 0x80, tid | 0x800, {recProg, recCtrl});
            auto cnmtPfs0 = buildPfs0Memory({{"Application_" + hexU64(tid) + ".cnmt", cnmtBin}});
            std::array<u8, 0x200> metaHdr{};
            auto metaSec = buildPfs0Section(cnmtPfs0, metaHdr.data(), 0x1000u);
            auto metaNca = writeSmallNca(ks, tid, kNcaTypeMeta, {{metaSec, metaHdr}}, workDir, true);

            std::array<u8, 32> digest{};
            std::memcpy(digest.data(), cnmtBin.data() + cnmtBin.size() - 32, 32);
            CnmtContentRecord recMeta{metaNca.sha256, metaNca.size, 0, "Meta", 0};
            auto xml = generateCnmtXml("Application", tid, 0, {recMeta, recProg, recCtrl}, digest);

            // Place .cnmt.nca first for streaming MTP installers (DBI, Tinfoil, etc.)
            nspFiles.push_back({metaNca.filename, metaNca.path});
            nspFiles.push_back({progNca.filename, progNca.path});
            nspFiles.push_back({ctrlNca.filename, ctrlNca.path});
            nspXmls.push_back({hexStr(metaNca.sha256.data(), 16) + ".cnmt.xml", xml});
        };

        const std::string spDisplay = isSw2 ? "OpenBLOPS-NX2 (SP & Zombies)" : "OpenBLOPS-NX (SP & Zombies)";
        const std::string mpDisplay = isSw2 ? "OpenBLOPS-NX2 (Multiplayer)"  : "OpenBLOPS-NX (Multiplayer)";
        buildAppTitle(isSw2 ? "OpenBLOPSNX2SP" : "OpenBLOPSNXSP", spDisplay, spTid, spNso, spIconBytes);
        buildAppTitle(isSw2 ? "OpenBLOPSNX2MP" : "OpenBLOPSNXMP", mpDisplay, mpTid, mpNso, mpIconBytes);
    }

    if (includeAssets) {
        // Shared AddOnContent (DLC) LZ4 Compressed RomFS NCA (PublicData) + Meta NCA (console-agnostic)
        const std::string assetsDir = args.at("assets-dir");
        CompressedStats dlcStats{};
        auto dlcNca = writeCompressedRomFsDataNca(ks, aocDlcId, assetsDir, workDir, threads, lz4Chain, dlcStats);
        CnmtContentRecord recData{dlcNca.sha256, dlcNca.size, 2, "Data", 0};
        auto aocCnmtBin = generateCnmtBinary(aocDlcId, 0, 0x82, kSw1SpTid, {recData});
        auto aocCnmtPfs0 = buildPfs0Memory({{"AddOnContent_" + hexU64(aocDlcId) + ".cnmt", aocCnmtBin}});
        std::array<u8, 0x200> aocMetaHdr{};
        auto aocMetaSec = buildPfs0Section(aocCnmtPfs0, aocMetaHdr.data(), 0x1000u);
        auto aocMetaNca = writeSmallNca(ks, aocDlcId, kNcaTypeMeta, {{aocMetaSec, aocMetaHdr}}, workDir, true);

        std::array<u8, 32> aocDigest{};
        std::memcpy(aocDigest.data(), aocCnmtBin.data() + aocCnmtBin.size() - 32, 32);
        CnmtContentRecord recAocMeta{aocMetaNca.sha256, aocMetaNca.size, 0, "Meta", 0};
        auto aocXml = generateCnmtXml("AddOnContent", aocDlcId, 0, {recAocMeta, recData}, aocDigest);

        // Place .cnmt.nca first for streaming MTP installers
        nspFiles.push_back({aocMetaNca.filename, aocMetaNca.path});
        nspFiles.push_back({dlcNca.filename, dlcNca.path});
        nspXmls.push_back({hexStr(aocMetaNca.sha256.data(), 16) + ".cnmt.xml", aocXml});
    }

    std::printf("[nsppack] Writing final NSP [%s]: %s (%zu NCAs + %zu XMLs)\n",
                packMode.c_str(), outNsp.c_str(), nspFiles.size(), nspXmls.size());
    writeStreamingNsp(outNsp, nspFiles, nspXmls);
    const u64 finalNspSize = fs::file_size(outNsp);
    std::printf("[nsppack] SUCCESS: %s (%.2f MiB, %.2f GiB)\n",
                outNsp.c_str(), finalNspSize / (1024.0 * 1024.0), finalNspSize / (1024.0 * 1024.0 * 1024.0));

    // Clean up temporary work files
    std::error_code ec;
    fs::remove_all(workDir, ec);
    return 0;
}

// ---- `verify` Command -------------------------------------------------------
int cmdVerify(const std::map<std::string, std::string> &args) {
    const std::string keysPath = args.at("keys");
    const std::string nspPath  = args.at("nsp");
    const int sampleFiles      = args.count("sample-files") ? std::stoi(args.at("sample-files")) : 32;

    auto ks = Keyset::load(keysPath);
    AesXtsNintendo xts(ks.headerKey.data());
    Aes128 aesKak(ks.kakApp.at(0).data());

    std::ifstream nsp(nspPath, std::ios::binary);
    if (!nsp) throw std::runtime_error("Cannot open NSP: " + nspPath);
    const u64 nspSize = fs::file_size(nspPath);

    std::vector<u8> pfsHdrBuf(std::min<u64>(nspSize, 0x10000));
    nsp.read(reinterpret_cast<char *>(pfsHdrBuf.data()), (std::streamsize)pfsHdrBuf.size());
    auto entries = parsePfs0Header(pfsHdrBuf.data(), pfsHdrBuf.size());

    std::printf("[verify] NSP '%s' (%.2f MiB): %zu PFS0 entries\n",
                nspPath.c_str(), nspSize / (1024.0 * 1024.0), entries.size());

    std::map<std::string, std::pair<std::array<u8, 32>, u64>> verifiedNcas;
    struct ParsedCnmtRec {
        std::string metaName;
        std::string ncaIdHex;
        std::array<u8, 32> sha256{};
        u64 size = 0;
        u8  cnmtType = 0;
    };
    std::vector<ParsedCnmtRec> cnmtRecords;
    int progCount = 0, ctrlCount = 0, metaCount = 0, dataCount = 0;

    for (const auto &e : entries) {
        if (e.offset + e.size > nspSize)
            throw std::runtime_error("PFS0 entry out of bounds: " + e.name);
        if (e.name.size() < 4 || e.name.substr(e.name.size() - 4) != ".nca")
            continue;

        // 1. Stream-hash full NCA and check filename prefix
        nsp.seekg((std::streamoff)e.offset);
        Sha256 ncaHash;
        std::vector<u8> ioBuf(4u << 20);
        u64 rem = e.size;
        while (rem > 0) {
            size_t chunk = (size_t)std::min<u64>(rem, ioBuf.size());
            if (!nsp.read(reinterpret_cast<char *>(ioBuf.data()), (std::streamsize)chunk))
                throw std::runtime_error("Short read hashing NCA " + e.name);
            ncaHash.update(ioBuf.data(), chunk);
            rem -= chunk;
        }
        std::array<u8, 32> sha{};
        ncaHash.finish(sha.data());
        std::string ncaIdHex = hexStr(sha.data(), 16);
        if (e.name.rfind(ncaIdHex, 0) != 0)
            throw std::runtime_error("NCA filename ID mismatch: " + e.name + " vs sha256 " + ncaIdHex);
        verifiedNcas[ncaIdHex] = {sha, e.size};

        // 2. Decrypt NCA3 header
        std::vector<u8> hdr(0xC00);
        nsp.seekg((std::streamoff)e.offset);
        nsp.read(reinterpret_cast<char *>(hdr.data()), 0xC00);
        xts.decryptHeader(hdr.data(), 0xC00, 0);
        if (std::memcmp(hdr.data() + 0x200, "NCA3", 4) != 0)
            throw std::runtime_error("Invalid NCA3 magic in " + e.name);
        const u64 hdrSize = rd64(hdr.data() + 0x208);
        if (hdrSize != e.size)
            throw std::runtime_error("NCA size mismatch in " + e.name);
        const u8 cType = hdr[0x205];
        const u64 tid  = rd64(hdr.data() + 0x210);
        const u32 sdkVer = rd32(hdr.data() + 0x21C);
        if (sdkVer < 0x000B0000u)
            throw std::runtime_error("Unsupported NCA sdk_addon_version (< 0x000B0000) in " + e.name);

        u8 ctrKey[16];
        aesKak.decryptBlock(hdr.data() + 0x320, ctrKey);
        Aes128 aesCtr(ctrKey);

        // Verify FSHeader hashes
        for (int s = 0; s < 4; ++s) {
            const u32 ms = rd32(hdr.data() + 0x240 + s * 16);
            const u32 me = rd32(hdr.data() + 0x240 + s * 16 + 4);
            if (ms == 0 && me == 0) continue;
            const u8 *fsHdr = hdr.data() + 0x400 + s * 0x200;
            auto fh = Sha256::hash(fsHdr, 0x200);
            if (std::memcmp(fh.data(), hdr.data() + 0x280 + s * 32, 32) != 0)
                throw std::runtime_error("FSHeader SHA-256 mismatch in " + e.name);
        }

        auto readDecryptedRange = [&](u64 secStart, u64 upperIv, u64 relOff, size_t len) {
            std::vector<u8> buf(len);
            nsp.seekg((std::streamoff)(e.offset + secStart + relOff));
            if (!nsp.read(reinterpret_cast<char *>(buf.data()), (std::streamsize)len))
                throw std::runtime_error("Short read in section of " + e.name);
            aesCtr.cryptCtr(buf.data(), len, upperIv, secStart + relOff);
            return buf;
        };

        auto verifyIvfcTree = [&](u64 secStart, u64 upperIv, const u8 *fsHdr, const std::string &label) {
            if (fsHdr[0x02] != 0 || fsHdr[0x03] != 3 || fsHdr[0x04] != 3)
                throw std::runtime_error(label + " FSHeader type/hash/enc mismatch in " + e.name);
            if (std::memcmp(fsHdr + 0x08, "IVFC", 4) != 0 ||
                rd32(fsHdr + 0x0C) != 0x20000u ||
                rd32(fsHdr + 0x10) != 0x20u ||
                rd32(fsHdr + 0x14) != 7u)
                throw std::runtime_error(label + " invalid IVFC header fields in " + e.name);

            std::array<u64, 6> lvOff{}, lvSz{};
            for (int l = 0; l < 6; ++l) {
                lvOff[l] = rd64(fsHdr + 0x18 + l * 0x18);
                lvSz[l]  = rd64(fsHdr + 0x18 + l * 0x18 + 8);
                if (rd32(fsHdr + 0x18 + l * 0x18 + 16) != 14u)
                    throw std::runtime_error(label + " IVFC block order != 14 in " + e.name);
            }
            auto lvl0 = readDecryptedRange(secStart, upperIv, lvOff[0], (size_t)lvSz[0]);
            auto mHash = Sha256::hash(lvl0.data(), lvl0.size());
            if (std::memcmp(mHash.data(), fsHdr + 0xC8, 32) != 0)
                throw std::runtime_error(label + " IVFC master hash mismatch (at fsHdr+0xC8) in " + e.name);

            std::vector<u8> prevLvl = std::move(lvl0);
            for (int l = 1; l < 5; ++l) {
                auto cur = readDecryptedRange(secStart, upperIv, lvOff[l], (size_t)lvSz[l]);
                size_t blks = cur.size() / IvfcBuilder::BlockSize;
                for (size_t b = 0; b < blks; ++b) {
                    auto h = Sha256::hash(cur.data() + b * IvfcBuilder::BlockSize, IvfcBuilder::BlockSize);
                    if (std::memcmp(h.data(), prevLvl.data() + b * 32, 32) != 0)
                        throw std::runtime_error(label + " IVFC level " + std::to_string(l) + " mismatch at block " + std::to_string(b));
                }
                prevLvl = std::move(cur);
            }

            const u64 totalIvfcBlks = lvSz[5] / IvfcBuilder::BlockSize;
            constexpr size_t kChunkBlks = 1024; // 16 MiB chunks for pooled AES-CTR + SHA-256
            const int vThreads = (totalIvfcBlks > 64)
                ? (args.count("threads") ? std::max(1, std::stoi(args.at("threads"))) : defaultWorkerThreads())
                : 1;
            ThreadPool verifyPool(vThreads);
            std::vector<u8> chunk((size_t)std::min<u64>(kChunkBlks, std::max<u64>(1, totalIvfcBlks)) * IvfcBuilder::BlockSize);
            for (u64 b0 = 0; b0 < totalIvfcBlks; b0 += kChunkBlks) {
                const size_t cnt = (size_t)std::min<u64>(kChunkBlks, totalIvfcBlks - b0);
                const u64 relStart = lvOff[5] + b0 * IvfcBuilder::BlockSize;
                nsp.seekg((std::streamoff)(e.offset + secStart + relStart));
                if (!nsp.read(reinterpret_cast<char *>(chunk.data()), (std::streamsize)(cnt * IvfcBuilder::BlockSize)))
                    throw std::runtime_error("Short read verifying " + label + " IVFC data in " + e.name);
                std::atomic<u64> badBlk{UINT64_MAX};
                verifyPool.parallelRanges(cnt, [&](int, size_t j0, size_t j1) {
                    const u64 byteOff = secStart + relStart + (u64)j0 * IvfcBuilder::BlockSize;
                    aesCtr.cryptCtr(chunk.data() + j0 * IvfcBuilder::BlockSize,
                                    (j1 - j0) * IvfcBuilder::BlockSize, upperIv, byteOff);
                    for (size_t j = j0; j < j1; ++j) {
                        auto h = Sha256::hash(chunk.data() + j * IvfcBuilder::BlockSize, IvfcBuilder::BlockSize);
                        if (std::memcmp(h.data(), prevLvl.data() + (b0 + j) * 32, 32) != 0) {
                            u64 expected = UINT64_MAX;
                            badBlk.compare_exchange_strong(expected, b0 + j);
                            return;
                        }
                    }
                });
                if (badBlk.load() != UINT64_MAX)
                    throw std::runtime_error(label + " IVFC data hash mismatch at block " + std::to_string(badBlk.load()));
            }
        };

        if (cType == kNcaTypeProgram) {
            // Program NCA: verify ExeFS (main NSO + main.npdm FAC/FAH/KAC + RSA-PSS sig2) & Section 1 RomFS IVFC
            ++progCount;
            const u8 *fsHdr = hdr.data() + 0x400;
            const u64 secStart = (u64)rd32(hdr.data() + 0x240) * 0x200;
            const u64 upperIv  = rd64(fsHdr + 0x140);
            const u64 hOff = rd64(fsHdr + 0x30), hSz = rd64(fsHdr + 0x38);
            const u64 pOff = rd64(fsHdr + 0x40), pSz = rd64(fsHdr + 0x48);
            auto hTab = readDecryptedRange(secStart, upperIv, hOff, (size_t)hSz);
            if (Sha256::hash(hTab.data(), hTab.size()) != *reinterpret_cast<const std::array<u8, 32> *>(fsHdr + 0x08))
                throw std::runtime_error("ExeFS master hash mismatch in " + e.name);
            auto exefs = readDecryptedRange(secStart, upperIv, pOff, (size_t)pSz);
            auto exEntries = parsePfs0Header(exefs.data(), exefs.size());
            bool foundMain = false, foundNpdm = false;
            for (const auto &xe : exEntries) {
                if (xe.name == "main") {
                    if (xe.size < 0x100 || std::memcmp(exefs.data() + xe.offset, "NSO0", 4) != 0)
                        throw std::runtime_error("Invalid main NSO in " + e.name);
                    std::printf("  [Program] TID=%s main BuildID=%s (%llu bytes)\n",
                                hexU64(tid).c_str(), hexStr(exefs.data() + xe.offset + 0x40, 20).c_str(),
                                (unsigned long long)xe.size);
                    foundMain = true;
                } else if (xe.name == "main.npdm") {
                    const u8 *np = exefs.data() + xe.offset;
                    if (xe.size < 0x100 || std::memcmp(np, "META", 4) != 0)
                        throw std::runtime_error("Invalid main.npdm META");
                    if (np[0x0C] != 0x37)
                        throw std::runtime_error("main.npdm META MmuFlags != 0x37 in " + e.name);
                    if (rd32(np + 0x14) != 0x01000000u)
                        throw std::runtime_error("main.npdm META SystemResourceSize != 16 MiB in " + e.name);
                    if (rd32(np + 0x1C) != 0x00100000u)
                        throw std::runtime_error("main.npdm META MainThreadStackSize != 1 MiB in " + e.name);
                    u32 aci0Off = rd32(np + 0x70), acidOff = rd32(np + 0x78);
                    const u8 *aci0 = np + aci0Off;
                    const u8 *acid = np + acidOff;
                    if (std::memcmp(aci0, "ACI0", 4) != 0 || std::memcmp(acid + 0x200, "ACID", 4) != 0)
                        throw std::runtime_error("Invalid ACI0/ACID in main.npdm");

                    // Verify ACID modulus is non-zero and Program NCA header_sign_2 verifies against it!
                    bool modNonZero = false;
                    for (int k = 0; k < 256; ++k) if (acid[0x100 + k] != 0) { modNonZero = true; break; }
                    if (!modNonZero)
                        throw std::runtime_error("main.npdm ACID.modulus is all zeros in " + e.name);
                    if (!verifyRsa2048PssSha256(acid + 0x100, hdr.data() + 0x200, 0x200, hdr.data() + 0x100))
                        throw std::runtime_error("Program NCA header_sign_2 RSA-PSS verification failed against main.npdm ACID.modulus in " + e.name);

                    u64 acidProgMin = rd64(acid + 0x210);
                    u64 acidProgMax = rd64(acid + 0x218);
                    if (tid < acidProgMin || tid > acidProgMax)
                        throw std::runtime_error("ACID ProgramIdRange does not contain program TID");
                    if (kSharedAocDlcId < acidProgMin || kSharedAocDlcId > acidProgMax)
                        throw std::runtime_error("ACID ProgramIdRange does not contain shared Assets DLC 0100b01015001001");

                    u32 fahOff = rd32(aci0 + 0x20);
                    const u8 *fah = aci0 + fahOff;
                    u32 coiOff = rd32(fah + 0x0C), coiSz = rd32(fah + 0x10);
                    if (coiSz < 12) throw std::runtime_error("Missing FAH ContentOwnerIds in main.npdm");
                    u32 coiCnt = rd32(fah + coiOff);
                    u32 acidFacOff = rd32(acid + 0x220), acidFacSz = rd32(acid + 0x224);
                    if (acidFacSz < 0x2C) throw std::runtime_error("Invalid ACID FAC in main.npdm");
                    const u8 *fac = acid + acidFacOff;
                    u64 facCoiMin = rd64(fac + 0x0C);
                    u64 facCoiMax = rd64(fac + 0x14);
                    const bool facUnrestricted = (facCoiMin == 0 && facCoiMax == 0);
                    if (!facUnrestricted && (kSharedAocDlcId < facCoiMin || kSharedAocDlcId > facCoiMax))
                        throw std::runtime_error("ACID FAC range does not authorize shared Assets DLC 0100b01015001001");
                    bool hasSharedDlcCoi = false;
                    for (u32 c = 0; c < coiCnt; ++c) {
                        if (rd64(fah + coiOff + 4 + c * 8) == kSharedAocDlcId) hasSharedDlcCoi = true;
                    }
                    if (!hasSharedDlcCoi)
                        throw std::runtime_error("FAH ContentOwnerIds missing shared Assets DLC 0100b01015001001");
                    auto parseKacInfo = [](const u8 *kacPtr, u32 kacSz, u32 &lowP, u32 &hiP, u32 &minC, u32 &maxC, u32 &svcIdxMask, bool &hasDebug) -> bool {
                        bool hasPrio = false;
                        svcIdxMask = 0;
                        hasDebug = false;
                        for (u32 o = 0; o + 4 <= kacSz; o += 4) {
                            u32 w = rd32(kacPtr + o);
                            if ((w & 0xFu) == 0x7u) {
                                lowP = (w >> 4) & 0x3Fu;
                                hiP  = (w >> 10) & 0x3Fu;
                                minC = (w >> 16) & 0xFFu;
                                maxC = (w >> 24) & 0xFFu;
                                hasPrio = true;
                            } else if ((w & 0x1Fu) == 0x0Fu) {
                                u32 idx = (w >> 29) & 0x7u;
                                svcIdxMask |= (1u << idx);
                            } else if ((w & 0x1FFFFu) == 0x0FFFFu) {
                                hasDebug = true;
                            }
                        }
                        return hasPrio;
                    };
                    u32 aci0KacOff = rd32(aci0 + 0x30), aci0KacSz = rd32(aci0 + 0x34);
                    u32 acidKacOff = rd32(acid + 0x230), acidKacSz = rd32(acid + 0x234);
                    u32 lp0 = 0, hp0 = 0, minC0 = 0, maxC0 = 0, svcMask0 = 0;
                    u32 lpd = 0, hpd = 0, minCd = 0, maxCd = 0, svcMaskd = 0;
                    bool dbg0 = false, dbgd = false;
                    if (!parseKacInfo(aci0 + aci0KacOff, aci0KacSz, lp0, hp0, minC0, maxC0, svcMask0, dbg0) ||
                        !parseKacInfo(acid + acidKacOff, acidKacSz, lpd, hpd, minCd, maxCd, svcMaskd, dbgd))
                        throw std::runtime_error("Missing CorePriority KAC descriptor in main.npdm");
                    if (lp0 != lpd || hp0 != hpd || minC0 != minCd || maxC0 != maxCd)
                        throw std::runtime_error("ACI0/ACID CorePriority mismatch in main.npdm");
                    if (lp0 < hp0 || lp0 != 0x3Bu || hp0 != 0x1Cu || minC0 != 0 || (maxC0 != 2 && maxC0 != 3))
                        throw std::runtime_error("Invalid CorePriority KAC values in main.npdm (lowestPrio must be 0x3B >= highestPrio 0x1C)");
                    if (svcMask0 != 0xFFu || svcMaskd != 0xFFu)
                        throw std::runtime_error("main.npdm KAC missing full 0..7 syscall masks");
                    if (!dbg0 || !dbgd)
                        throw std::runtime_error("main.npdm KAC missing DebugFlags descriptor");
                    std::printf("  [NPDM]    TID=%s Sig2=OK Prio=0x%02x..0x%02x Cores=%u..%u ACID=[%s..%s] FAC=[%s..%s] FAH COIs(%u):",
                                hexU64(tid).c_str(), hp0, lp0, minC0, maxC0,
                                hexU64(acidProgMin).c_str(), hexU64(acidProgMax).c_str(),
                                hexU64(facCoiMin).c_str(), hexU64(facCoiMax).c_str(), coiCnt);
                    for (u32 c = 0; c < coiCnt; ++c)
                        std::printf(" %s", hexU64(rd64(fah + coiOff + 4 + c * 8)).c_str());
                    std::printf("\n");
                    foundNpdm = true;
                }
            }
            if (!foundMain || !foundNpdm)
                throw std::runtime_error("ExeFS missing main or main.npdm in " + e.name);

            // Verify Program Section 1 (RomFS) full IVFC tree if present
            if (rd32(hdr.data() + 0x240 + 16) != 0 || rd32(hdr.data() + 0x240 + 20) != 0) {
                const u8 *romFsHdr = hdr.data() + 0x600;
                const u64 romSecStart = (u64)rd32(hdr.data() + 0x240 + 16) * 0x200;
                const u64 romUpperIv  = rd64(romFsHdr + 0x140);
                verifyIvfcTree(romSecStart, romUpperIv, romFsHdr, "Program-RomFS");
            }
        } else if (cType == kNcaTypeControl) {
            // Control NCA: verify full IVFC tree + control.nacp exact offsets + JPEG icon
            ++ctrlCount;
            const u8 *fsHdr = hdr.data() + 0x400;
            const u64 secStart = (u64)rd32(hdr.data() + 0x240) * 0x200;
            const u64 upperIv  = rd64(fsHdr + 0x140);
            verifyIvfcTree(secStart, upperIv, fsHdr, "Control");

            const u64 dataOff  = rd64(fsHdr + 0x18 + 5 * 0x18);
            const u64 dataSz   = rd64(fsHdr + 0x18 + 5 * 0x18 + 8);
            auto romfs = readDecryptedRange(secStart, upperIv, dataOff, (size_t)dataSz);
            if (romfs.size() < 0x50 || rd64(romfs.data()) != 0x50)
                throw std::runtime_error("Invalid Control RomFS header in " + e.name);
            // Scan file table for control.nacp & icon
            u64 fTblOff = rd64(romfs.data() + 0x38), fTblSz = rd64(romfs.data() + 0x40), fDataOff = rd64(romfs.data() + 0x48);
            u64 pos = 0;
            bool okNacp = false, okIcon = false;
            while (pos + 0x20 <= fTblSz) {
                const u8 *fe = romfs.data() + fTblOff + pos;
                u64 fo = rd64(fe + 8), fsSz = rd64(fe + 16);
                u32 nlen = rd32(fe + 0x1C);
                std::string fname(reinterpret_cast<const char *>(fe + 0x20), nlen);
                if (fname == "control.nacp" && fsSz == 0x4000) {
                    const u8 *nacp = romfs.data() + fDataOff + fo;
                    if (nacp[0x3025] != 1) throw std::runtime_error("control.nacp StartupUserAccount != 1");
                    if (nacp[0x3027] != 1) throw std::runtime_error("control.nacp AddOnContentRegistrationType != 1 (OnDemand)");
                    if (rd32(nacp + 0x302C) != 0x00000001u) throw std::runtime_error("control.nacp SupportedLanguageFlag != 0x1");
                    if (nacp[0x3034] != 0) throw std::runtime_error("control.nacp Screenshot != 0 (Allow)");
                    if (nacp[0x3040] != 0xFF) throw std::runtime_error("control.nacp RatingAge[0] != 0xFF");
                    u64 aocBase = rd64(nacp + 0x3070);
                    if (aocBase != tid + 0x1000ull && aocBase != kSharedAocBaseId)
                        throw std::runtime_error("control.nacp AddOnContentBaseId mismatch");
                    for (int z = 0x3090; z < 0x30B0; ++z) {
                        if (nacp[z] != 0) throw std::runtime_error("control.nacp non-zero bytes in 0x3090..0x30AF");
                    }
                    if (rd64(nacp + 0x30B0) != tid) throw std::runtime_error("control.nacp LocalCommunicationId[0] (0x30B0) mismatch");
                    if (rd64(nacp + 0x30F8) != tid) throw std::runtime_error("control.nacp SeedForPseudoDeviceId (0x30F8) mismatch");
                    if (rd64(nacp + 0x3148) != 0x100000ull || rd64(nacp + 0x3150) != 0x100000ull)
                        throw std::runtime_error("control.nacp UserAccountSaveDataSizeMax/JournalMax (0x3148/0x3150) mismatch");
                    std::printf("  [Control] TID=%s IVFC=OK StartupUserAccount=1 AddOnContentBaseId=%s\n",
                                hexU64(tid).c_str(), hexU64(aocBase).c_str());
                    okNacp = true;
                } else if (fname == "icon_AmericanEnglish.dat" && fsSz >= 4) {
                    const u8 *ic = romfs.data() + fDataOff + fo;
                    if (ic[0] != 0xFF || ic[1] != 0xD8) throw std::runtime_error("Invalid JPEG icon in Control NCA");
                    okIcon = true;
                }
                pos += 0x20 + alignUp(nlen, 4);
            }
            if (!okNacp || !okIcon) throw std::runtime_error("Control NCA missing control.nacp or icon_AmericanEnglish.dat");
        } else if (cType == kNcaTypeMeta) {
            // Meta NCA: decrypt PFS0, verify master hash, parse .cnmt records for cross-check
            ++metaCount;
            const u8 *fsHdr = hdr.data() + 0x400;
            const u64 secStart = (u64)rd32(hdr.data() + 0x240) * 0x200;
            const u64 upperIv  = rd64(fsHdr + 0x140);
            const u64 hOff = rd64(fsHdr + 0x30), hSz = rd64(fsHdr + 0x38);
            const u64 pOff = rd64(fsHdr + 0x40), pSz = rd64(fsHdr + 0x48);
            auto hTab = readDecryptedRange(secStart, upperIv, hOff, (size_t)hSz);
            if (Sha256::hash(hTab.data(), hTab.size()) != *reinterpret_cast<const std::array<u8, 32> *>(fsHdr + 0x08))
                throw std::runtime_error("Meta PFS0 master hash mismatch in " + e.name);
            auto metaPfs0 = readDecryptedRange(secStart, upperIv, pOff, (size_t)pSz);
            auto metaEntries = parsePfs0Header(metaPfs0.data(), metaPfs0.size());
            bool foundCnmt = false;
            for (const auto &me : metaEntries) {
                if (me.name.size() >= 5 && me.name.substr(me.name.size() - 5) == ".cnmt") {
                    const u8 *cb = metaPfs0.data() + me.offset;
                    if (me.size < 0x40) throw std::runtime_error("Truncated CNMT in " + e.name);
                    u16 extSz = rd16(cb + 0x0E);
                    u16 cntCount = rd16(cb + 0x10);
                    if (0x20ull + extSz + (u64)cntCount * 0x38ull + 0x20ull > me.size)
                        throw std::runtime_error("Invalid CNMT record table size in " + e.name);
                    for (u16 ci = 0; ci < cntCount; ++ci) {
                        const u8 *r = cb + 0x20 + extSz + ci * 0x38;
                        ParsedCnmtRec rec;
                        rec.metaName = e.name;
                        std::memcpy(rec.sha256.data(), r, 32);
                        rec.ncaIdHex = hexStr(r + 0x20, 16);
                        if (rec.ncaIdHex != hexStr(rec.sha256.data(), 16))
                            throw std::runtime_error("CNMT NCA ID != hash prefix in " + e.name);
                        u64 rsz = 0;
                        for (int b = 0; b < 5; ++b) rsz |= ((u64)r[0x30 + b] << (b * 8));
                        if (r[0x35] != 0)
                            throw std::runtime_error("CNMT ContentAttributes != 0 in " + e.name);
                        rec.size = rsz;
                        rec.cnmtType = r[0x36];
                        cnmtRecords.push_back(std::move(rec));
                    }
                    foundCnmt = true;
                }
            }
            if (!foundCnmt) throw std::runtime_error("Meta NCA missing .cnmt file: " + e.name);
            std::printf("  [Meta]    TID=%s %s (%llu bytes, CNMT=OK)\n",
                        hexU64(tid).c_str(), e.name.c_str(), (unsigned long long)e.size);
        } else if (cType == kNcaTypeData) {
            throw std::runtime_error("AddOnContent DLC must use PublicData (5), not Data (4) in " + e.name);
        } else if (cType == kNcaTypePublicData) {
            // Shared AddOnContent DLC Compressed RomFS NCA (PublicData): FULL IVFC + BKTR + LZ4 + RomFS walk!
            ++dataCount;
            const u8 *fsHdr = hdr.data() + 0x400;
            const u64 secStart = (u64)rd32(hdr.data() + 0x240) * 0x200;
            const u64 upperIv  = rd64(fsHdr + 0x140);
            const u64 compOff = rd64(fsHdr + 0x178);
            const u64 compSz  = rd64(fsHdr + 0x180);
            if (compOff == 0 || compSz == 0)
                throw std::runtime_error("DLC NCA missing CompressionInfo at 0x178");

            verifyIvfcTree(secStart, upperIv, fsHdr, "DLC-PublicData");

            // Parse BucketTree
            auto bktrBytes = readDecryptedRange(secStart, upperIv, compOff, (size_t)compSz);
            i64 virtEnd = 0;
            auto bktrEntries = BucketTree::parse(bktrBytes.data(), bktrBytes.size(), fsHdr + 0x188, virtEnd);

            // Helper: virtual random-access read through BucketTree + LZ4 decompression!
            auto readVirtual = [&](u64 vOff, size_t len) -> std::vector<u8> {
                std::vector<u8> out(len, 0);
                size_t done = 0;
                while (done < len) {
                    const i64 cur = (i64)(vOff + done);
                    // Binary search entry where entry.virtualOffset <= cur < next.virtualOffset
                    auto it = std::upper_bound(bktrEntries.begin(), bktrEntries.end(), cur,
                        [](i64 val, const CompressionEntry &ce) { return val < ce.virtualOffset; });
                    if (it == bktrEntries.begin())
                        throw std::runtime_error("Virtual offset before first BKTR entry");
                    --it;
                    const i64 entStart = it->virtualOffset;
                    const i64 entEnd   = (it + 1 != bktrEntries.end()) ? (it + 1)->virtualOffset : virtEnd;
                    const size_t entLen = (size_t)(entEnd - entStart);
                    const size_t inEnt  = (size_t)(cur - entStart);
                    const size_t take   = std::min(len - done, entLen - inEnt);

                    if (it->type == 1) {
                        // Zero block (already zeroed)
                    } else if (it->type == 0) {
                        auto raw = readDecryptedRange(secStart, upperIv, (u64)(it->physicalOffset + (i64)inEnt), take);
                        std::memcpy(out.data() + done, raw.data(), take);
                    } else if (it->type == 3) {
                        auto comp = readDecryptedRange(secStart, upperIv, (u64)it->physicalOffset, (size_t)it->physicalSize);
                        std::vector<u8> dec(entLen);
                        int got = lz4DecompressBlock(comp.data(), it->physicalSize, dec.data(), (int)entLen);
                        if (got != (int)entLen)
                            throw std::runtime_error("LZ4 decode failed during verify at virtual offset " + std::to_string(entStart));
                        std::memcpy(out.data() + done, dec.data() + inEnt, take);
                    } else {
                        throw std::runtime_error("Unknown BKTR compression type " + std::to_string((int)it->type));
                    }
                    done += take;
                }
                return out;
            };

            // Read & walk RomFS header + tables
            auto rHdr = readVirtual(0, 0x50);
            if (rd64(rHdr.data()) != 0x50)
                throw std::runtime_error("DLC RomFS headerSize != 0x50");
            const u64 dTblOff = rd64(rHdr.data() + 0x18), dTblSz = rd64(rHdr.data() + 0x20);
            const u64 fTblOff = rd64(rHdr.data() + 0x38), fTblSz = rd64(rHdr.data() + 0x40);
            const u64 fDataOff = rd64(rHdr.data() + 0x48);
            auto dTbl = readVirtual(dTblOff, (size_t)dTblSz);
            auto fTbl = readVirtual(fTblOff, (size_t)fTblSz);

            // Walk directories to reconstruct full paths and count files + mods
            std::map<u32, std::string> dirPaths;
            dirPaths[0] = "";
            for (u64 pos = 0; pos + 0x18 <= dTblSz; ) {
                const u8 *de = dTbl.data() + pos;
                u32 parent = rd32(de + 0);
                u32 nlen   = rd32(de + 0x14);
                std::string name(reinterpret_cast<const char *>(de + 0x18), nlen);
                if (pos > 0) {
                    std::string pPath = dirPaths[parent];
                    dirPaths[(u32)pos] = pPath.empty() ? name : (pPath + "/" + name);
                }
                pos += 0x18 + alignUp(nlen, 4);
            }

            std::vector<std::tuple<std::string, u64, u64>> romFiles;
            std::map<std::string, int> modFileCounts;
            for (u64 pos = 0; pos + 0x20 <= fTblSz; ) {
                const u8 *fe = fTbl.data() + pos;
                u32 parent = rd32(fe + 0);
                u64 fo = rd64(fe + 8), fsz = rd64(fe + 16);
                u32 nlen = rd32(fe + 0x1C);
                std::string name(reinterpret_cast<const char *>(fe + 0x20), nlen);
                std::string full = dirPaths[parent].empty() ? name : (dirPaths[parent] + "/" + name);
                romFiles.emplace_back(full, fo, fsz);
                if (full.rfind("mods/", 0) == 0) {
                    auto sl = full.find('/', 5);
                    if (sl != std::string::npos) modFileCounts[full.substr(5, sl - 5)]++;
                }
                pos += 0x20 + alignUp(nlen, 4);
            }

            // Sample-read files across the entire RomFS through BKTR + LZ4 to verify random-access reads
            const size_t step = std::max<size_t>(1, romFiles.size() / std::max(1, sampleFiles));
            size_t sampled = 0;
            for (size_t i = 0; i < romFiles.size(); i += step) {
                const auto &[fp, fo, fsz] = romFiles[i];
                if (fsz == 0) continue;
                size_t probeLen = (size_t)std::min<u64>(fsz, 4096);
                auto head = readVirtual(fDataOff + fo, probeLen);
                if (fsz > 8192) {
                    auto tail = readVirtual(fDataOff + fo + fsz - 4096, 4096);
                    (void)tail;
                }
                ++sampled;
            }

            std::printf("  [DLC LZ4] TID=%s IVFC=OK BKTR=%zu entries (virtual %.2f MiB -> physical %.2f MiB, %.1f%%)\n",
                        hexU64(tid).c_str(), bktrEntries.size(),
                        virtEnd / (1024.0 * 1024.0), e.size / (1024.0 * 1024.0),
                        100.0 * e.size / std::max<i64>(1, virtEnd));
            std::printf("  [DLC FS]  %zu files across %zu directories (%zu files spot-decompressed OK), %zu mod folder(s):\n",
                        romFiles.size(), dirPaths.size(), sampled, modFileCounts.size());
            for (const auto &[mname, mcnt] : modFileCounts)
                std::printf("            - mods/%s (%d files)\n", mname.c_str(), mcnt);
        }
    }

    // Cross-check EVERY parsed CNMT content record against the actual verified NCAs in the NSP
    for (const auto &cr : cnmtRecords) {
        auto it = verifiedNcas.find(cr.ncaIdHex);
        if (it == verifiedNcas.end())
            throw std::runtime_error("CNMT in " + cr.metaName + " references missing NCA " + cr.ncaIdHex);
        if (it->second.first != cr.sha256)
            throw std::runtime_error("CNMT SHA-256 mismatch for NCA " + cr.ncaIdHex);
        if (it->second.second != cr.size)
            throw std::runtime_error("CNMT size mismatch for NCA " + cr.ncaIdHex);
    }

    if (progCount == 2 && ctrlCount == 2 && metaCount == 3 && dataCount == 1) {
        std::printf("[verify] PASS [Combined]: All 3 titles (2 Apps + 1 Shared LZ4 DLC), 8 NCAs, IVFC, BKTR, NPDM, NACP verified 100%%!\n");
    } else if (progCount == 2 && ctrlCount == 2 && metaCount == 2 && dataCount == 0) {
        std::printf("[verify] PASS [Launchers-Only]: 2 App titles (SP + MP), 6 NCAs, NPDM, NACP verified 100%%!\n");
    } else if (progCount == 0 && ctrlCount == 0 && metaCount == 1 && dataCount == 1) {
        std::printf("[verify] PASS [Assets-DLC-Only]: 1 Shared LZ4 AddOnContent title, 2 NCAs, IVFC, BKTR verified 100%%!\n");
    } else {
        throw std::runtime_error(
            "Unexpected NSP NCA layout (expected Combined 2/2/3/1, Launchers-Only 2/2/2/0, or Assets-DLC-Only 0/0/1/1; got "
            + std::to_string(progCount) + "/" + std::to_string(ctrlCount) + "/"
            + std::to_string(metaCount) + "/" + std::to_string(dataCount) + ")");
    }
    return 0;
}

// ---- `compress-override` Command (OPLZ v1 seekable 64 KiB LZ4 container) ----
#pragma pack(push, 1)
struct OplzHeaderDisk {
    char magic[4];
    u32  version;
    u32  blockSize;
    u32  flags;
    u64  uncompressedSize;
    u32  blockCount;
    u32  reserved;
};
struct OplzBlockEntryDisk {
    u64 physOffset;
    u32 compSize;
    u32 blockFlags;
};
#pragma pack(pop)

int cmdCompressOverride(const std::map<std::string, std::string> &args) {
    const std::string inPath  = args.at("in");
    const std::string outPath = args.at("out");
    const int lz4Chain        = args.count("lz4-chain") ? std::stoi(args.at("lz4-chain")) : 12;

    std::ifstream in(inPath, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open input: " + inPath);
    const u64 fileSize = fs::file_size(inPath);
    const u32 blockCount = fileSize == 0 ? 0 : (u32)((fileSize + kLz4BlockSize - 1) / kLz4BlockSize);

    OplzHeaderDisk hdr{};
    std::memcpy(hdr.magic, "OPLZ", 4);
    hdr.version = 1;
    hdr.blockSize = kLz4BlockSize;
    hdr.flags = 0;
    hdr.uncompressedSize = fileSize;
    hdr.blockCount = blockCount;

    std::vector<OplzBlockEntryDisk> table(blockCount);
    const u64 dataStart = sizeof(OplzHeaderDisk) + (u64)blockCount * sizeof(OplzBlockEntryDisk);

    if (auto p = fs::path(outPath).parent_path(); !p.empty())
        fs::create_directories(p);
    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot create output: " + outPath);
    out.write(reinterpret_cast<const char *>(&hdr), sizeof(hdr));
    if (blockCount > 0)
        out.write(reinterpret_cast<const char *>(table.data()), (std::streamsize)(blockCount * sizeof(OplzBlockEntryDisk)));

    const int numThreads = args.count("threads") ? std::max(1, std::stoi(args.at("threads"))) : defaultWorkerThreads();
    ThreadPool pool(numThreads);
    const size_t waveBlks = (size_t)std::clamp(numThreads * 8, 64, 128);

    struct OplzWorkItem {
        std::vector<u8> raw;
        std::vector<u8> comp;
        u32 blockFlags = 0; // 0=RAW, 1=LZ4, 2=ZERO
    };
    struct OplzScratch {
        Lz4Scratch lz4;
        std::vector<u8> comp;
        std::vector<u8> dec;
        OplzScratch() : comp((size_t)lz4MaxCompressedSize((int)kLz4BlockSize)), dec(kLz4BlockSize) {}
    };
    std::vector<OplzWorkItem> wave(waveBlks);
    std::vector<OplzScratch> scratches((size_t)pool.size());
    u64 curPhys = dataStart;

    for (u32 b0 = 0; b0 < blockCount; b0 += (u32)waveBlks) {
        const size_t cnt = (size_t)std::min<u32>((u32)waveBlks, blockCount - b0);
        for (size_t i = 0; i < cnt; ++i) {
            const size_t want = (size_t)std::min<u64>(kLz4BlockSize, fileSize - (u64)(b0 + i) * kLz4BlockSize);
            wave[i].raw.resize(want);
            if (!in.read(reinterpret_cast<char *>(wave[i].raw.data()), (std::streamsize)want))
                throw std::runtime_error("Short read on " + inPath);
        }
        std::atomic<bool> hadErr{false};
        std::string errMsg;
        std::mutex errMtx;
        pool.parallelFor(cnt, [&](int wid, size_t i) {
            if (hadErr.load(std::memory_order_relaxed)) return;
            auto &sc = scratches[(size_t)wid];
            auto &it = wave[i];
            const size_t want = it.raw.size();
            bool allZero = true;
            for (size_t k = 0; k < want; ++k) { if (it.raw[k] != 0) { allZero = false; break; } }
            if (allZero) {
                it.blockFlags = 2u;
                it.comp.clear();
                return;
            }
            int cLen = lz4CompressBlock(it.raw.data(), (int)want, sc.comp.data(), (int)sc.comp.size(), lz4Chain, &sc.lz4);
            if (cLen > 0 && cLen + 16 < (int)want) {
                int got = lz4DecompressBlock(sc.comp.data(), cLen, sc.dec.data(), (int)want);
                if (got != (int)want || std::memcmp(sc.dec.data(), it.raw.data(), want) != 0) {
                    std::lock_guard<std::mutex> lk(errMtx);
                    hadErr.store(true);
                    errMsg = "OPLZ round-trip check failed on block " + std::to_string(b0 + i);
                    return;
                }
                it.comp.assign(sc.comp.begin(), sc.comp.begin() + cLen);
                it.blockFlags = 1u;
            } else {
                it.comp.clear();
                it.blockFlags = 0u;
            }
        });
        if (hadErr.load()) throw std::runtime_error(errMsg);
        for (size_t i = 0; i < cnt; ++i) {
            const auto &it = wave[i];
            if (it.blockFlags == 2u) {
                table[b0 + i] = {0, 0, 2u};
            } else if (it.blockFlags == 1u) {
                table[b0 + i] = {curPhys, (u32)it.comp.size(), 1u};
                out.write(reinterpret_cast<const char *>(it.comp.data()), (std::streamsize)it.comp.size());
                curPhys += (u64)it.comp.size();
            } else {
                table[b0 + i] = {curPhys, (u32)it.raw.size(), 0u};
                out.write(reinterpret_cast<const char *>(it.raw.data()), (std::streamsize)it.raw.size());
                curPhys += (u64)it.raw.size();
            }
        }
    }

    out.seekp(sizeof(hdr));
    if (blockCount > 0)
        out.write(reinterpret_cast<const char *>(table.data()), (std::streamsize)(blockCount * sizeof(OplzBlockEntryDisk)));
    out.close();

    std::printf("[nsppack] OPLZ override compressed: %s -> %s (%.2f MiB -> %.2f MiB, %.1f%%)\n",
                inPath.c_str(), outPath.c_str(),
                fileSize / (1024.0 * 1024.0), curPhys / (1024.0 * 1024.0),
                fileSize ? (100.0 * curPhys / fileSize) : 100.0);
    return 0;
}

// ---- `self-test` Command (verifies AES-NI/SHA-NI parity vs scalar + LZ4) ----
int cmdSelfTest() {
    std::printf("[self-test] CPU accel: AES-NI=%s, SHA-NI=%s, defaultThreads=%d\n",
                cpuHasAesNi() ? "ON" : "OFF",
                cpuHasShaNi() ? "ON" : "OFF",
                defaultWorkerThreads());

    // 1. SHA-256 hardware vs scalar across multiple sizes
    const size_t shaLens[] = {0, 1, 55, 56, 63, 64, 65, 128, 4096, 16384, (1u << 20) + 17};
    for (size_t len : shaLens) {
        std::vector<u8> buf(len);
        u64 st = 0x123456789ABCDEF0ull ^ len;
        for (size_t i = 0; i < len; ++i) {
            st = st * 6364136223846793005ull + 1442695040888963407ull;
            buf[i] = (u8)(st >> 56);
        }
        auto hHw = Sha256::hash(buf.data(), buf.size());
        auto hSw = Sha256::hashScalar(buf.data(), buf.size());
        if (hHw != hSw)
            throw std::runtime_error("SHA-256 HW vs scalar mismatch at len=" + std::to_string(len));
    }
    // Known NIST FIPS 180-4 vector ("abc")
    auto abc = Sha256::hash("abc", 3);
    if (hexStr(abc.data(), 32) != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        throw std::runtime_error("SHA-256 NIST vector 'abc' mismatch!");

    // 2. AES-128-CTR hardware vs scalar across aligned & unaligned offsets
    const u8 key[16] = {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c};
    Aes128 aes(key);
    const u64 offsets[] = {0, 1, 3, 15, 16, 17, 4097, 65536, 0x1234567ull};
    const size_t aesLens[] = {0, 1, 7, 16, 31, 64, 129, 4096, 65539};
    for (u64 off : offsets) {
        for (size_t len : aesLens) {
            std::vector<u8> a(len), b(len);
            for (size_t i = 0; i < len; ++i) a[i] = b[i] = (u8)((i * 131 + off) & 0xFF);
            aes.cryptCtr(a.data(), a.size(), 0x0000000100000000ull, off);
            aes.cryptCtrScalar(b.data(), b.size(), 0x0000000100000000ull, off);
            if (a != b)
                throw std::runtime_error("AES-128-CTR HW vs scalar mismatch at off=" + std::to_string(off) + " len=" + std::to_string(len));
        }
    }

    // 3. LZ4 with Lz4Scratch round-trip on compressible + incompressible 64 KiB blocks
    Lz4Scratch sc;
    std::vector<u8> comp((size_t)lz4MaxCompressedSize((int)kLz4BlockSize));
    std::vector<u8> dec(kLz4BlockSize);
    std::vector<u8> blk1(kLz4BlockSize);
    for (size_t i = 0; i < blk1.size(); ++i) blk1[i] = (u8)("OpenBLOPS-NX-LZ4-TestPattern-0123456789"[i % 39] ^ ((i >> 10) & 7));
    int c1 = lz4CompressBlock(blk1.data(), (int)blk1.size(), comp.data(), (int)comp.size(), 12, &sc);
    if (c1 <= 0 || c1 >= (int)blk1.size()) throw std::runtime_error("LZ4 compressible block did not shrink");
    int d1 = lz4DecompressBlock(comp.data(), c1, dec.data(), (int)dec.size());
    if (d1 != (int)blk1.size() || dec != blk1) throw std::runtime_error("LZ4 compressible round-trip mismatch");

    std::vector<u8> blk2(kLz4BlockSize);
    u64 st = 0xCAFEBABEDEADBEEFull;
    for (size_t i = 0; i < blk2.size(); ++i) { st = st * 2862933555777941757ull + 3037000493ull; blk2[i] = (u8)(st >> 56); }
    int c2 = lz4CompressBlock(blk2.data(), (int)blk2.size(), comp.data(), (int)comp.size(), 12, &sc);
    if (c2 > 0) {
        int d2 = lz4DecompressBlock(comp.data(), c2, dec.data(), (int)dec.size());
        if (d2 != (int)blk2.size() || dec != blk2) throw std::runtime_error("LZ4 random round-trip mismatch");
    }

    // 4. RSA-2048 PSS SHA-256 sign/verify + negative tamper rejection
    {
        Rsa2048KeyPair rsa;
        u8 msg[0x200];
        for (size_t i = 0; i < sizeof(msg); ++i) msg[i] = (u8)((i * 37 + 11) & 0xFF);
        u8 sig[256] = {};
        rsa.signPssSha256(msg, sizeof(msg), sig);
        if (!verifyRsa2048PssSha256(rsa.modulus.data(), msg, sizeof(msg), sig))
            throw std::runtime_error("RSA-2048 PSS verify failed on valid signature");
        msg[0x55] ^= 0x01;
        if (verifyRsa2048PssSha256(rsa.modulus.data(), msg, sizeof(msg), sig))
            throw std::runtime_error("RSA-2048 PSS verify unexpectedly accepted tampered message!");
    }

    std::printf("[self-test] PASS: SHA-256, AES-128-CTR (HW vs scalar), LZ4 Lz4Scratch, and RSA-2048 PSS verified 100%%!\n");
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc < 2) {
            std::cerr << "Usage: nsppack <pack|verify|compress-override|self-test> [--key value ...]\n";
            return 2;
        }
        std::string cmd = argv[1];
        std::map<std::string, std::string> args;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--", 0) == 0) {
                if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                    args[a.substr(2)] = argv[++i];
                } else {
                    args[a.substr(2)] = "1";
                }
            }
        }
        if (cmd == "pack")              return cmdPack(args);
        if (cmd == "verify")            return cmdVerify(args);
        if (cmd == "compress-override") return cmdCompressOverride(args);
        if (cmd == "self-test")         return cmdSelfTest();
        std::cerr << "Unknown command: " << cmd << "\n";
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "[nsppack] ERROR: " << e.what() << "\n";
        return 1;
    }
}
