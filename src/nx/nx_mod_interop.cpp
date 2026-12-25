#include "nx_mod_interop.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <filesystem>
#else
#include <dirent.h>
#endif
#include <string>
#include <sys/stat.h>
#include <vector>

#if !defined(NX_MOD_INTEROP_HOST_TEST) || defined(NX_MOD_INTEROP_WITH_ZSTD)
#include <zstd.h>
#endif

#ifndef NX_MOD_INTEROP_HOST_TEST
extern "C" const char *nx_get_install_dir(void);
#endif

namespace {

static std::atomic<bool> s_zmsAllowed{true};
static std::atomic<bool> s_acAllowed{true};
static char s_acReason[256] = "unmodded Black Ops";

static std::string toLowerStr(const std::string &s)
{
    std::string out = s;
    for (char &c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

static bool endsWith(const std::string &s, const char *suffix)
{
    const size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

static bool startsWith(const std::string &s, const char *prefix)
{
    const size_t n = std::strlen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

static uint16_t rd16le(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static uint32_t rd32le(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

// Check if a file path inside a mod (loose or inside an IWD) touches textures,
// weapons, equipment, models, anims, materials, shaders, or custom maps.
static bool classifyDisallowedAssetPath(const std::string &relLower, std::string &why)
{
    if (endsWith(relLower, ".iwi") || endsWith(relLower, ".dds") || endsWith(relLower, ".tga")
        || startsWith(relLower, "images/") || relLower.find("/images/") != std::string::npos)
    {
        why = "contains texture asset '" + relLower + "'";
        return true;
    }
    if (startsWith(relLower, "weapons/") || relLower.find("/weapons/") != std::string::npos)
    {
        why = "contains weapon/equipment asset '" + relLower + "'";
        return true;
    }
    if (startsWith(relLower, "xmodel/") || startsWith(relLower, "xmodelparts/")
        || startsWith(relLower, "xmodelsurfs/") || startsWith(relLower, "xanim/")
        || relLower.find("/xmodel/") != std::string::npos || relLower.find("/xanim/") != std::string::npos)
    {
        why = "contains model/animation asset '" + relLower + "'";
        return true;
    }
    if (startsWith(relLower, "materials/") || startsWith(relLower, "material_properties/")
        || startsWith(relLower, "techsets/") || startsWith(relLower, "techniques/")
        || startsWith(relLower, "statemaps/"))
    {
        why = "contains material/shader asset '" + relLower + "'";
        return true;
    }
    if (endsWith(relLower, ".d3dbsp") || endsWith(relLower, ".arena"))
    {
        why = "contains custom map definition '" + relLower + "'";
        return true;
    }
    return false;
}

// Inspect ZIP (IWD) central directory entries without decompressing file bodies (< 1 ms).
static bool inspectIwdFile(const std::string &path, std::string &outDisallowed)
{
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f)
        return true; // unreadable -> ignore

    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); return true; }
    const long fsize = std::ftell(f);
    if (fsize < 22) { std::fclose(f); return true; }

    // Locate EOCD within last 66 KiB.
    const long tailLen = std::min<long>(fsize, 65557);
    std::vector<uint8_t> tail(static_cast<size_t>(tailLen));
    if (std::fseek(f, fsize - tailLen, SEEK_SET) != 0
        || std::fread(tail.data(), 1, tail.size(), f) != tail.size())
    {
        std::fclose(f);
        return true;
    }

    long eocdOff = -1;
    for (long i = tailLen - 22; i >= 0; --i)
    {
        if (rd32le(tail.data() + i) == 0x06054B50u)
        {
            const uint16_t commentLen = rd16le(tail.data() + i + 20);
            if (i + 22 + commentLen == tailLen)
            {
                eocdOff = i;
                break;
            }
        }
    }
    if (eocdOff < 0)
    {
        std::fclose(f);
        return true;
    }

    const uint16_t entryCount = rd16le(tail.data() + eocdOff + 10);
    const uint32_t cdSize = rd32le(tail.data() + eocdOff + 12);
    const uint32_t cdOffset = rd32le(tail.data() + eocdOff + 16);
    if (cdSize == 0 || static_cast<uint64_t>(cdOffset) + cdSize > static_cast<uint64_t>(fsize)
        || cdSize > (32u << 20))
    {
        std::fclose(f);
        return true;
    }

    std::vector<uint8_t> cd(cdSize);
    if (std::fseek(f, static_cast<long>(cdOffset), SEEK_SET) != 0
        || std::fread(cd.data(), 1, cd.size(), f) != cd.size())
    {
        std::fclose(f);
        return true;
    }
    std::fclose(f);

    size_t pos = 0;
    for (uint16_t i = 0; i < entryCount && pos + 46 <= cd.size(); ++i)
    {
        if (rd32le(cd.data() + pos) != 0x02014B50u)
            break;
        const uint16_t nameLen = rd16le(cd.data() + pos + 28);
        const uint16_t extraLen = rd16le(cd.data() + pos + 30);
        const uint16_t commentLen = rd16le(cd.data() + pos + 32);
        if (pos + 46 + nameLen + extraLen + commentLen > cd.size())
            break;
        std::string entryName(reinterpret_cast<const char *>(cd.data() + pos + 46), nameLen);
        for (char &c : entryName) if (c == '\\') c = '/';
        const std::string lower = toLowerStr(entryName);
        if (!lower.empty() && lower.back() != '/')
        {
            if (classifyDisallowedAssetPath(lower, outDisallowed))
            {
                outDisallowed = "IWD '" + path + "' " + outDisallowed;
                return false;
            }
        }
        pos += 46u + nameLen + extraLen + commentLen;
    }
    return true;
}

static bool inspectKbz1Buffer(const uint8_t *buf, size_t len, const std::string &path, std::string &outDisallowed)
{
    if (len < 20 || std::memcmp(buf, "KBZ1", 4) != 0)
        return true;

    const uint32_t version = rd32le(buf + 4);
    const uint32_t blockCount = rd32le(buf + 8);
    if (version < 1 || version > 3 || blockCount == 0 || blockCount > 16)
        return true;

    const size_t countsOff = 12u + static_cast<size_t>(blockCount) * 4u;
    if (countsOff + 8u > len)
        return true;

    uint64_t storedBytes = 0;
    for (uint32_t i = 0; i < blockCount; ++i)
    {
        const uint32_t blkSz = rd32le(buf + 12u + i * 4u);
        if (i != 1) // RuntimeBlock = 1 is zero-allocated, not stored
            storedBytes += blkSz;
    }

    const uint32_t relocCount = rd32le(buf + countsOff);
    const uint32_t assetCount = rd32le(buf + countsOff + 4u);
    const uint64_t assetTableOff = countsOff + 8ull + storedBytes + uint64_t(relocCount) * 10ull;
    if (assetTableOff >= len)
        return true;

    const size_t avail = len - static_cast<size_t>(assetTableOff);
    const size_t tableBytes = std::min<size_t>(static_cast<size_t>(assetCount) * 9u, avail);
    const uint8_t *table = buf + assetTableOff;

    // Disallowed XAssetType values:
    //   4=xanim, 5=xmodel, 6=material, 7=techset, 8=image,
    //   11/12=clipmap, 14/15=gameworld, 17=gfxworld,
    //   24=weapon, 25=weapondef, 26=weaponvariant
    for (size_t off = 0; off + 9 <= tableBytes; off += 9)
    {
        const uint32_t type = rd32le(table + off);
        switch (type)
        {
        case 4: case 5: case 6: case 7: case 8:
        case 11: case 12: case 14: case 15: case 17:
        case 24: case 25: case 26:
            outDisallowed = "KBZ '" + path + "' registers disallowed asset type " + std::to_string(type);
            return false;
        default:
            break;
        }
    }
    return true;
}

// Inspect KBZ1 and Zstd-compressed KBZZ asset type tables deterministically.
static bool inspectKbzAssetTable(const std::string &path, std::string &outDisallowed)
{
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f)
        return true;

    uint8_t hdr[20];
    if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr))
    {
        std::fclose(f);
        return true;
    }

    if (std::memcmp(hdr, "KBZZ", 4) == 0)
    {
        uint64_t uncompressedLen = 0;
        for (int i = 0; i < 8; ++i)
            uncompressedLen |= static_cast<uint64_t>(hdr[4 + i]) << (8 * i);
        // Pure UI/script mod zones are well under 4 MiB uncompressed; larger
        // zones carry bulk visual/weapon/map data.
        constexpr uint64_t kMaxInspectBytes = 4ull << 20;
        if (uncompressedLen < 20 || uncompressedLen > kMaxInspectBytes)
        {
            std::fclose(f);
            outDisallowed = "packed mod zone '" + path + "' exceeds pure-UI size (" + std::to_string(uncompressedLen) + " bytes)";
            return false;
        }
#if !defined(NX_MOD_INTEROP_HOST_TEST) || defined(NX_MOD_INTEROP_WITH_ZSTD)
        if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); return false; }
        const long fsize = std::ftell(f);
        if (fsize <= 12 || std::fseek(f, 12, SEEK_SET) != 0) { std::fclose(f); return false; }
        std::vector<uint8_t> comp(static_cast<size_t>(fsize - 12));
        if (std::fread(comp.data(), 1, comp.size(), f) != comp.size()) { std::fclose(f); return false; }
        std::fclose(f);

        std::vector<uint8_t> uncomp(static_cast<size_t>(uncompressedLen));
        const size_t dec = ZSTD_decompress(uncomp.data(), uncomp.size(), comp.data(), comp.size());
        if (ZSTD_isError(dec) || dec != uncomp.size())
        {
            outDisallowed = "packed mod zone '" + path + "' failed Zstd inspection";
            return false;
        }
        return inspectKbz1Buffer(uncomp.data(), uncomp.size(), path, outDisallowed);
#else
        std::fclose(f);
        outDisallowed = "packed mod zone '" + path + "' may contain custom textures/weapons";
        return false;
#endif
    }
    if (std::memcmp(hdr, "KBZ1", 4) != 0)
    {
        std::fclose(f);
        return true;
    }

    const uint32_t version = rd32le(hdr + 4);
    const uint32_t blockCount = rd32le(hdr + 8);
    if (version < 1 || version > 3 || blockCount == 0 || blockCount > 16)
    {
        std::fclose(f);
        return true;
    }

    std::fseek(f, 12, SEEK_SET);
    uint32_t sizes[16] = {};
    if (std::fread(sizes, 4, blockCount, f) != blockCount)
    {
        std::fclose(f);
        return true;
    }
    uint32_t counts[2] = {};
    if (std::fread(counts, 4, 2, f) != 2)
    {
        std::fclose(f);
        return true;
    }
    const uint32_t relocCount = counts[0];
    const uint32_t assetCount = counts[1];

    uint64_t storedBytes = 0;
    for (uint32_t i = 0; i < blockCount; ++i)
    {
        if (i != 1) // RuntimeBlock = 1 is zero-allocated, not stored
            storedBytes += sizes[i];
    }

    const uint64_t assetTableOff = 12ull + blockCount * 4ull + 8ull + storedBytes + uint64_t(relocCount) * 10ull;
    if (std::fseek(f, static_cast<long>(assetTableOff), SEEK_SET) != 0)
    {
        std::fclose(f);
        return true;
    }

    // Disallowed XAssetType values:
    //   4=xanim, 5=xmodel, 6=material, 7=techset, 8=image,
    //   11/12=clipmap, 14/15=gameworld, 17=gfxworld,
    //   24=weapon, 25=weapondef, 26=weaponvariant
    const size_t tableBytes = std::min<size_t>(static_cast<size_t>(assetCount) * 9u, 8u << 20);
    std::vector<uint8_t> table(tableBytes);
    const size_t got = std::fread(table.data(), 1, table.size(), f);
    std::fclose(f);

    for (size_t off = 0; off + 9 <= got; off += 9)
    {
        const uint32_t type = rd32le(table.data() + off);
        switch (type)
        {
        case 4: case 5: case 6: case 7: case 8:
        case 11: case 12: case 14: case 15: case 17:
        case 24: case 25: case 26:
            outDisallowed = "KBZ '" + path + "' registers disallowed asset type " + std::to_string(type);
            return false;
        default:
            break;
        }
    }
    return true;
}

static bool isAllowedPureUiZoneName(const std::string &stemLower)
{
    if (stemLower == "mod" || stemLower == "patch_ui" || stemLower == "frontend_patch")
        return true;
    if (stemLower.size() == 4 && startsWith(stemLower, "mod")
        && stemLower[3] >= '1' && stemLower[3] <= '7')
        return true;
    return false;
}

static bool inspectDirectoryTree(const std::string &rootDir, const std::string &relPrefix,
                                 int depth, std::string &outDisallowed)
{
    if (depth > 6)
        return true;
#ifdef _WIN32
    std::error_code ec;
    if (!std::filesystem::exists(rootDir, ec))
        return true;
    struct DirEntryTmp { std::string name; bool isDir; };
    std::vector<DirEntryTmp> entries;
    for (const auto &it : std::filesystem::directory_iterator(rootDir, ec))
    {
        std::string n = it.path().filename().string();
        if (n.empty() || n[0] == '.') continue;
        entries.push_back({std::move(n), it.is_directory(ec)});
    }
    auto closedir = [](void *) {};
    void *d = nullptr;
    for (const auto &e : entries)
    {
        const char *name = e.name.c_str();
        const bool isDir = e.isDir;
        const std::string childFull = rootDir + "/" + name;
        const std::string childRel = relPrefix.empty() ? std::string(name) : (relPrefix + "/" + name);
        const std::string lowerName = toLowerStr(name);
        const std::string lowerRel = toLowerStr(childRel);
#else
    DIR *d = opendir(rootDir.c_str());
    if (!d)
        return true;

    struct dirent *ent = nullptr;
    while ((ent = readdir(d)) != nullptr)
    {
        const char *name = ent->d_name;
        if (!name || !*name || name[0] == '.')
            continue;

        const std::string childFull = rootDir + "/" + name;
        const std::string childRel = relPrefix.empty() ? std::string(name) : (relPrefix + "/" + name);
        const std::string lowerName = toLowerStr(name);
        const std::string lowerRel = toLowerStr(childRel);

        bool isDir = false;
#ifdef DT_DIR
        if (ent->d_type == DT_DIR)
            isDir = true;
        else if (ent->d_type == DT_REG)
            isDir = false;
        else
#endif
        {
            struct stat st = {};
            if (stat(childFull.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
                isDir = true;
        }
#endif

        if (isDir)
        {
            if (lowerName == "images" || lowerName == "weapons" || lowerName == "xmodel"
                || lowerName == "xanim" || lowerName == "materials" || lowerName == "techsets")
            {
                outDisallowed = "contains '" + lowerRel + "/' directory";
                closedir(d);
                return false;
            }
            if (!inspectDirectoryTree(childFull, childRel, depth + 1, outDisallowed))
            {
                closedir(d);
                return false;
            }
            continue;
        }

        // Strip virtual ".lz4" suffix for classification.
        std::string effLower = lowerName;
        if (endsWith(effLower, ".lz4"))
            effLower.resize(effLower.size() - 4);

        if (endsWith(effLower, ".ff") || endsWith(effLower, ".kbz"))
        {
            const std::string stem = effLower.substr(0, effLower.rfind('.'));
            if (!isAllowedPureUiZoneName(stem))
            {
                outDisallowed = "contains custom map or map-patch zone '" + childRel + "'";
                closedir(d);
                return false;
            }
            if (endsWith(lowerName, ".kbz"))
            {
                if (!inspectKbzAssetTable(childFull, outDisallowed))
                {
                    closedir(d);
                    return false;
                }
            }
        }
        else if (endsWith(lowerName, ".iwd"))
        {
            if (!inspectIwdFile(childFull, outDisallowed))
            {
                closedir(d);
                return false;
            }
        }
        else if (endsWith(lowerName, ".iwd.lz4"))
        {
            outDisallowed = "contains compressed IWD '" + childRel + "'";
            closedir(d);
            return false;
        }
        else
        {
            if (classifyDisallowedAssetPath(lowerRel, outDisallowed))
            {
                closedir(d);
                return false;
            }
        }
    }

    closedir(d);
    return true;
}

} // namespace

bool NX_ModInterop_InspectModDirectories(const std::vector<std::string> &modRoots,
                                         std::string &outReason)
{
    for (const std::string &root : modRoots)
    {
        if (root.empty())
            continue;
        std::string disallowed;
        if (!inspectDirectoryTree(root, "", 0, disallowed))
        {
            outReason = disallowed;
            return false;
        }
    }
    outReason = "pure UI/stock tweak mod (0 textures, 0 custom weapons/maps)";
    return true;
}

extern "C" void NX_ModInterop_Evaluate(const char *fsGame)
{
    if (!fsGame || !*fsGame)
    {
        s_zmsAllowed.store(true);
        s_acAllowed.store(true);
        std::snprintf(s_acReason, sizeof(s_acReason), "unmodded Black Ops");
        std::printf("[nx-mod-interop] Unmodded Black Ops: AnimatedCamos=ENABLED, ZMSaver=ENABLED\n");
        return;
    }

    // Strict ZMSaver rule: ALWAYS disabled when ANY mod is loaded.
    s_zmsAllowed.store(false);

    std::string rel = fsGame;
    for (char &c : rel)
        if (c == '\\') c = '/';
    while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    while (!rel.empty() && rel.back() == '/') rel.pop_back();

    std::vector<std::string> roots;
#ifndef NX_MOD_INTEROP_HOST_TEST
    const char *sd = nx_get_install_dir();
    if (sd && *sd)
        roots.push_back(std::string(sd) + "/" + rel);
#else
    roots.push_back(rel);
#endif

    std::string reason;
    const bool allowAc = NX_ModInterop_InspectModDirectories(roots, reason);
    s_acAllowed.store(allowAc);
    std::snprintf(s_acReason, sizeof(s_acReason), "%s", reason.c_str());

    std::printf("[nx-mod-interop] mod '%s': ZMSaver=DISABLED (strict rule), AnimatedCamos=%s (%s)\n",
                rel.c_str(), allowAc ? "ENABLED" : "DISABLED", s_acReason);
}

extern "C" bool NX_ModInterop_IsZMSaverAllowed(void)
{
    return s_zmsAllowed.load();
}

extern "C" bool NX_ModInterop_IsAnimatedCamosAllowed(void)
{
    return s_acAllowed.load();
}

extern "C" const char *NX_ModInterop_GetAnimatedCamosReason(void)
{
    return s_acReason;
}
