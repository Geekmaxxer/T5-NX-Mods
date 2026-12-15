#pragma once
// Self-contained LZ4 block compressor (fast + hash-chain HC) and strict bounds-checked decoder.
// Compatible with Horizon OS 12.0+ LZ4 RomFS NCA blocks and OpenBLOPS-NX OPLZ override blocks.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nsppack {

inline int lz4MaxCompressedSize(int srcSize) {
    return srcSize + (srcSize / 255) + 16;
}

inline int lz4DecompressBlock(const uint8_t *src, int srcLen, uint8_t *dst, int dstCap) {
    if (!src || !dst || srcLen < 0 || dstCap < 0) return -1;
    const uint8_t *ip = src;
    const uint8_t *const iend = src + srcLen;
    uint8_t *op = dst;
    uint8_t *const oend = dst + dstCap;

    while (ip < iend) {
        const unsigned token = *ip++;
        size_t litLen = token >> 4;
        if (litLen == 15) {
            unsigned s;
            do {
                if (ip >= iend) return -1;
                s = *ip++;
                litLen += s;
            } while (s == 255);
        }
        if (litLen > static_cast<size_t>(iend - ip) || litLen > static_cast<size_t>(oend - op))
            return -1;
        if (litLen > 0) {
            std::memcpy(op, ip, litLen);
            ip += litLen;
            op += litLen;
        }
        if (ip == iend) break;
        if (iend - ip < 2) return -1;
        const unsigned offset = static_cast<unsigned>(ip[0]) | (static_cast<unsigned>(ip[1]) << 8);
        ip += 2;
        if (offset == 0 || offset > static_cast<size_t>(op - dst)) return -1;

        size_t matchLen = (token & 0x0Fu) + 4u;
        if ((token & 0x0Fu) == 15u) {
            unsigned s;
            do {
                if (ip >= iend) return -1;
                s = *ip++;
                matchLen += s;
            } while (s == 255);
        }
        if (matchLen > static_cast<size_t>(oend - op)) return -1;
        const uint8_t *match = op - offset;
        if (offset >= matchLen) {
            std::memcpy(op, match, matchLen);
            op += matchLen;
        } else {
            for (size_t i = 0; i < matchLen; ++i) op[i] = match[i];
            op += matchLen;
        }
    }
    return static_cast<int>(op - dst);
}

// Reusable per-worker scratch buffers for lz4CompressBlock (eliminates per-block heap allocs).
struct Lz4Scratch {
    static constexpr int kHashSize = 1 << 14;
    int32_t head[kHashSize];
    std::vector<int32_t> prev;
};

// Hash-chain LZ4 compressor (tunable maxChain: 1=fast, 16=high-ratio HC-like for 64 KiB blocks).
inline int lz4CompressBlock(const uint8_t *src, int srcLen, uint8_t *dst, int dstCap, int maxChain = 12,
                            Lz4Scratch *scratch = nullptr) {
    if (!src || !dst || srcLen < 0 || dstCap <= 0) return 0;
    if (srcLen == 0) return 0;

    auto readU32 = [](const uint8_t *p) -> uint32_t {
        uint32_t v; std::memcpy(&v, p, 4); return v;
    };
    auto readU64 = [](const uint8_t *p) -> uint64_t {
        uint64_t v; std::memcpy(&v, p, 8); return v;
    };
    auto matchCount = [&](const uint8_t *a, const uint8_t *b, int maxLen) -> int {
        int len = 4;
        while (len + 8 <= maxLen) {
            uint64_t diff = readU64(a + len) ^ readU64(b + len);
            if (diff != 0) {
#if defined(_MSC_VER) && !defined(__clang__)
                unsigned long idx = 0;
                _BitScanForward64(&idx, diff);
                return len + (int)(idx >> 3);
#else
                return len + (__builtin_ctzll(diff) >> 3);
#endif
            }
            len += 8;
        }
        while (len < maxLen && a[len] == b[len])
            ++len;
        return len;
    };
    auto hash4 = [](uint32_t v) -> uint32_t {
        return (v * 2654435761u) >> 18; // 14-bit table = 16384 buckets
    };

    constexpr int kMaxDist = 65535;

    Lz4Scratch localScratch;
    Lz4Scratch &sc = scratch ? *scratch : localScratch;
    std::memset(sc.head, -1, sizeof(sc.head));
    if (static_cast<int>(sc.prev.size()) < srcLen)
        sc.prev.resize(static_cast<size_t>(srcLen));
    std::memset(sc.prev.data(), -1, static_cast<size_t>(srcLen) * sizeof(int32_t));
    int32_t *const head = sc.head;
    int32_t *const prev = sc.prev.data();

    auto insertPos = [&](int pos) {
        if (pos + 4 <= srcLen) {
            uint32_t h = hash4(readU32(src + pos));
            prev[pos] = head[h];
            head[h] = pos;
        }
    };

    uint8_t *op = dst;
    uint8_t *const oend = dst + dstCap;
    const int mflimit = srcLen - 12;
    const int matchlimit = srcLen - 5;

    int anchor = 0;
    int ip = 0;

    auto emitSequence = [&](int litStart, int litLen, int matchOff, int matchLen) -> bool {
        const size_t needed = 1u + (litLen >= 15 ? (litLen - 15) / 255 + 1 : 0) + litLen
                            + (matchLen > 0 ? (2u + (matchLen - 4 >= 15 ? (matchLen - 19) / 255 + 1 : 0)) : 0);
        if (static_cast<size_t>(oend - op) < needed) return false;

        uint8_t *tokenPtr = op++;
        uint8_t token = static_cast<uint8_t>(std::min(litLen, 15) << 4);
        if (litLen >= 15) {
            int rem = litLen - 15;
            while (rem >= 255) { *op++ = 255; rem -= 255; }
            *op++ = static_cast<uint8_t>(rem);
        }
        if (litLen > 0) {
            std::memcpy(op, src + litStart, static_cast<size_t>(litLen));
            op += litLen;
        }
        if (matchLen == 0) {
            *tokenPtr = token;
            return true;
        }
        *op++ = static_cast<uint8_t>(matchOff & 0xFF);
        *op++ = static_cast<uint8_t>((matchOff >> 8) & 0xFF);
        int ml = matchLen - 4;
        token |= static_cast<uint8_t>(std::min(ml, 15));
        *tokenPtr = token;
        if (ml >= 15) {
            int rem = ml - 15;
            while (rem >= 255) { *op++ = 255; rem -= 255; }
            *op++ = static_cast<uint8_t>(rem);
        }
        return true;
    };

    while (ip <= mflimit) {
        uint32_t cur4 = readU32(src + ip);
        uint32_t h = hash4(cur4);
        int32_t cand = head[h];
        prev[ip] = cand;
        head[h] = ip;

        int bestLen = 0;
        int bestOff = 0;
        int steps = maxChain;
        const int maxHere = matchlimit - ip;
        while (cand >= 0 && (ip - cand) <= kMaxDist && steps-- > 0) {
            if (readU32(src + cand) == cur4) {
                int len = matchCount(src + cand, src + ip, maxHere);
                if (len > bestLen) {
                    bestLen = len;
                    bestOff = ip - cand;
                    if (len >= maxHere) break;
                }
            }
            cand = prev[cand];
        }

        if (bestLen >= 4) {
            // Lazy match check at ip + 1 for better compression ratio (HC-like).
            if (maxChain > 1 && ip + 1 <= mflimit) {
                uint32_t next4 = readU32(src + ip + 1);
                uint32_t nh = hash4(next4);
                int32_t ncand = head[nh];
                int nBest = 0;
                int nsteps = maxChain / 2;
                const int maxNext = matchlimit - (ip + 1);
                while (ncand >= 0 && (ip + 1 - ncand) <= kMaxDist && nsteps-- > 0) {
                    if (readU32(src + ncand) == next4) {
                        int len = matchCount(src + ncand, src + ip + 1, maxNext);
                        if (len > nBest) {
                            nBest = len;
                            if (len >= maxNext) break;
                        }
                    }
                    ncand = prev[ncand];
                }
                if (nBest > bestLen + 1) {
                    ++ip;
                    continue;
                }
            }

            if (!emitSequence(anchor, ip - anchor, bestOff, bestLen))
                return 0;
            int nextIp = ip + bestLen;
            for (int p = ip + 1; p < nextIp && p <= mflimit; ++p)
                insertPos(p);
            ip = nextIp;
            anchor = ip;
        } else {
            ++ip;
        }
    }

    // Last literals (required by LZ4 spec: last 5 bytes are always literals).
    if (!emitSequence(anchor, srcLen - anchor, 0, 0))
        return 0;

    return static_cast<int>(op - dst);
}

} // namespace nsppack
