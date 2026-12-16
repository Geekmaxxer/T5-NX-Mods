#pragma once
// Horizon OS binary formats for nsppack:
//   - PFS0 (ExeFS, Meta NCA, NSP container)
//   - Streaming RomFS v1 builder & reader
//   - IVFC 6-level hash tree (dataFirst=true / dataFirst=false)
//   - BucketTree (BKTR v1, 16 KiB nodes, 24-byte compression entries)
//   - NPDM (META + ACID + ACI0 + FAC + FAH with ContentOwnerIds + KAC)
//   - NACP (0x4000-byte control.nacp with StartupUserAccount=1 & AddOnContentBaseId)
//   - CNMT (0x80 Application & 0x82 AddOnContent + .cnmt.xml)

#include "crypto.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace nsppack {

namespace fs = std::filesystem;

inline u64 alignUp(u64 v, u64 a) { return (v + a - 1) & ~(a - 1); }

inline std::string hexStr(const u8 *data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

inline std::string hexU64(u64 v) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)v);
    return buf;
}

// ---- PFS0 (in-memory builder for ExeFS / CNMT, and streaming builder for NSP) ----
struct Pfs0MemFile {
    std::string name;
    std::vector<u8> data;
};

inline std::vector<u8> buildPfs0Memory(const std::vector<Pfs0MemFile> &files) {
    std::string strTab;
    std::vector<u32> strOffs;
    strOffs.reserve(files.size());
    for (const auto &f : files) {
        strOffs.push_back((u32)strTab.size());
        strTab += f.name;
        strTab.push_back('\0');
    }
    const size_t baseHdr = 0x10 + files.size() * 0x18;
    const size_t alignedHdr = (size_t)alignUp(baseHdr + strTab.size(), 0x20);
    const size_t strTabPadded = alignedHdr - baseHdr;
    strTab.resize(strTabPadded, '\0');

    u64 totalData = 0;
    for (const auto &f : files) totalData += f.data.size();

    std::vector<u8> out(alignedHdr + (size_t)totalData, 0);
    std::memcpy(out.data(), "PFS0", 4);
    wr32(out.data() + 4, (u32)files.size());
    wr32(out.data() + 8, (u32)strTabPadded);
    wr32(out.data() + 12, 0);

    u64 dataOff = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        u8 *e = out.data() + 0x10 + i * 0x18;
        wr64(e + 0, dataOff);
        wr64(e + 8, files[i].data.size());
        wr32(e + 16, strOffs[i]);
        wr32(e + 20, 0);
        if (!files[i].data.empty())
            std::memcpy(out.data() + alignedHdr + dataOff, files[i].data.data(), files[i].data.size());
        dataOff += files[i].data.size();
    }
    std::memcpy(out.data() + baseHdr, strTab.data(), strTab.size());
    return out;
}

struct Pfs0ParsedEntry {
    std::string name;
    u64 offset = 0; // relative to PFS0 start
    u64 size = 0;
};

inline std::vector<Pfs0ParsedEntry> parsePfs0Header(const u8 *buf, size_t len) {
    if (len < 0x10 || std::memcmp(buf, "PFS0", 4) != 0)
        throw std::runtime_error("Invalid PFS0 magic");
    u32 count = rd32(buf + 4);
    u32 strSz = rd32(buf + 8);
    u64 strOff = 0x10ull + (u64)count * 0x18ull;
    u64 dataStart = strOff + strSz;
    if (dataStart > len)
        throw std::runtime_error("Truncated PFS0 header");
    std::vector<Pfs0ParsedEntry> res;
    res.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        const u8 *e = buf + 0x10 + i * 0x18;
        u64 off = rd64(e);
        u64 sz = rd64(e + 8);
        u32 soff = rd32(e + 16);
        if (soff >= strSz) throw std::runtime_error("Invalid PFS0 string offset");
        const char *namePtr = reinterpret_cast<const char *>(buf + strOff + soff);
        size_t maxLen = strSz - soff;
        size_t nlen = 0;
        while (nlen < maxLen && namePtr[nlen]) ++nlen;
        res.push_back({std::string(namePtr, nlen), dataStart + off, sz});
    }
    return res;
}

// ---- IVFC 6-level Hash Tree (BlockSize = 0x4000, matching HacBrewPackLZ) ----
struct IvfcResult {
    std::array<i64, 6> levelOffsets{};
    std::array<i64, 6> levelSizes{};
    std::array<u8, 32> masterHash{};
    std::vector<u8>    hashLevels; // concatenated levels 0..4 (each padded to 0x4000)
};

class IvfcBuilder {
public:
    static constexpr size_t BlockSize = 0x4000;
    static constexpr size_t HashSize = 0x20;
    static constexpr int    HashLevelCount = 5;

    IvfcBuilder() : partial_(BlockSize, 0) {}

    void add(const u8 *buf, size_t len) {
        if (partialLen_ > 0) {
            size_t n = std::min(len, BlockSize - partialLen_);
            std::memcpy(partial_.data() + partialLen_, buf, n);
            partialLen_ += n; buf += n; len -= n;
            if (partialLen_ < BlockSize) return;
            hashOne(partial_.data());
            partialLen_ = 0;
        }
        while (len >= BlockSize) {
            hashOne(buf);
            buf += BlockSize;
            len -= BlockSize;
        }
        if (len > 0) {
            std::memcpy(partial_.data(), buf, len);
            partialLen_ = len;
        }
    }

    void appendBlockHashes(const u8 *hashes32, size_t blockCount) {
        if (partialLen_ != 0)
            throw std::runtime_error("appendBlockHashes requires 0x4000-aligned IVFC boundary");
        if (blockCount == 0) return;
        hashes_.insert(hashes_.end(), hashes32, hashes32 + blockCount * HashSize);
    }

    IvfcResult finish(i64 dataSize, bool dataFirst) {
        if (partialLen_ != 0)
            throw std::runtime_error("IVFC input must be 0x4000-aligned");
        if (hashes_.empty()) {
            std::vector<u8> zeroBlk(BlockSize, 0);
            hashOne(zeroBlk.data());
        }
        padVec(hashes_);

        std::array<std::vector<u8>, HashLevelCount - 1> upper;
        const std::vector<u8> *below = &hashes_;
        for (int i = HashLevelCount - 2; i >= 0; --i) {
            size_t blocks = below->size() / BlockSize;
            std::vector<u8> lvl(blocks * HashSize);
            for (size_t b = 0; b < blocks; ++b) {
                auto h = Sha256::hash(below->data() + b * BlockSize, BlockSize);
                std::memcpy(lvl.data() + b * HashSize, h.data(), HashSize);
            }
            padVec(lvl);
            upper[i] = std::move(lvl);
            below = &upper[i];
        }

        IvfcResult res;
        i64 start = dataFirst ? dataSize : 0;
        i64 pos = 0;
        for (int i = 0; i < HashLevelCount; ++i) {
            i64 sz = (i64)(i == HashLevelCount - 1 ? hashes_.size() : upper[i].size());
            res.levelOffsets[i] = start + pos;
            res.levelSizes[i] = sz;
            pos += sz;
        }
        res.levelOffsets[HashLevelCount] = dataFirst ? 0 : pos;
        res.levelSizes[HashLevelCount] = dataSize;

        res.masterHash = Sha256::hash(upper[0].data(), upper[0].size());

        res.hashLevels.reserve((size_t)pos);
        for (int i = 0; i < HashLevelCount - 1; ++i)
            res.hashLevels.insert(res.hashLevels.end(), upper[i].begin(), upper[i].end());
        res.hashLevels.insert(res.hashLevels.end(), hashes_.begin(), hashes_.end());
        return res;
    }

    static void writeIvfcHeader(u8 *fsHdr, const IvfcResult &ivfc) {
        u8 *p = fsHdr + 0x08;
        std::memcpy(p, "IVFC", 4);
        wr32(p + 0x04, 0x20000);
        wr32(p + 0x08, 0x20);
        wr32(p + 0x0C, 7); // 1 master + 6 levels
        for (int i = 0; i < 6; ++i) {
            u8 *lv = p + 0x10 + i * 0x18;
            wr64(lv + 0, (u64)ivfc.levelOffsets[i]);
            wr64(lv + 8, (u64)ivfc.levelSizes[i]);
            wr32(lv + 16, 14); // log2(0x4000)
            wr32(lv + 20, 0);
        }
        std::memset(p + 0xA0, 0, 0x20);                      // fsHdr + 0xA8..0xC8: salt_source
        std::memcpy(p + 0xC0, ivfc.masterHash.data(), 0x20); // fsHdr + 0xC8..0xE8: master_hash
    }

private:
    void hashOne(const u8 *blk) {
        auto h = Sha256::hash(blk, BlockSize);
        hashes_.insert(hashes_.end(), h.begin(), h.end());
    }
    static void padVec(std::vector<u8> &v) {
        size_t rem = v.size() & (BlockSize - 1);
        if (rem) v.resize(v.size() + (BlockSize - rem), 0);
    }
    std::vector<u8> partial_;
    size_t partialLen_ = 0;
    std::vector<u8> hashes_;
};

// ---- BucketTree (BKTR v1, 16 KiB nodes, 24-byte entries — exact HacBrewPackLZ geometry) ----
struct CompressionEntry {
    i64 virtualOffset = 0;
    i64 physicalOffset = 0;
    u8  type = 0;          // 0=None, 1=Zero, 3=Lz4
    int physicalSize = -1; // -1 for None, 0 for Zero, compLen for Lz4
};

namespace BucketTree {
constexpr int NodeSize = 0x4000;
constexpr int EntrySize = 0x18;
constexpr int NodeHeaderSize = 0x10;
constexpr int EntriesPerSet = (NodeSize - NodeHeaderSize) / EntrySize; // 682
constexpr int OffsetsPerNode = (NodeSize - NodeHeaderSize) / 8;        // 2046
constexpr u32 Magic = 0x52544B42u; // "BKTR"
constexpr u32 Version = 1;

inline int divUp(int v, int d) { return (v + d - 1) / d; }
inline int entrySetCount(int entries) { return divUp(entries, EntriesPerSet); }
inline int l2NodeCount(int entries) {
    int sets = entrySetCount(entries);
    if (sets <= OffsetsPerNode) return 0;
    int est = divUp(sets, OffsetsPerNode);
    if (est > OffsetsPerNode) throw std::runtime_error("BucketTree overflow: too many entries");
    return divUp(sets - (OffsetsPerNode - (est - 1)), OffsetsPerNode);
}
inline i64 nodeStorageSize(int entries) { return (1 + l2NodeCount(entries)) * (i64)NodeSize; }
inline i64 entryStorageSize(int entries) { return entrySetCount(entries) * (i64)NodeSize; }

inline void writeHeader(u8 *dst, int entryCount) {
    wr32(dst + 0, Magic);
    wr32(dst + 4, Version);
    wr32(dst + 8, (u32)entryCount);
    wr32(dst + 12, 0);
}

inline std::vector<u8> build(const std::vector<CompressionEntry> &entries, i64 virtualSize) {
    const int total = (int)entries.size();
    const int sets = entrySetCount(total);
    const int l2Nodes = l2NodeCount(total);
    std::vector<u8> table((size_t)(nodeStorageSize(total) + entryStorageSize(total)), 0);
    u8 *entryStorage = table.data() + (1 + l2Nodes) * NodeSize;

    auto writeNodeHdr = [](u8 *node, int idx, int cnt, i64 endOff) {
        wr32(node + 0, (u32)idx);
        wr32(node + 4, (u32)cnt);
        wr64(node + 8, (u64)endOff);
    };
    auto putOff = [](u8 *node, int idx, i64 off) {
        wr64(node + NodeHeaderSize + idx * 8, (u64)off);
    };

    std::vector<i64> setStarts((size_t)sets, 0);
    for (int set = 0; set < sets; ++set) {
        int first = set * EntriesPerSet;
        int count = std::min(EntriesPerSet, total - first);
        i64 end = (first + count < total) ? entries[(size_t)(first + count)].virtualOffset : virtualSize;
        setStarts[(size_t)set] = entries[(size_t)first].virtualOffset;

        u8 *node = entryStorage + set * NodeSize;
        writeNodeHdr(node, set, count, end);
        for (int i = 0; i < count; ++i) {
            u8 *e = node + NodeHeaderSize + i * EntrySize;
            const auto &ent = entries[(size_t)(first + i)];
            wr64(e + 0x00, (u64)ent.virtualOffset);
            wr64(e + 0x08, (u64)ent.physicalOffset);
            e[0x10] = ent.type;
            wr32(e + 0x14, (u32)ent.physicalSize);
        }
    }

    u8 *l1 = table.data();
    if (l2Nodes == 0) {
        writeNodeHdr(l1, 0, sets, virtualSize);
        for (int s = 0; s < sets; ++s) putOff(l1, s, setStarts[(size_t)s]);
        return table;
    }

    int setsOnL1 = OffsetsPerNode - l2Nodes;
    writeNodeHdr(l1, 0, l2Nodes, virtualSize);
    for (int i = 0; i < setsOnL1; ++i) putOff(l1, l2Nodes + i, setStarts[(size_t)i]);
    for (int n = 0; n < l2Nodes; ++n) {
        int first = setsOnL1 + n * OffsetsPerNode;
        int count = std::min(OffsetsPerNode, sets - first);
        i64 end = (first + count < sets) ? setStarts[(size_t)(first + count)] : virtualSize;
        u8 *node = table.data() + (1 + n) * NodeSize;
        writeNodeHdr(node, n, count, end);
        for (int i = 0; i < count; ++i) putOff(node, i, setStarts[(size_t)(first + i)]);
        putOff(l1, n, setStarts[(size_t)first]);
    }
    return table;
}

inline std::vector<CompressionEntry> parse(const u8 *table, size_t tableSize, const u8 header[16], i64 &outVirtualEnd) {
    if (rd32(header) != Magic || rd32(header + 4) > Version)
        throw std::runtime_error("Invalid BKTR header magic/version");
    int entryCount = (int)rd32(header + 8);
    if (entryCount <= 0)
        throw std::runtime_error("Empty BKTR table");
    i64 entryStorage = nodeStorageSize(entryCount);
    int sets = entrySetCount(entryCount);
    if (entryStorage + (i64)sets * NodeSize > (i64)tableSize)
        throw std::runtime_error("BKTR table smaller than required by entryCount");

    std::vector<CompressionEntry> out;
    out.reserve((size_t)entryCount);
    i64 end = 0;
    for (int set = 0; set < sets; ++set) {
        const u8 *node = table + entryStorage + (i64)set * NodeSize;
        int idx = (int)rd32(node);
        int cnt = (int)rd32(node + 4);
        i64 setEnd = rdi64(node + 8);
        if (idx != set || cnt <= 0 || cnt > EntriesPerSet || (int)out.size() + cnt > entryCount || setEnd < end)
            throw std::runtime_error("Corrupted BKTR entry set");
        for (int i = 0; i < cnt; ++i) {
            const u8 *e = node + NodeHeaderSize + i * EntrySize;
            CompressionEntry ce;
            ce.virtualOffset = rdi64(e + 0x00);
            ce.physicalOffset = rdi64(e + 0x08);
            ce.type = e[0x10];
            ce.physicalSize = (int)rd32(e + 0x14);
            out.push_back(ce);
        }
        end = setEnd;
    }
    if ((int)out.size() != entryCount)
        throw std::runtime_error("BKTR entry count mismatch");
    outVirtualEnd = end;
    return out;
}
} // namespace BucketTree

// ---- Streaming RomFS v1 Builder ---------------------------------------------
struct RomFsSourceFile {
    std::string relPath;     // UTF-8 forward-slash relative path without leading '/'
    fs::path    diskPath;    // non-empty if backed by disk file (native wide path on Windows)
    std::vector<u8> memData; // used if diskPath is empty
    u64 size = 0;
    u64 romfsDataOff = 0;    // relative to header.fileDataOff
};

struct RomFsPlan {
    std::vector<u8> headerAndTables; // [0 .. fileDataOff)
    std::vector<RomFsSourceFile> files; // ordered by romfsDataOff
    u64 fileDataOff = 0;
    u64 totalVirtualSize = 0; // aligned to 0x4000 for IVFC/Compression
};

inline u32 romfsBucketCount(u32 entries) {
    if (entries < 3) return 3;
    if (entries < 19) return entries | 1u;
    u32 n = entries;
    while ((n % 2 == 0) || (n % 3 == 0) || (n % 5 == 0) || (n % 7 == 0) ||
           (n % 11 == 0) || (n % 13 == 0) || (n % 17 == 0))
        ++n;
    return n;
}

inline u32 romfsCalcHash(u32 parentOff, const std::string &name) {
    u32 h = parentOff ^ 123456789u;
    for (unsigned char c : name)
        h = ((h >> 5) | (h << 27)) ^ c;
    return h;
}

inline RomFsPlan buildRomFsPlan(std::vector<RomFsSourceFile> inputFiles) {
    struct DirNode {
        std::string name;
        int parent = 0;
        std::vector<int> childDirs;
        std::vector<int> childFiles;
        u32 tableOff = 0;
        u32 nextHash = 0xFFFFFFFFu;
    };

    std::vector<DirNode> dirs;
    dirs.push_back(DirNode{"", 0, {}, {}, 0, 0xFFFFFFFFu});

    // Sort files lexicographically by relPath for deterministic RomFS images.
    std::sort(inputFiles.begin(), inputFiles.end(),
              [](const RomFsSourceFile &a, const RomFsSourceFile &b) { return a.relPath < b.relPath; });

    // Deduplicate paths (keep last) and construct directory tree.
    std::map<std::pair<int, std::string>, int> dirLookup;
    std::vector<RomFsSourceFile> files;
    files.reserve(inputFiles.size());

    for (auto &f : inputFiles) {
        std::string p = f.relPath;
        for (char &c : p) if (c == '\\') c = '/';
        while (!p.empty() && p.front() == '/') p.erase(p.begin());
        if (p.empty()) continue;

        int curDir = 0;
        size_t pos = 0;
        while (true) {
            size_t slash = p.find('/', pos);
            if (slash == std::string::npos) break;
            std::string seg = p.substr(pos, slash - pos);
            pos = slash + 1;
            if (seg.empty()) continue;
            auto key = std::make_pair(curDir, seg);
            auto it = dirLookup.find(key);
            if (it == dirLookup.end()) {
                int newIdx = (int)dirs.size();
                dirs.push_back(DirNode{seg, curDir, {}, {}, 0, 0xFFFFFFFFu});
                dirs[curDir].childDirs.push_back(newIdx);
                dirLookup[key] = newIdx;
                curDir = newIdx;
            } else {
                curDir = it->second;
            }
        }
        std::string leaf = p.substr(pos);
        if (leaf.empty()) continue;
        f.relPath = leaf; // store leaf name in relPath for table writing
        int fIdx = (int)files.size();
        files.push_back(std::move(f));
        dirs[curDir].childFiles.push_back(fIdx);
    }

    // Assign directory table offsets.
    u32 dirTableSize = 0;
    for (auto &d : dirs) {
        d.tableOff = dirTableSize;
        dirTableSize += 0x18u + (u32)alignUp(d.name.size(), 4);
    }

    // Assign file table offsets and data offsets.
    std::vector<u32> fileTableOff(files.size(), 0);
    std::vector<u32> fileParentOff(files.size(), 0);
    std::vector<u32> fileSibling(files.size(), 0xFFFFFFFFu);
    std::vector<u32> fileNextHash(files.size(), 0xFFFFFFFFu);

    u32 fileTableSize = 0;
    u64 dataOff = 0;
    for (size_t di = 0; di < dirs.size(); ++di) {
        for (size_t k = 0; k < dirs[di].childFiles.size(); ++k) {
            int fi = dirs[di].childFiles[k];
            fileParentOff[fi] = dirs[di].tableOff;
            fileTableOff[fi] = fileTableSize;
            fileTableSize += 0x20u + (u32)alignUp(files[fi].relPath.size(), 4);
            files[fi].romfsDataOff = dataOff;
            dataOff = alignUp(dataOff + files[fi].size, 0x10);
        }
    }
    for (const auto &d : dirs) {
        for (size_t k = 0; k + 1 < d.childFiles.size(); ++k)
            fileSibling[d.childFiles[k]] = fileTableOff[d.childFiles[k + 1]];
    }

    // Build hash tables.
    const u32 dirBuckets = romfsBucketCount((u32)dirs.size());
    const u32 fileBuckets = romfsBucketCount((u32)files.size());
    std::vector<u32> dirHash(dirBuckets, 0xFFFFFFFFu);
    std::vector<u32> fileHash(fileBuckets, 0xFFFFFFFFu);

    for (size_t di = 0; di < dirs.size(); ++di) {
        u32 pOff = dirs[dirs[di].parent].tableOff;
        u32 b = romfsCalcHash(pOff, dirs[di].name) % dirBuckets;
        dirs[di].nextHash = dirHash[b];
        dirHash[b] = dirs[di].tableOff;
    }
    for (size_t fi = 0; fi < files.size(); ++fi) {
        u32 b = romfsCalcHash(fileParentOff[fi], files[fi].relPath) % fileBuckets;
        fileNextHash[fi] = fileHash[b];
        fileHash[b] = fileTableOff[fi];
    }

    // Compute RomFS v1 layout:
    //   0x00..0x50: header
    //   0x50..: dirHash, dirTable, fileHash, fileTable, pad to 0x200 -> fileData
    const u64 dirHashOff   = 0x50;
    const u64 dirHashBytes = (u64)dirBuckets * 4;
    const u64 dirTblOff    = alignUp(dirHashOff + dirHashBytes, 4);
    const u64 fileHashOff  = alignUp(dirTblOff + dirTableSize, 4);
    const u64 fileHashBytes= (u64)fileBuckets * 4;
    const u64 fileTblOff   = alignUp(fileHashOff + fileHashBytes, 4);
    const u64 fileDataOff  = alignUp(fileTblOff + fileTableSize, 0x200);

    RomFsPlan plan;
    plan.fileDataOff = fileDataOff;
    plan.totalVirtualSize = alignUp(fileDataOff + dataOff, IvfcBuilder::BlockSize);
    plan.headerAndTables.assign((size_t)fileDataOff, 0);
    u8 *hdr = plan.headerAndTables.data();

    wr64(hdr + 0x00, 0x50);
    wr64(hdr + 0x08, dirHashOff);
    wr64(hdr + 0x10, dirHashBytes);
    wr64(hdr + 0x18, dirTblOff);
    wr64(hdr + 0x20, dirTableSize);
    wr64(hdr + 0x28, fileHashOff);
    wr64(hdr + 0x30, fileHashBytes);
    wr64(hdr + 0x38, fileTblOff);
    wr64(hdr + 0x40, fileTableSize);
    wr64(hdr + 0x48, fileDataOff);

    for (u32 i = 0; i < dirBuckets; ++i) wr32(hdr + dirHashOff + i * 4, dirHash[i]);
    for (size_t di = 0; di < dirs.size(); ++di) {
        const auto &d = dirs[di];
        u32 sib = 0xFFFFFFFFu;
        if (di > 0) {
            const auto &sibs = dirs[d.parent].childDirs;
            for (size_t k = 0; k + 1 < sibs.size(); ++k)
                if (sibs[k] == (int)di) { sib = dirs[sibs[k + 1]].tableOff; break; }
        }
        u8 *p = hdr + dirTblOff + d.tableOff;
        wr32(p + 0x00, dirs[d.parent].tableOff);
        wr32(p + 0x04, sib);
        wr32(p + 0x08, d.childDirs.empty() ? 0xFFFFFFFFu : dirs[d.childDirs[0]].tableOff);
        wr32(p + 0x0C, d.childFiles.empty() ? 0xFFFFFFFFu : fileTableOff[d.childFiles[0]]);
        wr32(p + 0x10, d.nextHash);
        wr32(p + 0x14, (u32)d.name.size());
        if (!d.name.empty()) std::memcpy(p + 0x18, d.name.data(), d.name.size());
    }

    for (u32 i = 0; i < fileBuckets; ++i) wr32(hdr + fileHashOff + i * 4, fileHash[i]);
    for (size_t fi = 0; fi < files.size(); ++fi) {
        u8 *p = hdr + fileTblOff + fileTableOff[fi];
        wr32(p + 0x00, fileParentOff[fi]);
        wr32(p + 0x04, fileSibling[fi]);
        wr64(p + 0x08, files[fi].romfsDataOff);
        wr64(p + 0x10, files[fi].size);
        wr32(p + 0x18, fileNextHash[fi]);
        wr32(p + 0x1C, (u32)files[fi].relPath.size());
        std::memcpy(p + 0x20, files[fi].relPath.data(), files[fi].relPath.size());
    }

    // Order plan.files by romfsDataOff for linear streaming.
    std::sort(files.begin(), files.end(),
              [](const RomFsSourceFile &a, const RomFsSourceFile &b) { return a.romfsDataOff < b.romfsDataOff; });
    plan.files = std::move(files);
    return plan;
}

// ---- NPDM Generator (with FAC + FAH ContentOwnerIds for shared DLC access) ----
inline std::vector<u8> generateMainNpdm(
    const std::string &appName,
    u64 titleId,
    u64 coiMin,
    u64 coiMax,
    const std::vector<u64> &contentOwnerIds,
    bool allCores = false,
    const u8 *acidModulus256 = nullptr)
{
    // Build FAC (for ACID): 44 bytes with CoiCount=0, SdoiCount=0, unrestricted 0..0 ranges
    // (exact match to SciresM's npdmtool.c, hbl.nsp, nsp-forwarder.nro, and retail Horizon 22.0.0 NSPs).
    std::vector<u8> fac(44, 0);
    fac[0] = 1; // Version = 1
    fac[1] = 0; // CoiCount = 0
    fac[2] = 0; // SdoiCount = 0
    wr64(fac.data() + 0x04, 0xFFFFFFFFFFFFFFFFull); // Perms (full app + AOC + SD access)
    // CoiMin/CoiMax/SdoiMin/SdoiMax remain 0 (unrestricted range, matching npdmtool.c)

    // Build FAH (for ACI0): 28 bytes header + ContentOwnerInfo { u32 count; u64 ids[count]; }
    std::vector<u64> sortedCois = contentOwnerIds;
    std::sort(sortedCois.begin(), sortedCois.end());
    sortedCois.erase(std::unique(sortedCois.begin(), sortedCois.end()), sortedCois.end());
    const u32 coiBlobSize = sortedCois.empty() ? 0u : (4u + (u32)sortedCois.size() * 8u);
    std::vector<u8> fah(28 + coiBlobSize, 0);
    wr32(fah.data() + 0x00, 1); // Version = 1
    wr64(fah.data() + 0x04, 0xFFFFFFFFFFFFFFFFull); // Perms
    wr32(fah.data() + 0x0C, 28); // CoiOffset
    wr32(fah.data() + 0x10, coiBlobSize); // CoiSize
    wr32(fah.data() + 0x14, 28 + coiBlobSize); // SdoiOffset
    wr32(fah.data() + 0x18, 0); // SdoiSize
    if (!sortedCois.empty()) {
        wr32(fah.data() + 28, (u32)sortedCois.size());
        for (size_t i = 0; i < sortedCois.size(); ++i)
            wr64(fah.data() + 32 + i * 8, sortedCois[i]);
    }

    // Service Access Control (SAC): wildcard "*" host + client access (matching npdmtool / hacBrewPack).
    std::vector<u8> sac = { 0x80, (u8)'*', 0x00, (u8)'*' };

    // Kernel Access Control (KAC) — Horizon 19.0-22.0+ Application profile:
    //   - CorePriority (type 3): lowestPrio=0x3B (59), highestPrio=0x1C (28), cores [0..2] (or [0..3])
    //   - EnableSystemCalls (type 4): all 8 syscall masks (0x00..0xBF = 0xFFFFFF), matching nsp-forwarder.nro & hbl.nsp
    //   - ApplicationType (type 13): Application (1 -> 0x5FFF)
    //   - MinKernelVersion (type 14): 0x0091 (Horizon 9.1 -> 0x48BFFF, required for MmuFlags=0x37 + SystemResourceSize)
    //   - HandleTableSize (type 15): 0x200 (0x2007FFF)
    //   - DebugFlags (type 16): force_debug_prod=1 (0x4FFFF, matching Horizon 19.0-22.0+ nsp-forwarder.nro)
    //   - MapRegion (type 10): KernelTraceBuffer RO (0x20BFF, matching nsp-forwarder.nro & hbl.nsp)
    std::vector<u32> kacWords;
    // CorePriority: bits[0..3]=0x7, bits[4..9]=LowestThreadPriority(0x3B=59),
    // bits[10..15]=HighestThreadPriority(0x1C=28), bits[16..23]=MinCore(0), bits[24..31]=MaxCore(2 or 3)
    const u32 maxCore = allCores ? 3u : 2u;
    kacWords.push_back(0x07u | (0x3Bu << 4) | (0x1Cu << 10) | (0u << 16) | (maxCore << 24));
    // EnableSystemCalls (type 4: low 5 bits = 0b01111, mask 24 bits [5..28], index [29..31])
    for (u32 idx = 0; idx < 8; ++idx)
        kacWords.push_back(0x0Fu | (0xFFFFFFu << 5) | (idx << 29));
    // ApplicationType (type 13: low 14 bits = 0x1FFF, value [14..16] = 1 Application)
    kacWords.push_back(0x1FFFu | (1u << 14));
    // MinKernelVersion (type 14: low 15 bits = 0x3FFF, value [15..31] = 0x0091 / 9.1)
    kacWords.push_back(0x3FFFu | (0x0091u << 15));
    // HandleTableSize (type 15: low 16 bits = 0x7FFF, value [16..25] = 0x200)
    kacWords.push_back(0x7FFFu | (0x200u << 16));
    // DebugFlags (type 16: low 17 bits = 0xFFFF, value [17..19] = 2 force_debug_prod)
    kacWords.push_back(0xFFFFu | (2u << 17));
    // MapRegion (type 10: low 11 bits = 0x3FF, region[0] = {region_type=1 KernelTraceBuffer, is_ro=1})
    kacWords.push_back(0x03FFu | (((1u & 0x3Fu) | (1u << 6)) << 11));

    std::vector<u8> kac(kacWords.size() * 4);
    for (size_t i = 0; i < kacWords.size(); ++i) wr32(kac.data() + i * 4, kacWords[i]);

    // Build ACID (0x200 sig+modulus + 0x40 header + FAC + SAC + KAC), matching npdmtool.c layout
    const u32 acidFacOff = 0x240;
    const u32 acidSacOff = (u32)alignUp(acidFacOff + fac.size(), 0x10);
    const u32 acidKacOff = (u32)alignUp(acidSacOff + sac.size(), 0x10);
    const u32 acidSize   = acidKacOff + (u32)kac.size();
    std::vector<u8> acid(acidSize, 0);
    if (acidModulus256)
        std::memcpy(acid.data() + 0x100, acidModulus256, 0x100);
    std::memcpy(acid.data() + 0x200, "ACID", 4);
    wr32(acid.data() + 0x204, acidSize - 0x100);
    wr32(acid.data() + 0x20C, 0x01); // IsRetail | PoolPartition=Application (0)
    wr64(acid.data() + 0x210, coiMin);
    wr64(acid.data() + 0x218, coiMax);
    wr32(acid.data() + 0x220, acidFacOff);
    wr32(acid.data() + 0x224, (u32)fac.size());
    wr32(acid.data() + 0x228, acidSacOff);
    wr32(acid.data() + 0x22C, (u32)sac.size());
    wr32(acid.data() + 0x230, acidKacOff);
    wr32(acid.data() + 0x234, (u32)kac.size());
    std::memcpy(acid.data() + acidFacOff, fac.data(), fac.size());
    std::memcpy(acid.data() + acidSacOff, sac.data(), sac.size());
    std::memcpy(acid.data() + acidKacOff, kac.data(), kac.size());

    // Build ACI0 (0x40 header + FAH + SAC + KAC)
    const u32 aci0FahOff = 0x40;
    const u32 aci0SacOff = (u32)alignUp(aci0FahOff + fah.size(), 0x10);
    const u32 aci0KacOff = (u32)alignUp(aci0SacOff + sac.size(), 0x10);
    const u32 aci0Size   = aci0KacOff + (u32)kac.size();
    std::vector<u8> aci0(aci0Size, 0);
    std::memcpy(aci0.data(), "ACI0", 4);
    wr64(aci0.data() + 0x10, titleId);
    wr32(aci0.data() + 0x20, aci0FahOff);
    wr32(aci0.data() + 0x24, (u32)fah.size());
    wr32(aci0.data() + 0x28, aci0SacOff);
    wr32(aci0.data() + 0x2C, (u32)sac.size());
    wr32(aci0.data() + 0x30, aci0KacOff);
    wr32(aci0.data() + 0x34, (u32)kac.size());
    std::memcpy(aci0.data() + aci0FahOff, fah.data(), fah.size());
    std::memcpy(aci0.data() + aci0SacOff, sac.data(), sac.size());
    std::memcpy(aci0.data() + aci0KacOff, kac.data(), kac.size());

    // Build META header (0x80 bytes) + ACID + aligned ACI0 (matching npdmtool.c)
    const u32 metaAcidOff = 0x80;
    const u32 metaAci0Off = (u32)alignUp(metaAcidOff + acid.size(), 0x10);
    const u32 totalSize   = metaAci0Off + (u32)aci0.size();
    std::vector<u8> npdm(totalSize, 0);
    std::memcpy(npdm.data(), "META", 4);
    npdm[0x0C] = 0x37; // Is64Bit | AddressSpace64Bit (39-bit) | OptimizeMemoryAllocation | DisableDeviceAddressSpaceMerge
    npdm[0x0E] = 0x2C; // MainThreadPriority = 44
    npdm[0x0F] = 0x00; // MainThreadCpuId = 0
    wr32(npdm.data() + 0x14, 0x01000000u); // SystemResourceSize = 16 MiB (2 MiB-aligned; kernel slab/page-table pool)
    wr32(npdm.data() + 0x1C, 0x00100000u); // MainThreadStackSize = 1 MiB (matches retail & Horizon 22.0.0 titles)
    (void)appName;
    std::memcpy(npdm.data() + 0x20, "Application", 11); // Standard Switch retail process name
    wr32(npdm.data() + 0x70, metaAci0Off);
    wr32(npdm.data() + 0x74, (u32)aci0.size());
    wr32(npdm.data() + 0x78, metaAcidOff);
    wr32(npdm.data() + 0x7C, (u32)acid.size());
    std::memcpy(npdm.data() + metaAcidOff, acid.data(), acid.size());
    std::memcpy(npdm.data() + metaAci0Off, aci0.data(), aci0.size());
    return npdm;
}

// ---- NACP Generator (0x4000 bytes, StartupUserAccount=1, AddOnContentBaseId) ----
inline std::vector<u8> generateControlNacp(
    const std::string &titleName,
    const std::string &publisher,
    const std::string &version,
    u64 titleId,
    u64 aocBaseId)
{
    std::vector<u8> nacp(0x4000, 0);
    // 16 language entries (0x300 bytes each: 0x200 Name + 0x100 Publisher)
    for (int lang = 0; lang < 16; ++lang) {
        u8 *e = nacp.data() + lang * 0x300;
        std::memcpy(e, titleName.data(), std::min<size_t>(titleName.size(), 0x1FF));
        std::memcpy(e + 0x200, publisher.data(), std::min<size_t>(publisher.size(), 0xFF));
    }
    nacp[0x3025] = 1; // StartupUserAccount = 1 (Required -> triggers Switch profile picker!)
    nacp[0x3026] = 0; // UserAccountSwitchLock = 0
    nacp[0x3027] = 1; // AddOnContentRegistrationType = OnDemand (nx_vfs mounts shared DLC directly via FAH COI)
    wr32(nacp.data() + 0x3028, 0); // AttributeFlag
    wr32(nacp.data() + 0x302C, 0x00000001u); // SupportedLanguageFlag (AmericanEnglish; matches icon_AmericanEnglish.dat)
    wr32(nacp.data() + 0x3030, 0); // ParentalControlFlag
    nacp[0x3034] = 0; // Screenshot = Allow (0=Allow, 1=Deny)
    nacp[0x3035] = 0; // VideoCapture = Disabled
    nacp[0x3036] = 0; // DataLossConfirmation = None
    nacp[0x3037] = 0; // PlayLogPolicy = Open
    wr64(nacp.data() + 0x3038, titleId); // PresenceGroupId
    std::memset(nacp.data() + 0x3040, 0xFF, 0x20); // RatingAge[0x20] = -1 (unrated)
    std::memcpy(nacp.data() + 0x3060, version.data(), std::min<size_t>(version.size(), 15)); // DisplayVersion
    wr64(nacp.data() + 0x3070, aocBaseId); // AddOnContentBaseId
    wr64(nacp.data() + 0x3078, titleId);   // SaveDataOwnerId
    wr64(nacp.data() + 0x3080, 0x0000000000100000ull); // UserAccountSaveDataSize (1 MiB; profiles live on SD)
    wr64(nacp.data() + 0x3088, 0x0000000000100000ull); // UserAccountSaveDataJournalSize (1 MiB)
    // 0x3090..0x30AF: DeviceSaveDataSize, DeviceSaveDataJournalSize, BcatDeliveryCacheStorageSize, ApplicationErrorCodeCategory = 0
    for (int i = 0; i < 8; ++i)
        wr64(nacp.data() + 0x30B0 + i * 8, titleId); // LocalCommunicationId[0..7]
    nacp[0x30F0] = 2; // LogoType = Nintendo
    nacp[0x30F1] = 0; // LogoHandling = Auto
    wr64(nacp.data() + 0x30F8, titleId); // SeedForPseudoDeviceId
    wr64(nacp.data() + 0x3148, 0x0000000000100000ull); // UserAccountSaveDataSizeMax (1 MiB)
    wr64(nacp.data() + 0x3150, 0x0000000000100000ull); // UserAccountSaveDataJournalSizeMax (1 MiB)
    return nacp;
}

// ---- CNMT & .cnmt.xml Generator ---------------------------------------------
struct CnmtContentRecord {
    std::array<u8, 32> sha256{};
    u64 size = 0;
    u8  cnmtType = 0; // 0=Meta, 1=Program, 2=Data, 3=Control
    std::string typeStr; // "Meta", "Program", "Data", "Control"
    u8  idOffset = 0;
};

inline std::vector<u8> generateCnmtBinary(
    u64 titleId,
    u32 version,
    u8  metaType,      // 0x80=Application, 0x82=AddOnContent
    u64 extId,         // patchId for 0x80, applicationId for 0x82
    const std::vector<CnmtContentRecord> &records)
{
    const size_t bodySize = 0x20 + 0x10 + records.size() * 0x38;
    std::vector<u8> out(bodySize + 0x20, 0);
    wr64(out.data() + 0x00, titleId);
    wr32(out.data() + 0x08, version);
    out[0x0C] = metaType;
    wr16(out.data() + 0x0E, 0x10); // ExtendedHeaderSize
    wr16(out.data() + 0x10, (u16)records.size());
    wr16(out.data() + 0x12, 0);    // ContentMetaCount
    out[0x14] = 0;                 // Attributes

    // Extended header (0x10 bytes at 0x20)
    wr64(out.data() + 0x20, extId);
    wr32(out.data() + 0x28, 0);
    wr32(out.data() + 0x2C, 0);

    for (size_t i = 0; i < records.size(); ++i) {
        u8 *r = out.data() + 0x30 + i * 0x38;
        std::memcpy(r + 0x00, records[i].sha256.data(), 32);
        std::memcpy(r + 0x20, records[i].sha256.data(), 16); // NCA ID = first 16 bytes of SHA-256
        u64 sz = records[i].size;
        for (int b = 0; b < 5; ++b) r[0x30 + b] = (u8)((sz >> (b * 8)) & 0xFF);
        r[0x35] = 0; // ContentAttributes
        r[0x36] = records[i].cnmtType;
        r[0x37] = records[i].idOffset;
    }

    auto dig = Sha256::hash(out.data(), bodySize);
    std::memcpy(out.data() + bodySize, dig.data(), 32);
    return out;
}

inline std::string generateCnmtXml(
    const std::string &metaTypeName, // "Application" or "AddOnContent"
    u64 titleId,
    u32 version,
    const std::vector<CnmtContentRecord> &allRecordsIncludingMeta,
    const std::array<u8, 32> &cnmtDigest)
{
    std::ostringstream oss;
    oss << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        << "<ContentMeta>\n"
        << "  <Type>" << metaTypeName << "</Type>\n"
        << "  <Id>0x" << hexU64(titleId) << "</Id>\n"
        << "  <Version>" << version << "</Version>\n"
        << "  <RequiredDownloadSystemVersion>0</RequiredDownloadSystemVersion>\n";
    for (const auto &r : allRecordsIncludingMeta) {
        oss << "  <Content>\n"
            << "    <Type>" << r.typeStr << "</Type>\n"
            << "    <Id>" << hexStr(r.sha256.data(), 16) << "</Id>\n"
            << "    <Size>" << r.size << "</Size>\n"
            << "    <Hash>" << hexStr(r.sha256.data(), 32) << "</Hash>\n"
            << "    <KeyGeneration>0</KeyGeneration>\n"
            << "  </Content>\n";
    }
    oss << "  <Digest>" << hexStr(cnmtDigest.data(), 32) << "</Digest>\n"
        << "  <KeyGenerationMin>0</KeyGenerationMin>\n"
        << "  <RequiredSystemVersion>0</RequiredSystemVersion>\n"
        << "</ContentMeta>\n";
    return oss.str();
}

} // namespace nsppack
