#include "nx_mod_loader.h"
#include "nx_mod_hooks.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#ifdef __SWITCH__
#include <switch.h>
#endif

// Standard ELF64 structures (self-contained so host unit tests work on Windows too).
namespace {

struct Elf64Dyn
{
    int64_t  d_tag;
    uint64_t d_val;
};

struct Elf64Sym
{
    uint32_t st_name;
    uint8_t  st_info;
    uint8_t  st_other;
    uint16_t st_shndx;
    uint64_t st_value;
    uint64_t st_size;
};

struct Elf64Rela
{
    uint64_t r_offset;
    uint64_t r_info;
    int64_t  r_addend;
};

struct Mod0Header
{
    uint32_t magic;      // "MOD0" = 0x30444F4D
    int32_t  dynamicOff;
    int32_t  bssStartOff;
    int32_t  bssEndOff;
    int32_t  ehFrameHdrStartOff;
    int32_t  ehFrameHdrEndOff;
    int32_t  moduleObjectOff;
};

constexpr int64_t  kDtNull     = 0;
constexpr int64_t  kDtPltRelSz = 2;
constexpr int64_t  kDtHash     = 4;
constexpr int64_t  kDtStrTab   = 5;
constexpr int64_t  kDtSymTab   = 6;
constexpr int64_t  kDtRela     = 7;
constexpr int64_t  kDtRelaSz   = 8;
constexpr int64_t  kDtJmpRel   = 23;
constexpr int64_t  kDtRelrSz   = 35;
constexpr int64_t  kDtRelr     = 36;
constexpr int64_t  kDtGnuHash  = 0x6ffffef5;

constexpr uint32_t kRAarch64Abs64    = 257;
constexpr uint32_t kRAarch64GlobDat  = 1025;
constexpr uint32_t kRAarch64JumpSlot = 1026;
constexpr uint32_t kRAarch64Relative = 1027;

struct DynTableInfo
{
    uintptr_t       base = 0;
    const Elf64Sym *symtab = nullptr;
    const char     *strtab = nullptr;
    const uint32_t *hash = nullptr;
    const uint32_t *gnuHash = nullptr;
    const Elf64Rela *rela = nullptr;
    size_t          relaSz = 0;
    const Elf64Rela *jmprel = nullptr;
    size_t          jmprelSz = 0;
    const uint64_t *relr = nullptr;
    size_t          relrSz = 0;
};

static uint32_t gnuHashFunc(const char *name)
{
    uint32_t h = 5381u;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(name); *p; ++p)
        h = (h << 5) + h + *p;
    return h;
}

static uint32_t sysvHashFunc(const char *name)
{
    uint32_t h = 0;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(name); *p; ++p)
    {
        h = (h << 4) + *p;
        const uint32_t g = h & 0xF0000000u;
        if (g)
            h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static bool parseDynamic(uintptr_t base, const Elf64Dyn *dyn, DynTableInfo &out)
{
    out = {};
    out.base = base;
    if (!dyn)
        return false;

    auto rebasePtr = [base](uint64_t val) -> uintptr_t {
        return (base != 0 && val >= base) ? static_cast<uintptr_t>(val)
                                          : (base + static_cast<uintptr_t>(val));
    };

    for (const Elf64Dyn *d = dyn; d->d_tag != kDtNull; ++d)
    {
        switch (d->d_tag)
        {
        case kDtSymTab:   out.symtab   = reinterpret_cast<const Elf64Sym *>(rebasePtr(d->d_val)); break;
        case kDtStrTab:   out.strtab   = reinterpret_cast<const char *>(rebasePtr(d->d_val)); break;
        case kDtHash:     out.hash     = reinterpret_cast<const uint32_t *>(rebasePtr(d->d_val)); break;
        case kDtGnuHash:  out.gnuHash  = reinterpret_cast<const uint32_t *>(rebasePtr(d->d_val)); break;
        case kDtRela:     out.rela     = reinterpret_cast<const Elf64Rela *>(rebasePtr(d->d_val)); break;
        case kDtRelaSz:   out.relaSz   = static_cast<size_t>(d->d_val); break;
        case kDtJmpRel:   out.jmprel   = reinterpret_cast<const Elf64Rela *>(rebasePtr(d->d_val)); break;
        case kDtPltRelSz: out.jmprelSz = static_cast<size_t>(d->d_val); break;
        case kDtRelr:     out.relr     = reinterpret_cast<const uint64_t *>(rebasePtr(d->d_val)); break;
        case kDtRelrSz:   out.relrSz   = static_cast<size_t>(d->d_val); break;
        default: break;
        }
    }
    return out.symtab != nullptr && out.strtab != nullptr;
}

static uintptr_t lookupSymbol(const DynTableInfo &host, const char *name)
{
    if (!name || !*name || !host.symtab || !host.strtab)
        return 0;

    if (host.gnuHash)
    {
        const uint32_t nbuckets   = host.gnuHash[0];
        const uint32_t symoffset  = host.gnuHash[1];
        const uint32_t bloomSize  = host.gnuHash[2];
        const uint32_t bloomShift = host.gnuHash[3];
        const uint64_t *bloom     = reinterpret_cast<const uint64_t *>(host.gnuHash + 4);
        const uint32_t *buckets   = reinterpret_cast<const uint32_t *>(bloom + bloomSize);
        const uint32_t *chains    = buckets + nbuckets;

        const uint32_t h = gnuHashFunc(name);
        if (bloomSize > 0 && nbuckets > 0)
        {
            const uint64_t word = bloom[(h / 64u) % bloomSize];
            const uint64_t mask = (1ull << (h % 64u)) | (1ull << ((h >> bloomShift) % 64u));
            if ((word & mask) == mask)
            {
                uint32_t idx = buckets[h % nbuckets];
                if (idx >= symoffset)
                {
                    for (;;)
                    {
                        const uint32_t chainHash = chains[idx - symoffset];
                        if ((chainHash | 1u) == (h | 1u))
                        {
                            const Elf64Sym &s = host.symtab[idx];
                            if (s.st_shndx != 0 && std::strcmp(host.strtab + s.st_name, name) == 0)
                                return host.base + s.st_value;
                        }
                        if (chainHash & 1u)
                            break;
                        ++idx;
                    }
                }
            }
        }
    }

    if (host.hash)
    {
        const uint32_t nbuckets = host.hash[0];
        const uint32_t nchains  = host.hash[1];
        const uint32_t *buckets = host.hash + 2;
        const uint32_t *chains  = buckets + nbuckets;
        if (nbuckets > 0)
        {
            const uint32_t h = sysvHashFunc(name);
            for (uint32_t idx = buckets[h % nbuckets]; idx != 0 && idx < nchains; idx = chains[idx])
            {
                const Elf64Sym &s = host.symtab[idx];
                if (s.st_shndx != 0 && std::strcmp(host.strtab + s.st_name, name) == 0)
                    return host.base + s.st_value;
            }
        }
    }

    return 0;
}

static bool applyRelr(uintptr_t base, const uint64_t *relr, size_t relrSz)
{
    if (!relr || relrSz == 0)
        return true;
    const size_t count = relrSz / sizeof(uint64_t);
    uint64_t *where = nullptr;
    for (size_t i = 0; i < count; ++i)
    {
        const uint64_t entry = relr[i];
        if ((entry & 1u) == 0)
        {
            where = reinterpret_cast<uint64_t *>(base + entry);
            *where++ += base;
        }
        else
        {
            if (!where)
                return false;
            uint64_t bitmap = entry >> 1;
            for (int bit = 0; bit < 63; ++bit)
            {
                if (bitmap & (1ull << bit))
                    where[bit] += base;
            }
            where += 63;
        }
    }
    return true;
}

static bool applyRelaTable(const DynTableInfo &host, const DynTableInfo &mod,
                           const Elf64Rela *table, size_t sizeBytes,
                           const char *modName)
{
    if (!table || sizeBytes == 0)
        return true;
    const size_t count = sizeBytes / sizeof(Elf64Rela);
    for (size_t i = 0; i < count; ++i)
    {
        const Elf64Rela &r = table[i];
        const uint32_t type = static_cast<uint32_t>(r.r_info & 0xFFFFFFFFu);
        const uint32_t symIdx = static_cast<uint32_t>(r.r_info >> 32);
        uint64_t *slot = reinterpret_cast<uint64_t *>(mod.base + r.r_offset);

        if (type == kRAarch64Relative)
        {
            *slot = mod.base + static_cast<uint64_t>(r.r_addend);
            continue;
        }

        if (type == kRAarch64GlobDat || type == kRAarch64JumpSlot || type == kRAarch64Abs64)
        {
            const Elf64Sym &sym = mod.symtab[symIdx];
            uintptr_t addr = 0;
            if (sym.st_shndx != 0)
            {
                addr = mod.base + sym.st_value;
            }
            else
            {
                const char *symName = mod.strtab + sym.st_name;
                addr = lookupSymbol(host, symName);
                if (!addr)
                {
                    const uint8_t bind = sym.st_info >> 4;
                    if (bind == 2 /* STB_WEAK */)
                    {
                        addr = 0;
                    }
                    else
                    {
                        std::printf("[nx-mod-loader] ERROR: subsdk '%s' unresolved symbol '%s'\n",
                                    modName, symName);
                        return false;
                    }
                }
            }
            const uint64_t addend = (type == kRAarch64Abs64 || type == kRAarch64GlobDat)
                ? static_cast<uint64_t>(r.r_addend) : 0ull;
            *slot = addr + addend;
            continue;
        }

        std::printf("[nx-mod-loader] ERROR: subsdk '%s' unsupported relocation type %u\n", modName, type);
        return false;
    }
    return true;
}

static uint8_t s_mainBuildId[20] = {};
static bool s_loaderInited = false;

#ifdef __SWITCH__
// Parse main's 20-byte GNU Build ID from .note.gnu.build-id in main's rodata segment.
// Linker symbols from switch.ld: __rodata_start .. __relro_start.
extern "C" {
extern const uint8_t __rodata_start[];
extern const uint8_t __relro_start[];
extern const Elf64Dyn _DYNAMIC[];
}

static bool extractMainBuildId(uint8_t out[20])
{
    // GNU Build ID note format:
    //   u32 namesz (4), u32 descsz (20), u32 type (3 = NT_GNU_BUILD_ID),
    //   char name[4] ("GNU\0"), u8 desc[20]
    const uint8_t *p = __rodata_start;
    const uint8_t *const end = __relro_start;
    while (p + 36 <= end)
    {
        uint32_t namesz = 0, descsz = 0, type = 0;
        std::memcpy(&namesz, p + 0, 4);
        std::memcpy(&descsz, p + 4, 4);
        std::memcpy(&type,   p + 8, 4);
        if (namesz == 4 && descsz == 20 && type == 3 && std::memcmp(p + 12, "GNU\0", 4) == 0)
        {
            std::memcpy(out, p + 16, 20);
            return true;
        }
        p += 4;
    }
    return false;
}
#endif

} // namespace

extern "C" void NX_ModLoader_FormatBuildId(const uint8_t buildId[20], char *out, size_t outSize)
{
    if (!out || outSize == 0)
        return;
    static const char kHex[] = "0123456789abcdef";
    size_t w = 0;
    for (int i = 0; i < 20 && w + 2 < outSize; ++i)
    {
        out[w++] = kHex[(buildId[i] >> 4) & 0xFu];
        out[w++] = kHex[buildId[i] & 0xFu];
    }
    out[w] = '\0';
}

extern "C" bool NX_ModLoader_ValidateHeader(const void *modBase, uint32_t expectedMode,
                                            const uint8_t mainBuildId[20], char *errOut, size_t errSize)
{
    if (!modBase)
    {
        if (errOut && errSize) std::snprintf(errOut, errSize, "null module base");
        return false;
    }

    // Our subsdk_crt0.S places T5NxModHeader at offset 0x40 of the subsdk .text segment.
    const auto *hdr = reinterpret_cast<const T5NxModHeader *>(
        reinterpret_cast<const uint8_t *>(modBase) + 0x40);

    if (std::memcmp(hdr->magic, "T5NXMOD1", 8) != 0)
    {
        if (errOut && errSize) std::snprintf(errOut, errSize, "missing T5NXMOD1 magic");
        return false;
    }
    if (hdr->abiVersion != T5_NX_MOD_ABI_VERSION)
    {
        if (errOut && errSize)
            std::snprintf(errOut, errSize, "ABI version mismatch (expected %u, got %u)",
                          T5_NX_MOD_ABI_VERSION, hdr->abiVersion);
        return false;
    }
    if (hdr->targetMode != expectedMode)
    {
        if (errOut && errSize)
            std::snprintf(errOut, errSize, "target mode mismatch (expected %u, got %u)",
                          expectedMode, hdr->targetMode);
        return false;
    }
    if (std::memcmp(hdr->targetBuildId, mainBuildId, 20) != 0)
    {
        char gotHex[44], expHex[44];
        NX_ModLoader_FormatBuildId(hdr->targetBuildId, gotHex, sizeof(gotHex));
        NX_ModLoader_FormatBuildId(mainBuildId, expHex, sizeof(expHex));
        if (errOut && errSize)
            std::snprintf(errOut, errSize, "Build ID mismatch (mod targets %s, main is %s)", gotHex, expHex);
        return false;
    }
    if (hdr->registerFnOffset == 0 || hdr->dynamicOffset == 0)
    {
        if (errOut && errSize) std::snprintf(errOut, errSize, "invalid register/dynamic offsets");
        return false;
    }
    return true;
}

extern "C" const uint8_t *NX_ModLoader_GetMainBuildId(void)
{
    return s_mainBuildId;
}

extern "C" size_t NX_ModExports_Keep(void);

extern "C" int NX_ModLoader_Init(void)
{
    if (s_loaderInited)
        return 0;
    s_loaderInited = true;
    (void)NX_ModExports_Keep();

#ifdef __SWITCH__
    if (extractMainBuildId(s_mainBuildId))
    {
        std::memcpy(g_nxModHost.mainBuildId, s_mainBuildId, 20);
        char hex[44];
        NX_ModLoader_FormatBuildId(s_mainBuildId, hex, sizeof(hex));
        std::printf("[nx-mod-loader] main Build ID: %s\n", hex);
    }
    else
    {
        std::printf("[nx-mod-loader] WARNING: could not locate main .note.gnu.build-id\n");
        return 0;
    }

    MemoryInfo textInfo = {};
    u32 textPageInfo = 0;
    if (R_FAILED(svcQueryMemory(&textInfo, &textPageInfo, reinterpret_cast<u64>(&NX_ModLoader_Init)))
        || textInfo.addr == 0)
    {
        std::printf("[nx-mod-loader] WARNING: could not determine main text base via svcQueryMemory\n");
        return 0;
    }
    const uintptr_t mainBase = static_cast<uintptr_t>(textInfo.addr);

    const Elf64Dyn *hostDynPtr = _DYNAMIC;
    const uint32_t mod0Off = *reinterpret_cast<const uint32_t *>(mainBase + 4);
    if (mod0Off >= 8 && mod0Off + sizeof(Mod0Header) <= textInfo.size)
    {
        const auto *mod0 = reinterpret_cast<const Mod0Header *>(mainBase + mod0Off);
        if (mod0->magic == 0x30444F4Du && mod0->dynamicOff != 0)
        {
            hostDynPtr = reinterpret_cast<const Elf64Dyn *>(
                reinterpret_cast<const uint8_t *>(mod0) + mod0->dynamicOff);
        }
    }

    DynTableInfo hostDyn = {};
    if (!parseDynamic(mainBase, hostDynPtr, hostDyn))
    {
        std::printf("[nx-mod-loader] WARNING: main has no .dynsym/.dynstr; subsdk mods disabled\n");
        return 0;
    }
    std::printf("[nx-mod-loader] main base=0x%llx dyn=%p symtab=%p gnuHash=%p\n",
                (unsigned long long)mainBase,
                (const void *)hostDynPtr,
                (const void *)hostDyn.symtab,
                (const void *)hostDyn.gnuHash);

    const uint32_t expectedMode =
#ifdef KISAK_SP
        T5_NX_TARGET_SP;
#else
        T5_NX_TARGET_MP;
#endif

    int loaded = 0;
    MemoryInfo info = {};
    u32 pageInfo = 0;
    for (u64 addr = 0; R_SUCCEEDED(svcQueryMemory(&info, &pageInfo, addr)) && info.size > 0;
         addr = info.addr + info.size)
    {
        if (info.addr + info.size <= addr)
            break;
        // Atmosphere loads subsdk0..9 .text segments as MemType_CodeStatic with Perm_Rx.
        if (info.type != MemType_CodeStatic || info.perm != Perm_Rx)
            continue;
        if (info.addr == mainBase || info.size < 0x100)
            continue;

        const uint8_t *base = reinterpret_cast<const uint8_t *>(info.addr);
        // Fast magic check at offset 0x40 before validating full header.
        if (std::memcmp(base + 0x40, "T5NXMOD1", 8) != 0)
            continue;

        const auto *hdr = reinterpret_cast<const T5NxModHeader *>(base + 0x40);
        char modNameSafe[33] = {};
        std::memcpy(modNameSafe, hdr->modName, 32);

        char err[192] = {};
        if (!NX_ModLoader_ValidateHeader(base, expectedMode, s_mainBuildId, err, sizeof(err)))
        {
            std::printf("[nx-mod-loader] REJECTED subsdk '%s' @ 0x%llx: %s\n",
                        modNameSafe[0] ? modNameSafe : "<unnamed>",
                        (unsigned long long)info.addr, err);
            continue;
        }

        const uintptr_t modBase = static_cast<uintptr_t>(info.addr);
        const Elf64Dyn *modDynPtr = reinterpret_cast<const Elf64Dyn *>(modBase + hdr->dynamicOffset);
        DynTableInfo modDyn = {};
        if (!parseDynamic(modBase, modDynPtr, modDyn))
        {
            std::printf("[nx-mod-loader] REJECTED subsdk '%s': invalid .dynamic table\n", modNameSafe);
            continue;
        }

        if (!applyRelr(modBase, modDyn.relr, modDyn.relrSz)
            || !applyRelaTable(hostDyn, modDyn, modDyn.rela, modDyn.relaSz, modNameSafe)
            || !applyRelaTable(hostDyn, modDyn, modDyn.jmprel, modDyn.jmprelSz, modNameSafe))
        {
            std::printf("[nx-mod-loader] ABORTED subsdk '%s': relocation failed\n", modNameSafe);
            continue;
        }

        // Run .init_array constructors.
        if (hdr->initArrayEnd > hdr->initArrayStart)
        {
            using InitFn = void (*)(void);
            const auto *start = reinterpret_cast<const InitFn *>(modBase + hdr->initArrayStart);
            const auto *end   = reinterpret_cast<const InitFn *>(modBase + hdr->initArrayEnd);
            for (const InitFn *fn = start; fn < end; ++fn)
            {
                if (*fn)
                    (*fn)();
            }
        }

        // Invoke T5NxMod_Register(&g_nxModHost).
        using RegisterFn = bool (*)(T5NxModHost *);
        auto regFn = reinterpret_cast<RegisterFn>(modBase + hdr->registerFnOffset);
        if (regFn(&g_nxModHost))
        {
            ++loaded;
            std::printf("[nx-mod-loader] LOADED subsdk '%s' @ 0x%llx (Build ID verified)\n",
                        modNameSafe, (unsigned long long)info.addr);
        }
        else
        {
            std::printf("[nx-mod-loader] subsdk '%s' declined registration\n", modNameSafe);
        }
    }

    std::printf("[nx-mod-loader] subsdk scan complete: %d mod(s) active (AC=%d, ZMS=%d)\n",
                loaded, g_nxModHost.ac.registered ? 1 : 0, g_nxModHost.zms.registered ? 1 : 0);
    return loaded;
#else
    return 0;
#endif
}
