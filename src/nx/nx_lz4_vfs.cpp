#include "nx_lz4_vfs.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef __SWITCH__
#include <switch.h>
#include <sys/iosupport.h>
#endif

// Strict, bounds-checked LZ4 raw block decoder (no external lib dependency).
int NX_Lz4DecodeBlock(const uint8_t *src, int srcLen, uint8_t *dst, int dstCap)
{
    if (!src || !dst || srcLen < 0 || dstCap < 0)
        return -1;

    const uint8_t *ip = src;
    const uint8_t *const iend = src + srcLen;
    uint8_t *op = dst;
    uint8_t *const oend = dst + dstCap;

    while (ip < iend)
    {
        const unsigned token = *ip++;
        size_t litLen = token >> 4;
        if (litLen == 15)
        {
            unsigned s;
            do
            {
                if (ip >= iend)
                    return -1;
                s = *ip++;
                litLen += s;
            } while (s == 255);
        }

        if (litLen > static_cast<size_t>(iend - ip) || litLen > static_cast<size_t>(oend - op))
            return -1;

        if (litLen > 0)
        {
            std::memcpy(op, ip, litLen);
            ip += litLen;
            op += litLen;
        }

        if (ip == iend)
            break;

        if (iend - ip < 2)
            return -1;
        const unsigned offset = static_cast<unsigned>(ip[0]) | (static_cast<unsigned>(ip[1]) << 8);
        ip += 2;
        if (offset == 0 || offset > static_cast<size_t>(op - dst))
            return -1;

        size_t matchLen = (token & 0x0Fu) + 4u;
        if ((token & 0x0Fu) == 15u)
        {
            unsigned s;
            do
            {
                if (ip >= iend)
                    return -1;
                s = *ip++;
                matchLen += s;
            } while (s == 255);
        }

        if (matchLen > static_cast<size_t>(oend - op))
            return -1;

        const uint8_t *match = op - offset;
        if (offset >= matchLen)
        {
            std::memcpy(op, match, matchLen);
            op += matchLen;
        }
        else
        {
            for (size_t i = 0; i < matchLen; ++i)
                op[i] = match[i];
            op += matchLen;
        }
    }

    return static_cast<int>(op - dst);
}

#ifdef __SWITCH__
namespace {

constexpr int kCacheSlots = 4;

struct OplzHandle
{
    int               fd = -1;
    uint64_t          uncompressedSize = 0;
    uint32_t          blockSize = 0;
    uint32_t          blockCount = 0;
    NxOplzBlockEntry *table = nullptr;
    uint64_t          pos = 0;
    uint64_t          lruClock = 0;
    uint32_t          slotBlock[kCacheSlots] = { ~0u, ~0u, ~0u, ~0u };
    uint64_t          slotUsed[kCacheSlots] = {};
    uint8_t          *slotBuf[kCacheSlots] = {};
    uint8_t          *scratch = nullptr;
};

static bool s_devRegistered = false;
static devoptab_t s_romlz4Dev = {};

static bool buildBackingPath(const char *path, char *out, size_t outSize)
{
    if (!path || !out || outSize < 16)
        return false;
    const char *rel = path;
    const char *colon = std::strchr(path, ':');
    if (colon)
        rel = colon + 1;
    while (*rel == '/' || *rel == '\\')
        ++rel;
    if (!*rel)
        return false;

    const size_t relLen = std::strlen(rel);
    const bool hasLz4 = (relLen >= 4 && strcasecmp(rel + relLen - 4, ".lz4") == 0);
    int n = hasLz4
        ? std::snprintf(out, outSize, "romfs:/%s", rel)
        : std::snprintf(out, outSize, "romfs:/%s.lz4", rel);
    return n > 0 && static_cast<size_t>(n) < outSize;
}

static bool readAllAt(int fd, uint64_t offset, void *buf, size_t len)
{
    if (lseek(fd, static_cast<off_t>(offset), SEEK_SET) != static_cast<off_t>(offset))
        return false;
    uint8_t *dst = static_cast<uint8_t *>(buf);
    size_t done = 0;
    while (done < len)
    {
        const ssize_t r = read(fd, dst + done, len - done);
        if (r <= 0)
            return false;
        done += static_cast<size_t>(r);
    }
    return true;
}

static void freeHandleData(OplzHandle *h)
{
    if (!h)
        return;
    if (h->fd >= 0)
    {
        close(h->fd);
        h->fd = -1;
    }
    std::free(h->table);
    h->table = nullptr;
    std::free(h->scratch);
    h->scratch = nullptr;
    for (int i = 0; i < kCacheSlots; ++i)
    {
        std::free(h->slotBuf[i]);
        h->slotBuf[i] = nullptr;
    }
}

static bool loadHeader(int fd, NxOplzHeader &hdr)
{
    if (!readAllAt(fd, 0, &hdr, sizeof(hdr)))
        return false;
    if (std::memcmp(hdr.magic, NX_OPLZ_MAGIC, 4) != 0)
        return false;
    if (hdr.version != NX_OPLZ_VERSION)
        return false;
    if (hdr.blockSize == 0 || hdr.blockSize > NX_OPLZ_MAX_BLOCK_SIZE)
        return false;
    const uint64_t expectedBlocks = hdr.uncompressedSize == 0
        ? 0
        : (hdr.uncompressedSize + hdr.blockSize - 1) / hdr.blockSize;
    if (hdr.blockCount != expectedBlocks)
        return false;
    return true;
}

static const uint8_t *fetchBlock(OplzHandle *h, uint32_t blkIndex, uint32_t *outLen)
{
    if (blkIndex >= h->blockCount)
        return nullptr;

    const uint64_t blkStart = static_cast<uint64_t>(blkIndex) * h->blockSize;
    const uint64_t remain = h->uncompressedSize - blkStart;
    const uint32_t expectedLen = static_cast<uint32_t>(std::min<uint64_t>(remain, h->blockSize));
    if (outLen)
        *outLen = expectedLen;

    for (int i = 0; i < kCacheSlots; ++i)
    {
        if (h->slotBlock[i] == blkIndex && h->slotBuf[i])
        {
            h->slotUsed[i] = ++h->lruClock;
            return h->slotBuf[i];
        }
    }

    int victim = 0;
    for (int i = 1; i < kCacheSlots; ++i)
    {
        if (h->slotUsed[i] < h->slotUsed[victim])
            victim = i;
    }

    if (!h->slotBuf[victim])
    {
        h->slotBuf[victim] = static_cast<uint8_t *>(std::malloc(h->blockSize));
        if (!h->slotBuf[victim])
            return nullptr;
    }

    const NxOplzBlockEntry &e = h->table[blkIndex];
    uint8_t *dst = h->slotBuf[victim];

    if (e.blockFlags & NX_OPLZ_BLK_ZERO)
    {
        std::memset(dst, 0, expectedLen);
    }
    else if (e.blockFlags & NX_OPLZ_BLK_LZ4)
    {
        if (e.compSize == 0 || e.compSize > h->blockSize + 1024u)
            return nullptr;
        if (!h->scratch)
        {
            h->scratch = static_cast<uint8_t *>(std::malloc(h->blockSize + 1024u));
            if (!h->scratch)
                return nullptr;
        }
        if (!readAllAt(h->fd, e.physOffset, h->scratch, e.compSize))
            return nullptr;
        const int dec = NX_Lz4DecodeBlock(h->scratch, static_cast<int>(e.compSize), dst, static_cast<int>(expectedLen));
        if (dec != static_cast<int>(expectedLen))
            return nullptr;
    }
    else
    {
        if (e.compSize != expectedLen)
            return nullptr;
        if (!readAllAt(h->fd, e.physOffset, dst, expectedLen))
            return nullptr;
    }

    h->slotBlock[victim] = blkIndex;
    h->slotUsed[victim] = ++h->lruClock;
    return dst;
}

static int romlz4_open_r(struct _reent *r, void *fileStruct, const char *path, int flags, int)
{
    if ((flags & O_ACCMODE) != O_RDONLY)
    {
        r->_errno = EROFS;
        return -1;
    }

    char backing[1024];
    if (!buildBackingPath(path, backing, sizeof(backing)))
    {
        r->_errno = ENOENT;
        return -1;
    }

    const int fd = open(backing, O_RDONLY);
    if (fd < 0)
    {
        r->_errno = errno ? errno : ENOENT;
        return -1;
    }

    NxOplzHeader hdr = {};
    if (!loadHeader(fd, hdr))
    {
        close(fd);
        r->_errno = EIO;
        return -1;
    }

    OplzHandle *h = static_cast<OplzHandle *>(fileStruct);
    new (h) OplzHandle();
    h->fd = fd;
    h->uncompressedSize = hdr.uncompressedSize;
    h->blockSize = hdr.blockSize;
    h->blockCount = hdr.blockCount;

    if (hdr.blockCount > 0)
    {
        const size_t tableBytes = static_cast<size_t>(hdr.blockCount) * sizeof(NxOplzBlockEntry);
        h->table = static_cast<NxOplzBlockEntry *>(std::malloc(tableBytes));
        if (!h->table || !readAllAt(fd, sizeof(NxOplzHeader), h->table, tableBytes))
        {
            freeHandleData(h);
            r->_errno = EIO;
            return -1;
        }
    }

    return 0;
}

static int romlz4_close_r(struct _reent *, void *fdPtr)
{
    OplzHandle *h = static_cast<OplzHandle *>(fdPtr);
    freeHandleData(h);
    return 0;
}

static ssize_t romlz4_read_r(struct _reent *r, void *fdPtr, char *ptr, size_t len)
{
    OplzHandle *h = static_cast<OplzHandle *>(fdPtr);
    if (!h || h->fd < 0)
    {
        r->_errno = EBADF;
        return -1;
    }
    if (h->pos >= h->uncompressedSize || len == 0)
        return 0;

    const size_t toRead = static_cast<size_t>(std::min<uint64_t>(len, h->uncompressedSize - h->pos));
    size_t done = 0;
    while (done < toRead)
    {
        const uint32_t blkIndex = static_cast<uint32_t>(h->pos / h->blockSize);
        const uint32_t blkOff = static_cast<uint32_t>(h->pos % h->blockSize);
        uint32_t blkLen = 0;
        const uint8_t *blkData = fetchBlock(h, blkIndex, &blkLen);
        if (!blkData || blkOff >= blkLen)
        {
            r->_errno = EIO;
            return done > 0 ? static_cast<ssize_t>(done) : -1;
        }
        const size_t chunk = std::min<size_t>(toRead - done, blkLen - blkOff);
        std::memcpy(ptr + done, blkData + blkOff, chunk);
        done += chunk;
        h->pos += chunk;
    }
    return static_cast<ssize_t>(done);
}

static off_t romlz4_seek_r(struct _reent *r, void *fdPtr, off_t pos, int dir)
{
    OplzHandle *h = static_cast<OplzHandle *>(fdPtr);
    if (!h || h->fd < 0)
    {
        r->_errno = EBADF;
        return -1;
    }

    int64_t target = 0;
    switch (dir)
    {
    case SEEK_SET: target = static_cast<int64_t>(pos); break;
    case SEEK_CUR: target = static_cast<int64_t>(h->pos) + static_cast<int64_t>(pos); break;
    case SEEK_END: target = static_cast<int64_t>(h->uncompressedSize) + static_cast<int64_t>(pos); break;
    default:
        r->_errno = EINVAL;
        return -1;
    }
    if (target < 0)
    {
        r->_errno = EINVAL;
        return -1;
    }
    h->pos = static_cast<uint64_t>(target);
    return static_cast<off_t>(h->pos);
}

static int romlz4_fstat_r(struct _reent *r, void *fdPtr, struct stat *st)
{
    OplzHandle *h = static_cast<OplzHandle *>(fdPtr);
    if (!h || h->fd < 0 || !st)
    {
        r->_errno = EBADF;
        return -1;
    }
    std::memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0444;
    st->st_nlink = 1;
    st->st_size = static_cast<off_t>(h->uncompressedSize);
    st->st_blksize = static_cast<blksize_t>(h->blockSize);
    return 0;
}

static int romlz4_stat_r(struct _reent *r, const char *path, struct stat *st)
{
    char backing[1024];
    if (!st || !buildBackingPath(path, backing, sizeof(backing)))
    {
        r->_errno = ENOENT;
        return -1;
    }
    const int fd = open(backing, O_RDONLY);
    if (fd < 0)
    {
        r->_errno = errno ? errno : ENOENT;
        return -1;
    }
    NxOplzHeader hdr = {};
    const bool ok = loadHeader(fd, hdr);
    close(fd);
    if (!ok)
    {
        r->_errno = EIO;
        return -1;
    }
    std::memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0444;
    st->st_nlink = 1;
    st->st_size = static_cast<off_t>(hdr.uncompressedSize);
    st->st_blksize = static_cast<blksize_t>(hdr.blockSize);
    return 0;
}

} // namespace

extern "C" bool NX_Lz4VfsInit(void)
{
    if (s_devRegistered)
        return true;

    std::memset(&s_romlz4Dev, 0, sizeof(s_romlz4Dev));
    s_romlz4Dev.name = "romlz4";
    s_romlz4Dev.structSize = sizeof(OplzHandle);
    s_romlz4Dev.open_r = romlz4_open_r;
    s_romlz4Dev.close_r = romlz4_close_r;
    s_romlz4Dev.read_r = romlz4_read_r;
    s_romlz4Dev.seek_r = romlz4_seek_r;
    s_romlz4Dev.fstat_r = romlz4_fstat_r;
    s_romlz4Dev.stat_r = romlz4_stat_r;

    if (AddDevice(&s_romlz4Dev) < 0)
    {
        std::printf("[nx-lz4vfs] failed to register romlz4: device\n");
        return false;
    }
    s_devRegistered = true;
    std::printf("[nx-lz4vfs] registered romlz4: seekable 64 KiB LZ4 device\n");
    return true;
}

extern "C" void NX_Lz4VfsExit(void)
{
    if (!s_devRegistered)
        return;
    RemoveDevice("romlz4:");
    s_devRegistered = false;
}

extern "C" bool NX_Lz4VfsAvailable(void)
{
    return s_devRegistered;
}
#else
extern "C" bool NX_Lz4VfsInit(void) { return false; }
extern "C" void NX_Lz4VfsExit(void) {}
extern "C" bool NX_Lz4VfsAvailable(void) { return false; }
#endif
