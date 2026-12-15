#pragma once

#include <cstddef>
#include <cstdint>

// Seekable 64 KiB block-indexed LZ4 container ("OPLZ" v1) for transparent
// post-install compressed assets placed in romfs:/ (e.g. .iwd.lz4, .kbz.lz4,
// .bik.lz4, .bmp.lz4). Registered on Switch as the "romlz4:" devoptab device.

inline constexpr char NX_OPLZ_MAGIC[4] = { 'O', 'P', 'L', 'Z' };
inline constexpr uint32_t NX_OPLZ_VERSION = 1u;
inline constexpr uint32_t NX_OPLZ_DEFAULT_BLOCK_SIZE = 0x10000u; // 64 KiB
inline constexpr uint32_t NX_OPLZ_MAX_BLOCK_SIZE = 0x10000u;

enum NxOplzBlockFlags : uint32_t
{
    NX_OPLZ_BLK_RAW  = 0u,
    NX_OPLZ_BLK_LZ4  = 1u << 0,
    NX_OPLZ_BLK_ZERO = 1u << 1,
};

struct NxOplzHeader
{
    char     magic[4];
    uint32_t version;
    uint32_t blockSize;
    uint32_t flags;
    uint64_t uncompressedSize;
    uint32_t blockCount;
    uint32_t reserved;
};
static_assert(sizeof(NxOplzHeader) == 32, "NxOplzHeader must be 32 bytes");

struct NxOplzBlockEntry
{
    uint64_t physOffset;
    uint32_t compSize;
    uint32_t blockFlags;
};
static_assert(sizeof(NxOplzBlockEntry) == 16, "NxOplzBlockEntry must be 16 bytes");

// Strict, bounds-checked LZ4 raw block decoder. Returns decoded byte count or -1.
int NX_Lz4DecodeBlock(const uint8_t *src, int srcLen, uint8_t *dst, int dstCap);

#ifdef __cplusplus
extern "C" {
#endif

// Register/unregister the "romlz4:" devoptab device on Switch.
bool NX_Lz4VfsInit(void);
void NX_Lz4VfsExit(void);
bool NX_Lz4VfsAvailable(void);

#ifdef __cplusplus
}
#endif
