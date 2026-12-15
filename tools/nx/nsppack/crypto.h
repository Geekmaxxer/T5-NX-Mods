#pragma once
// Self-contained AES-128 (ECB, CTR, Nintendo XTS) + SHA-256 + prod.keys parser for nsppack.
// Zero external crypto dependencies; uses hardware AES-NI when available or clean portable tables.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#if defined(_WIN32)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#define NSPPACK_X64 1
#else
#define NSPPACK_X64 0
#endif

namespace nsppack {

#if NSPPACK_X64
inline void queryCpuid(int leaf, int subleaf, int out[4]) {
#if defined(_WIN32)
    __cpuidex(out, leaf, subleaf);
#else
    __cpuid_count(leaf, subleaf, out[0], out[1], out[2], out[3]);
#endif
}

inline bool cpuHasAesNi() {
    static const bool s = [] {
        int r[4] = {};
        queryCpuid(1, 0, r);
        return ((r[2] & (1 << 25)) != 0) && ((r[2] & (1 << 19)) != 0); // AES-NI + SSE4.1
    }();
    return s;
}

inline bool cpuHasShaNi() {
    static const bool s = [] {
        int r0[4] = {}, r1[4] = {}, r7[4] = {};
        queryCpuid(0, 0, r0);
        if (r0[0] < 7) return false;
        queryCpuid(1, 0, r1);
        queryCpuid(7, 0, r7);
        return ((r7[1] & (1 << 29)) != 0) && ((r1[2] & (1 << 19)) != 0) && ((r1[2] & (1 << 9)) != 0);
    }();
    return s;
}

#if defined(__clang__) || defined(__GNUC__)
#define NSPPACK_TARGET_SHA __attribute__((target("sha,ssse3,sse4.1")))
#define NSPPACK_TARGET_AES __attribute__((target("aes,sse4.1")))
#else
#define NSPPACK_TARGET_SHA
#define NSPPACK_TARGET_AES
#endif

// Standard Intel SHA-NI SHA-256 multi-block transform (64-byte blocks).
NSPPACK_TARGET_SHA inline void sha256TransformShaNi(uint32_t state[8], const uint8_t *data, size_t numBlocks) {
    const __m128i shufMask = _mm_set_epi64x(0x0c0d0e0f08090a0bull, 0x0405060700010203ull);

    __m128i tmp = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(&state[0])), 0xB1); // B A D C
    __m128i efgh = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(&state[4])), 0x1B); // H G F E
    __m128i abef = _mm_alignr_epi8(tmp, efgh, 8);  // A B E F (high->low: A,B,E,F)
    __m128i cdgh = _mm_blend_epi16(efgh, tmp, 0xF0); // C D G H

    // Wait: pack precisely as [F,E,B,A] and [H,G,D,C] in lane order (lane0=low .. lane3=high):
    abef = _mm_set_epi32((int)state[0], (int)state[1], (int)state[4], (int)state[5]); // lane3=A,2=B,1=E,0=F
    cdgh = _mm_set_epi32((int)state[2], (int)state[3], (int)state[6], (int)state[7]); // lane3=C,2=D,1=G,0=H

    for (size_t blk = 0; blk < numBlocks; ++blk, data += 64) {
        const __m128i abefSave = abef;
        const __m128i cdghSave = cdgh;

        __m128i msg0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(data + 0)), shufMask);
        __m128i msg1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(data + 16)), shufMask);
        __m128i msg2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(data + 32)), shufMask);
        __m128i msg3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(data + 48)), shufMask);

        __m128i m;
        // Rounds 0..3
        m = _mm_add_epi32(msg0, _mm_set_epi32(0xe9b5dba5, 0xb5c0fbcf, 0x71374491, 0x428a2f98));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);

        // Rounds 4..7
        m = _mm_add_epi32(msg1, _mm_set_epi32(0xab1c5ed5, 0x923f82a4, 0x59f111f1, 0x3956c25b));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg0 = _mm_sha256msg1_epu32(msg0, msg1);

        // Rounds 8..11
        m = _mm_add_epi32(msg2, _mm_set_epi32(0x550c7dc3, 0x243185be, 0x12835b01, 0xd807aa98));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg1 = _mm_sha256msg1_epu32(msg1, msg2);

        // Rounds 12..15
        m = _mm_add_epi32(msg3, _mm_set_epi32(0xc19bf174, 0x9bdc06a7, 0x80deb1fe, 0x72be5d74));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg3, msg2, 4);
        msg0 = _mm_add_epi32(msg0, tmp);
        msg0 = _mm_sha256msg2_epu32(msg0, msg3);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg2 = _mm_sha256msg1_epu32(msg2, msg3);

        // Rounds 16..19
        m = _mm_add_epi32(msg0, _mm_set_epi32(0x240ca1cc, 0x0fc19dc6, 0xefbe4786, 0xe49b69c1));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg0, msg3, 4);
        msg1 = _mm_add_epi32(msg1, tmp);
        msg1 = _mm_sha256msg2_epu32(msg1, msg0);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg3 = _mm_sha256msg1_epu32(msg3, msg0);

        // Rounds 20..23
        m = _mm_add_epi32(msg1, _mm_set_epi32(0x76f988da, 0x5cb0a9dc, 0x4a7484aa, 0x2de92c6f));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg1, msg0, 4);
        msg2 = _mm_add_epi32(msg2, tmp);
        msg2 = _mm_sha256msg2_epu32(msg2, msg1);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg0 = _mm_sha256msg1_epu32(msg0, msg1);

        // Rounds 24..27
        m = _mm_add_epi32(msg2, _mm_set_epi32(0xbf597fc7, 0xb00327c8, 0xa831c66d, 0x983e5152));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg2, msg1, 4);
        msg3 = _mm_add_epi32(msg3, tmp);
        msg3 = _mm_sha256msg2_epu32(msg3, msg2);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg1 = _mm_sha256msg1_epu32(msg1, msg2);

        // Rounds 28..31
        m = _mm_add_epi32(msg3, _mm_set_epi32(0x14292967, 0x06ca6351, 0xd5a79147, 0xc6e00bf3));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg3, msg2, 4);
        msg0 = _mm_add_epi32(msg0, tmp);
        msg0 = _mm_sha256msg2_epu32(msg0, msg3);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg2 = _mm_sha256msg1_epu32(msg2, msg3);

        // Rounds 32..35
        m = _mm_add_epi32(msg0, _mm_set_epi32(0x53380d13, 0x4d2c6dfc, 0x2e1b2138, 0x27b70a85));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg0, msg3, 4);
        msg1 = _mm_add_epi32(msg1, tmp);
        msg1 = _mm_sha256msg2_epu32(msg1, msg0);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg3 = _mm_sha256msg1_epu32(msg3, msg0);

        // Rounds 36..39
        m = _mm_add_epi32(msg1, _mm_set_epi32(0x92722c85, 0x81c2c92e, 0x766a0abb, 0x650a7354));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg1, msg0, 4);
        msg2 = _mm_add_epi32(msg2, tmp);
        msg2 = _mm_sha256msg2_epu32(msg2, msg1);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg0 = _mm_sha256msg1_epu32(msg0, msg1);

        // Rounds 40..43
        m = _mm_add_epi32(msg2, _mm_set_epi32(0xc76c51a3, 0xc24b8b70, 0xa81a664b, 0xa2bfe8a1));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg2, msg1, 4);
        msg3 = _mm_add_epi32(msg3, tmp);
        msg3 = _mm_sha256msg2_epu32(msg3, msg2);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg1 = _mm_sha256msg1_epu32(msg1, msg2);

        // Rounds 44..47
        m = _mm_add_epi32(msg3, _mm_set_epi32(0x106aa070, 0xf40e3585, 0xd6990624, 0xd192e819));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg3, msg2, 4);
        msg0 = _mm_add_epi32(msg0, tmp);
        msg0 = _mm_sha256msg2_epu32(msg0, msg3);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg2 = _mm_sha256msg1_epu32(msg2, msg3);

        // Rounds 48..51
        m = _mm_add_epi32(msg0, _mm_set_epi32(0x34b0bcb5, 0x2748774c, 0x1e376c08, 0x19a4c116));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg0, msg3, 4);
        msg1 = _mm_add_epi32(msg1, tmp);
        msg1 = _mm_sha256msg2_epu32(msg1, msg0);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);
        msg3 = _mm_sha256msg1_epu32(msg3, msg0);

        // Rounds 52..55
        m = _mm_add_epi32(msg1, _mm_set_epi32(0x682e6ff3, 0x5b9cca4f, 0x4ed8aa4a, 0x391c0cb3));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg1, msg0, 4);
        msg2 = _mm_add_epi32(msg2, tmp);
        msg2 = _mm_sha256msg2_epu32(msg2, msg1);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);

        // Rounds 56..59
        m = _mm_add_epi32(msg2, _mm_set_epi32(0x8cc70208, 0x84c87814, 0x78a5636f, 0x748f82ee));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        tmp = _mm_alignr_epi8(msg2, msg1, 4);
        msg3 = _mm_add_epi32(msg3, tmp);
        msg3 = _mm_sha256msg2_epu32(msg3, msg2);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);

        // Rounds 60..63
        m = _mm_add_epi32(msg3, _mm_set_epi32(0xc67178f2, 0xbef9a3f7, 0xa4506ceb, 0x90befffa));
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m);
        m = _mm_shuffle_epi32(m, 0x0E);
        abef = _mm_sha256rnds2_epu32(abef, cdgh, m);

        abef = _mm_add_epi32(abef, abefSave);
        cdgh = _mm_add_epi32(cdgh, cdghSave);
    }

    alignas(16) uint32_t abefOut[4], cdghOut[4];
    _mm_store_si128(reinterpret_cast<__m128i *>(abefOut), abef);
    _mm_store_si128(reinterpret_cast<__m128i *>(cdghOut), cdgh);
    state[0] = abefOut[3]; state[1] = abefOut[2];
    state[2] = cdghOut[3]; state[3] = cdghOut[2];
    state[4] = abefOut[1]; state[5] = abefOut[0];
    state[6] = cdghOut[1]; state[7] = cdghOut[0];
}

NSPPACK_TARGET_AES inline __m128i aes128Enc1Ni(__m128i b, const __m128i r[11]) {
    b = _mm_xor_si128(b, r[0]);
    b = _mm_aesenc_si128(b, r[1]);
    b = _mm_aesenc_si128(b, r[2]);
    b = _mm_aesenc_si128(b, r[3]);
    b = _mm_aesenc_si128(b, r[4]);
    b = _mm_aesenc_si128(b, r[5]);
    b = _mm_aesenc_si128(b, r[6]);
    b = _mm_aesenc_si128(b, r[7]);
    b = _mm_aesenc_si128(b, r[8]);
    b = _mm_aesenc_si128(b, r[9]);
    return _mm_aesenclast_si128(b, r[10]);
}

// 4-way pipelined AES-128-CTR using Intel AES-NI (reuses the 11 standard round keys in rk[176]).
NSPPACK_TARGET_AES inline void aes128CryptCtrAesNi(const uint8_t rk[176], uint8_t *data, size_t len,
                                                   uint64_t upperIv, uint64_t absNcaOffset) {
    __m128i r[11];
    for (int i = 0; i < 11; ++i)
        r[i] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(rk + i * 16));

    auto bswap64 = [](uint64_t x) -> uint64_t {
#if defined(_MSC_VER) && !defined(__clang__)
        return _byteswap_uint64(x);
#else
        return __builtin_bswap64(x);
#endif
    };
    const uint64_t hiBe = bswap64(upperIv);
    auto makeIv = [&](uint64_t ctr) -> __m128i {
        // Little-endian lanes: low64 = bytes 0..7 = big-endian upperIv; high64 = bytes 8..15 = big-endian ctr.
        return _mm_set_epi64x(static_cast<long long>(bswap64(ctr)), static_cast<long long>(hiBe));
    };

    uint64_t ctr = absNcaOffset >> 4;
    size_t pos = 0;
    const size_t skip = static_cast<size_t>(absNcaOffset & 0xFu);
    if (skip) {
        alignas(16) uint8_t ks[16];
        _mm_store_si128(reinterpret_cast<__m128i *>(ks), aes128Enc1Ni(makeIv(ctr++), r));
        size_t n = std::min(len, 16 - skip);
        for (size_t i = 0; i < n; ++i) data[i] ^= ks[skip + i];
        pos += n;
    }

    while (pos + 64 <= len) {
        __m128i b0 = _mm_xor_si128(makeIv(ctr + 0), r[0]);
        __m128i b1 = _mm_xor_si128(makeIv(ctr + 1), r[0]);
        __m128i b2 = _mm_xor_si128(makeIv(ctr + 2), r[0]);
        __m128i b3 = _mm_xor_si128(makeIv(ctr + 3), r[0]);
        ctr += 4;
        for (int rnd = 1; rnd <= 9; ++rnd) {
            b0 = _mm_aesenc_si128(b0, r[rnd]);
            b1 = _mm_aesenc_si128(b1, r[rnd]);
            b2 = _mm_aesenc_si128(b2, r[rnd]);
            b3 = _mm_aesenc_si128(b3, r[rnd]);
        }
        b0 = _mm_aesenclast_si128(b0, r[10]);
        b1 = _mm_aesenclast_si128(b1, r[10]);
        b2 = _mm_aesenclast_si128(b2, r[10]);
        b3 = _mm_aesenclast_si128(b3, r[10]);

        auto *p0 = reinterpret_cast<__m128i *>(data + pos + 0);
        auto *p1 = reinterpret_cast<__m128i *>(data + pos + 16);
        auto *p2 = reinterpret_cast<__m128i *>(data + pos + 32);
        auto *p3 = reinterpret_cast<__m128i *>(data + pos + 48);
        _mm_storeu_si128(p0, _mm_xor_si128(_mm_loadu_si128(p0), b0));
        _mm_storeu_si128(p1, _mm_xor_si128(_mm_loadu_si128(p1), b1));
        _mm_storeu_si128(p2, _mm_xor_si128(_mm_loadu_si128(p2), b2));
        _mm_storeu_si128(p3, _mm_xor_si128(_mm_loadu_si128(p3), b3));
        pos += 64;
    }

    while (pos + 16 <= len) {
        __m128i ks = aes128Enc1Ni(makeIv(ctr++), r);
        auto *p = reinterpret_cast<__m128i *>(data + pos);
        _mm_storeu_si128(p, _mm_xor_si128(_mm_loadu_si128(p), ks));
        pos += 16;
    }

    if (pos < len) {
        alignas(16) uint8_t ks[16];
        _mm_store_si128(reinterpret_cast<__m128i *>(ks), aes128Enc1Ni(makeIv(ctr++), r));
        for (size_t i = 0; pos + i < len; ++i) data[pos + i] ^= ks[i];
    }
}
#else
inline bool cpuHasAesNi() { return false; }
inline bool cpuHasShaNi() { return false; }
#endif

using u8  = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i64 = int64_t;

inline u16 rd16(const u8 *p) { return (u16)p[0] | ((u16)p[1] << 8); }
inline u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline u64 rd64(const u8 *p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }
inline i64 rdi64(const u8 *p) { return static_cast<i64>(rd64(p)); }

inline void wr16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
inline void wr32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
inline void wr64(u8 *p, u64 v) { wr32(p, (u32)v); wr32(p + 4, (u32)(v >> 32)); }
inline void wr64be(u8 *p, u64 v) {
    for (int i = 7; i >= 0; --i) { p[i] = (u8)(v & 0xFF); v >>= 8; }
}

// ---- SHA-256 ----------------------------------------------------------------
class Sha256 {
public:
    Sha256() { reset(); }
    void reset() {
        h_[0]=0x6a09e667; h_[1]=0xbb67ae85; h_[2]=0x3c6ef372; h_[3]=0xa54ff53a;
        h_[4]=0x510e527f; h_[5]=0x9b05688c; h_[6]=0x1f83d9ab; h_[7]=0x5be0cd19;
        bits_ = 0; bufLen_ = 0;
    }
    void update(const void *data, size_t len) {
        const u8 *p = static_cast<const u8 *>(data);
        bits_ += (u64)len * 8u;
        if (bufLen_ > 0) {
            size_t n = std::min(len, 64 - bufLen_);
            std::memcpy(buf_ + bufLen_, p, n);
            bufLen_ += n; p += n; len -= n;
            if (bufLen_ == 64) { transformBlocks(buf_, 1); bufLen_ = 0; }
        }
        if (len >= 64) {
            const size_t nBlks = len >> 6;
            transformBlocks(p, nBlks);
            p += nBlks << 6;
            len &= 63;
        }
        if (len > 0) { std::memcpy(buf_, p, len); bufLen_ = len; }
    }
    void updateScalar(const void *data, size_t len) {
        const u8 *p = static_cast<const u8 *>(data);
        bits_ += (u64)len * 8u;
        if (bufLen_ > 0) {
            size_t n = std::min(len, 64 - bufLen_);
            std::memcpy(buf_ + bufLen_, p, n);
            bufLen_ += n; p += n; len -= n;
            if (bufLen_ == 64) { transform(buf_); bufLen_ = 0; }
        }
        while (len >= 64) { transform(p); p += 64; len -= 64; }
        if (len > 0) { std::memcpy(buf_, p, len); bufLen_ = len; }
    }
    void finish(u8 out[32]) {
        buf_[bufLen_++] = 0x80;
        if (bufLen_ > 56) {
            std::memset(buf_ + bufLen_, 0, 64 - bufLen_);
            transformBlocks(buf_, 1);
            bufLen_ = 0;
        }
        std::memset(buf_ + bufLen_, 0, 56 - bufLen_);
        wr64be(buf_ + 56, bits_);
        transformBlocks(buf_, 1);
        for (int i = 0; i < 8; ++i) {
            out[i*4+0] = (u8)(h_[i] >> 24);
            out[i*4+1] = (u8)(h_[i] >> 16);
            out[i*4+2] = (u8)(h_[i] >> 8);
            out[i*4+3] = (u8)(h_[i]);
        }
    }
    static std::array<u8, 32> hash(const void *data, size_t len) {
        Sha256 s; s.update(data, len);
        std::array<u8, 32> out{}; s.finish(out.data());
        return out;
    }
    static std::array<u8, 32> hashScalar(const void *data, size_t len) {
        Sha256 s; s.updateScalar(data, len);
        // Force scalar finish
        s.buf_[s.bufLen_++] = 0x80;
        if (s.bufLen_ > 56) {
            std::memset(s.buf_ + s.bufLen_, 0, 64 - s.bufLen_);
            s.transform(s.buf_);
            s.bufLen_ = 0;
        }
        std::memset(s.buf_ + s.bufLen_, 0, 56 - s.bufLen_);
        wr64be(s.buf_ + 56, s.bits_);
        s.transform(s.buf_);
        std::array<u8, 32> out{};
        for (int i = 0; i < 8; ++i) {
            out[i*4+0] = (u8)(s.h_[i] >> 24);
            out[i*4+1] = (u8)(s.h_[i] >> 16);
            out[i*4+2] = (u8)(s.h_[i] >> 8);
            out[i*4+3] = (u8)(s.h_[i]);
        }
        return out;
    }
private:
    inline void transformBlocks(const u8 *blocks, size_t count) {
#if NSPPACK_X64
        if (cpuHasShaNi()) {
            sha256TransformShaNi(h_, blocks, count);
            return;
        }
#endif
        for (size_t i = 0; i < count; ++i) transform(blocks + i * 64);
    }
    static inline u32 rotr(u32 x, u32 n) { return (x >> n) | (x << (32 - n)); }
    void transform(const u8 blk[64]) {
        static constexpr u32 K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
        };
        u32 w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = ((u32)blk[i*4]<<24)|((u32)blk[i*4+1]<<16)|((u32)blk[i*4+2]<<8)|blk[i*4+3];
        for (int i = 16; i < 64; ++i) {
            u32 s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15]>>3);
            u32 s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2]>>10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        u32 a=h_[0],b=h_[1],c=h_[2],d=h_[3],e=h_[4],f=h_[5],g=h_[6],hh=h_[7];
        for (int i = 0; i < 64; ++i) {
            u32 S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
            u32 ch = (e & f) ^ ((~e) & g);
            u32 t1 = hh + S1 + ch + K[i] + w[i];
            u32 S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
            u32 maj = (a & b) ^ (a & c) ^ (b & c);
            u32 t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h_[0]+=a; h_[1]+=b; h_[2]+=c; h_[3]+=d; h_[4]+=e; h_[5]+=f; h_[6]+=g; h_[7]+=hh;
    }
    u32 h_[8]{};
    u64 bits_ = 0;
    u8  buf_[64]{};
    size_t bufLen_ = 0;
};

// ---- AES-128 (ECB, CTR, Nintendo XTS) ---------------------------------------
class Aes128 {
public:
    Aes128() = default;
    explicit Aes128(const u8 key[16]) { setKey(key); }

    void setKey(const u8 key[16]) {
        static constexpr u8 rcon[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};
        std::memcpy(rk_, key, 16);
        for (int i = 4; i < 44; ++i) {
            u8 tmp[4];
            std::memcpy(tmp, rk_ + (i - 1) * 4, 4);
            if (i % 4 == 0) {
                u8 t = tmp[0];
                tmp[0] = sbox_[tmp[1]] ^ rcon[i / 4 - 1];
                tmp[1] = sbox_[tmp[2]];
                tmp[2] = sbox_[tmp[3]];
                tmp[3] = sbox_[t];
            }
            for (int j = 0; j < 4; ++j)
                rk_[i * 4 + j] = rk_[(i - 4) * 4 + j] ^ tmp[j];
        }
    }

    void encryptBlock(const u8 in[16], u8 out[16]) const {
        u8 s[16];
        for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk_[i];
        for (int r = 1; r <= 9; ++r) {
            for (int i = 0; i < 16; ++i) s[i] = sbox_[s[i]];
            u8 t[16] = {
                s[0], s[5], s[10], s[15],
                s[4], s[9], s[14], s[3],
                s[8], s[13], s[2], s[7],
                s[12], s[1], s[6], s[11]
            };
            for (int c = 0; c < 4; ++c) {
                u8 a0 = t[c*4+0], a1 = t[c*4+1], a2 = t[c*4+2], a3 = t[c*4+3];
                u8 h = a0 ^ a1 ^ a2 ^ a3;
                s[c*4+0] = a0 ^ h ^ xtime(a0 ^ a1) ^ rk_[r*16 + c*4 + 0];
                s[c*4+1] = a1 ^ h ^ xtime(a1 ^ a2) ^ rk_[r*16 + c*4 + 1];
                s[c*4+2] = a2 ^ h ^ xtime(a2 ^ a3) ^ rk_[r*16 + c*4 + 2];
                s[c*4+3] = a3 ^ h ^ xtime(a3 ^ a0) ^ rk_[r*16 + c*4 + 3];
            }
        }
        for (int i = 0; i < 16; ++i) s[i] = sbox_[s[i]];
        out[0]  = s[0]  ^ rk_[160]; out[1]  = s[5]  ^ rk_[161]; out[2]  = s[10] ^ rk_[162]; out[3]  = s[15] ^ rk_[163];
        out[4]  = s[4]  ^ rk_[164]; out[5]  = s[9]  ^ rk_[165]; out[6]  = s[14] ^ rk_[166]; out[7]  = s[3]  ^ rk_[167];
        out[8]  = s[8]  ^ rk_[168]; out[9]  = s[13] ^ rk_[169]; out[10] = s[2]  ^ rk_[170]; out[11] = s[7]  ^ rk_[171];
        out[12] = s[12] ^ rk_[172]; out[13] = s[1]  ^ rk_[173]; out[14] = s[6]  ^ rk_[174]; out[15] = s[11] ^ rk_[175];
    }

    void decryptBlock(const u8 in[16], u8 out[16]) const {
        u8 s[16];
        for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk_[160 + i];
        for (int r = 9; r >= 1; --r) {
            u8 t[16] = {
                invSbox_[s[0]],  invSbox_[s[13]], invSbox_[s[10]], invSbox_[s[7]],
                invSbox_[s[4]],  invSbox_[s[1]],  invSbox_[s[14]], invSbox_[s[11]],
                invSbox_[s[8]],  invSbox_[s[5]],  invSbox_[s[2]],  invSbox_[s[15]],
                invSbox_[s[12]], invSbox_[s[9]],  invSbox_[s[6]],  invSbox_[s[3]]
            };
            for (int i = 0; i < 16; ++i) t[i] ^= rk_[r * 16 + i];
            for (int c = 0; c < 4; ++c) {
                u8 a0 = t[c*4+0], a1 = t[c*4+1], a2 = t[c*4+2], a3 = t[c*4+3];
                s[c*4+0] = gmul(a0,14)^gmul(a1,11)^gmul(a2,13)^gmul(a3,9);
                s[c*4+1] = gmul(a0,9) ^gmul(a1,14)^gmul(a2,11)^gmul(a3,13);
                s[c*4+2] = gmul(a0,13)^gmul(a1,9) ^gmul(a2,14)^gmul(a3,11);
                s[c*4+3] = gmul(a0,11)^gmul(a1,13)^gmul(a2,9) ^gmul(a3,14);
            }
        }
        out[0]  = invSbox_[s[0]]  ^ rk_[0];  out[1]  = invSbox_[s[13]] ^ rk_[1];
        out[2]  = invSbox_[s[10]] ^ rk_[2];  out[3]  = invSbox_[s[7]]  ^ rk_[3];
        out[4]  = invSbox_[s[4]]  ^ rk_[4];  out[5]  = invSbox_[s[1]]  ^ rk_[5];
        out[6]  = invSbox_[s[14]] ^ rk_[6];  out[7]  = invSbox_[s[11]] ^ rk_[7];
        out[8]  = invSbox_[s[8]]  ^ rk_[8];  out[9]  = invSbox_[s[5]]  ^ rk_[9];
        out[10] = invSbox_[s[2]]  ^ rk_[10]; out[11] = invSbox_[s[15]] ^ rk_[11];
        out[12] = invSbox_[s[12]] ^ rk_[12]; out[13] = invSbox_[s[9]]  ^ rk_[13];
        out[14] = invSbox_[s[6]]  ^ rk_[14]; out[15] = invSbox_[s[3]]  ^ rk_[15];
    }

    // AES-128-CTR for NCA3 section data (offset is absolute byte offset from NCA start).
    void cryptCtrScalar(u8 *data, size_t len, u64 upperIv, u64 absNcaOffset) const {
        u8 iv[16];
        wr64be(iv, upperIv);
        u64 ctr = absNcaOffset >> 4;
        size_t pos = 0;
        size_t skip = static_cast<size_t>(absNcaOffset & 0xFu);
        if (skip) {
            u8 ks[16];
            wr64be(iv + 8, ctr++);
            encryptBlock(iv, ks);
            size_t n = std::min(len, 16 - skip);
            for (size_t i = 0; i < n; ++i) data[i] ^= ks[skip + i];
            pos += n;
        }
        while (pos + 16 <= len) {
            u8 ks[16];
            wr64be(iv + 8, ctr++);
            encryptBlock(iv, ks);
            for (int i = 0; i < 16; ++i) data[pos + i] ^= ks[i];
            pos += 16;
        }
        if (pos < len) {
            u8 ks[16];
            wr64be(iv + 8, ctr++);
            encryptBlock(iv, ks);
            for (size_t i = 0; pos + i < len; ++i) data[pos + i] ^= ks[i];
        }
    }

    void cryptCtr(u8 *data, size_t len, u64 upperIv, u64 absNcaOffset) const {
#if NSPPACK_X64
        if (cpuHasAesNi()) {
            aes128CryptCtrAesNi(rk_, data, len, upperIv, absNcaOffset);
            return;
        }
#endif
        cryptCtrScalar(data, len, upperIv, absNcaOffset);
    }

private:
    static inline u8 xtime(u8 x) { return (u8)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
    static inline u8 gmul(u8 a, u8 b) {
        u8 p = 0;
        for (int i = 0; i < 8; ++i) {
            if (b & 1) p ^= a;
            a = xtime(a);
            b >>= 1;
        }
        return p;
    }
    u8 rk_[176]{};
    static constexpr u8 sbox_[256] = {
        0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
        0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
        0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
        0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
        0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
        0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
        0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
        0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
        0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
        0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
        0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
        0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
        0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
        0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
        0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
        0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
    };
    static constexpr u8 invSbox_[256] = {
        0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
        0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
        0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
        0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
        0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
        0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
        0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
        0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
        0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
        0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
        0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
        0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
        0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
        0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
        0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
        0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d
    };
};

// Nintendo AES-128-XTS (big-endian 128-bit sector number tweak, 0x200-byte sectors).
class AesXtsNintendo {
public:
    explicit AesXtsNintendo(const u8 key32[32]) : data_(key32), tweak_(key32 + 16) {}

    void encryptHeader(u8 *buf, size_t len, u64 startSector = 0) const {
        crypt(buf, len, startSector, true);
    }
    void decryptHeader(u8 *buf, size_t len, u64 startSector = 0) const {
        crypt(buf, len, startSector, false);
    }

private:
    static void gfMulX(u8 tweak[16]) {
        u8 carry = (tweak[15] & 0x80) ? 0x87 : 0;
        for (int i = 15; i > 0; --i)
            tweak[i] = (u8)((tweak[i] << 1) | (tweak[i - 1] >> 7));
        tweak[0] = (u8)((tweak[0] << 1) ^ carry);
    }
    void crypt(u8 *buf, size_t len, u64 startSector, bool enc) const {
        for (size_t off = 0; off < len; off += 0x200, ++startSector) {
            u8 t[16] = {};
            wr64be(t + 8, startSector);
            tweak_.encryptBlock(t, t);
            size_t secLen = std::min<size_t>(0x200, len - off);
            for (size_t b = 0; b + 16 <= secLen; b += 16) {
                u8 tmp[16];
                for (int i = 0; i < 16; ++i) tmp[i] = buf[off + b + i] ^ t[i];
                if (enc) data_.encryptBlock(tmp, tmp);
                else     data_.decryptBlock(tmp, tmp);
                for (int i = 0; i < 16; ++i) buf[off + b + i] = tmp[i] ^ t[i];
                gfMulX(t);
            }
        }
    }
    Aes128 data_;
    Aes128 tweak_;
};

// ---- prod.keys loader (NEVER prints key values) -----------------------------
struct Keyset {
    std::array<u8, 32> headerKey{};
    bool hasHeaderKey = false;
    std::map<int, std::array<u8, 16>> kakApp; // key_area_key_application_XX

    static bool parseHex(const std::string &hex, u8 *out, size_t expectedBytes) {
        if (hex.size() != expectedBytes * 2) return false;
        auto nib = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        for (size_t i = 0; i < expectedBytes; ++i) {
            int hi = nib(hex[i * 2]), lo = nib(hex[i * 2 + 1]);
            if (hi < 0 || lo < 0) return false;
            out[i] = (u8)((hi << 4) | lo);
        }
        return true;
    }

    static Keyset load(const std::string &path) {
        std::ifstream f(path);
        if (!f) throw std::runtime_error("Cannot open keyset file: " + path);
        Keyset ks;
        std::string line;
        while (std::getline(f, line)) {
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            auto trim = [](std::string s) {
                size_t a = 0; while (a < s.size() && std::isspace((unsigned char)s[a])) ++a;
                size_t b = s.size(); while (b > a && std::isspace((unsigned char)s[b-1])) --b;
                return s.substr(a, b - a);
            };
            std::string k = trim(line.substr(0, eq));
            std::string v = trim(line.substr(eq + 1));
            for (char &c : k) c = (char)std::tolower((unsigned char)c);
            if (k == "header_key") {
                if (parseHex(v, ks.headerKey.data(), 32))
                    ks.hasHeaderKey = true;
            } else if (k.rfind("key_area_key_application_", 0) == 0 && k.size() == 27) {
                int gen = std::stoi(k.substr(25), nullptr, 16);
                std::array<u8, 16> kak{};
                if (parseHex(v, kak.data(), 16))
                    ks.kakApp[gen] = kak;
            }
        }
        if (!ks.hasHeaderKey || ks.kakApp.find(0) == ks.kakApp.end())
            throw std::runtime_error("Keyset missing header_key or key_area_key_application_00");
        return ks;
    }
};

} // namespace nsppack
