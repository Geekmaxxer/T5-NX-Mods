#include "nx_vfs.h"
#include "nx_install.h"
#include "nx_lz4_vfs.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>

#ifdef __SWITCH__
#include <switch.h>
#endif

extern "C" const char *nx_get_install_dir(void);
extern "C" void nx_normalize_path(const char *in, char *out, size_t outSize);

namespace {

struct RomfsEntry
{
    std::string relPath;      // normalized lowercase, without trailing ".lz4"
    std::string relDir;       // normalized lowercase parent dir ("" for root)
    std::string virtualName;  // original-case filename without ".lz4"
    std::string resolvedPath; // "romfs:/..." or "romlz4:/..."
    bool        isLz4 = false;
};

#ifdef __SWITCH__
static Mutex s_vfsLock;
static bool  s_vfsLockInit = false;
static void vfsLock()
{
    if (!s_vfsLockInit) { mutexInit(&s_vfsLock); s_vfsLockInit = true; }
    mutexLock(&s_vfsLock);
}
static void vfsUnlock() { mutexUnlock(&s_vfsLock); }
#else
static void vfsLock() {}
static void vfsUnlock() {}
#endif

static bool s_vfsInited = false;
static bool s_hasRomfs = false;
static bool s_hasAssets = false;

static std::unordered_map<std::string, RomfsEntry> s_romfsIndex;
static std::vector<std::string> s_romfsModDirs;

static std::string toLowerCopy(const std::string &s)
{
    std::string out = s;
    for (char &c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

static std::string normalizeRelPath(const char *in)
{
    if (!in)
        return {};
    std::string s = in;
    for (char &c : s)
    {
        if (c == '\\')
            c = '/';
    }
    // Strip known device or install-dir prefixes if caller passed an OS path.
    const char *installDir = nx_get_install_dir();
    if (installDir && *installDir)
    {
        std::string inst = installDir;
        for (char &c : inst)
            if (c == '\\') c = '/';
        while (!inst.empty() && inst.back() == '/')
            inst.pop_back();
        if (s.size() > inst.size()
            && strncasecmp(s.c_str(), inst.c_str(), inst.size()) == 0
            && s[inst.size()] == '/')
        {
            s.erase(0, inst.size() + 1);
        }
    }
    static const char *const kPrefixes[] = { "romfs:/", "assets:/", "romlz4:/", "./" };
    for (const char *pfx : kPrefixes)
    {
        const size_t n = std::strlen(pfx);
        if (s.size() >= n && strncasecmp(s.c_str(), pfx, n) == 0)
        {
            s.erase(0, n);
            break;
        }
    }
    while (!s.empty() && s.front() == '/')
        s.erase(s.begin());
    // Collapse duplicate slashes.
    std::string out;
    out.reserve(s.size());
    for (char c : s)
    {
        if (c == '/' && !out.empty() && out.back() == '/')
            continue;
        out.push_back(c);
    }
    while (!out.empty() && out.back() == '/')
        out.pop_back();
    return out;
}

static bool hasRootAssetExt(const std::string &lowerName)
{
    static const char *const kExts[] = {
        ".iwd", ".ff", ".kbz", ".bik", ".bmp",
        ".txt", ".json", ".cfg", ".conf"
    };
    for (const char *ext : kExts)
    {
        const size_t n = std::strlen(ext);
        if (lowerName.size() >= n && lowerName.compare(lowerName.size() - n, n, ext) == 0)
            return true;
    }
    return lowerName == "settings-v1";
}

static bool probePathExists(const char *path)
{
    if (!path || !*path)
        return false;
    struct stat st = {};
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

static void recordRomfsFile(std::unordered_map<std::string, RomfsEntry> &index,
                            const std::string &relDirOrig,
                            const std::string &fileName)
{
    std::string lowerName = toLowerCopy(fileName);
    bool isLz4 = false;
    std::string virtualName = fileName;
    if (lowerName.size() > 4 && lowerName.compare(lowerName.size() - 4, 4, ".lz4") == 0)
    {
        if (!NX_Lz4VfsAvailable())
            return;
        isLz4 = true;
        virtualName = fileName.substr(0, fileName.size() - 4);
        lowerName = toLowerCopy(virtualName);
    }
    // Root files filter known game/config extensions; subdirectories (main/, kbz/,
    // zone/, mods/, usermaps/) accept all regular non-dot files so mod assets
    // (.arena, .csv, .str, .vision, extensionless weapon defs, etc.) are never missed.
    if (relDirOrig.empty() && !hasRootAssetExt(lowerName))
        return;

    const std::string relPathOrig = relDirOrig.empty() ? virtualName : (relDirOrig + "/" + virtualName);
    const std::string relKey = toLowerCopy(relPathOrig);

    // Uncompressed raw romfs:/ file wins over .lz4 companion if both exist.
    auto it = index.find(relKey);
    if (it != index.end() && !it->second.isLz4 && isLz4)
        return;

    RomfsEntry entry;
    entry.relPath = relKey;
    entry.relDir = toLowerCopy(relDirOrig);
    entry.virtualName = virtualName;
    entry.isLz4 = isLz4;
    if (isLz4)
        entry.resolvedPath = "romlz4:/" + relPathOrig;
    else
        entry.resolvedPath = "romfs:/" + relPathOrig;
    index[relKey] = std::move(entry);
}

static void scanRomfsDirRecursive(std::unordered_map<std::string, RomfsEntry> &index,
                                  const std::string &relDir,
                                  int maxDepth)
{
    std::string fullDir = relDir.empty() ? "romfs:/" : ("romfs:/" + relDir);
    DIR *d = opendir(fullDir.c_str());
    if (!d)
        return;

    struct dirent *ent = nullptr;
    while ((ent = readdir(d)) != nullptr)
    {
        const char *name = ent->d_name;
        if (!name || !*name || name[0] == '.')
            continue;

        std::string childRel = relDir.empty() ? std::string(name) : (relDir + "/" + name);
        std::string childFull = "romfs:/" + childRel;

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

        if (isDir)
        {
            if (maxDepth > 0)
                scanRomfsDirRecursive(index, childRel, maxDepth - 1);
        }
        else
        {
            recordRomfsFile(index, relDir, name);
        }
    }
    closedir(d);
}

static void scanRomfsModDirsOnly(std::vector<std::string> &outMods)
{
    outMods.clear();
    DIR *d = opendir("romfs:/mods");
    if (!d)
        return;
    struct dirent *ent = nullptr;
    while ((ent = readdir(d)) != nullptr)
    {
        const char *name = ent->d_name;
        if (!name || !*name || name[0] == '.')
            continue;
        bool isDir = false;
#ifdef DT_DIR
        if (ent->d_type == DT_DIR)
            isDir = true;
        else if (ent->d_type == DT_REG)
            isDir = false;
        else
#endif
        {
            std::string full = std::string("romfs:/mods/") + name;
            struct stat st = {};
            if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
                isDir = true;
        }
        if (isDir)
            outMods.emplace_back(name);
    }
    closedir(d);
    std::sort(outMods.begin(), outMods.end());
}

} // namespace

extern "C" void NX_VfsInit(void)
{
    if (s_vfsInited)
        return;
    s_vfsInited = true;

#ifdef __SWITCH__
    const Result romRc = romfsInit();
    s_hasRomfs = R_SUCCEEDED(romRc);
    std::printf("[nx-vfs] romfs:/ mount: %s (rc=0x%x)\n", s_hasRomfs ? "OK" : "unavailable", romRc);

    // Mount the shared AddOnContent (DLC) asset archive at assets:/
    // Horizon OS mounts AddOnContent via fsp-srv OpenDataStorageByProgramId (cmd 201)
    // using main.npdm's FAC/FAH ContentOwnerIds; fall back to SystemData archive lookup.
    Result aocRc = romfsMountDataStorageFromProgram(NX_ASSETS_DLC_ID, "assets");
    if (R_SUCCEEDED(aocRc))
    {
        s_hasAssets = true;
        std::printf("[nx-vfs] assets:/ mounted from AddOnContent program %016llx\n",
                    (unsigned long long)NX_ASSETS_DLC_ID);
    }
    else
    {
        static const NcmStorageId kStorages[] = {
            NcmStorageId_Any,
            NcmStorageId_SdCard,
            NcmStorageId_BuiltInUser,
        };
        for (NcmStorageId sid : kStorages)
        {
            const Result dataRc = romfsMountFromDataArchive(NX_ASSETS_DLC_ID, sid, "assets");
            if (R_SUCCEEDED(dataRc))
            {
                s_hasAssets = true;
                std::printf("[nx-vfs] assets:/ mounted from data archive %016llx (storage=%d)\n",
                            (unsigned long long)NX_ASSETS_DLC_ID, (int)sid);
                break;
            }
            aocRc = dataRc;
        }
    }
    if (!s_hasAssets)
    {
        std::printf("[nx-vfs] assets:/ AddOnContent %016llx not mounted (rc=0x%x); using SD fallback %s\n",
                    (unsigned long long)NX_ASSETS_DLC_ID, aocRc, nx_get_install_dir());
    }

    if (s_hasRomfs)
        NX_Lz4VfsInit();
#endif

    NX_VfsRefreshRomfsDiscovery(NX_VFS_TRIGGER_FS_INIT);
}

extern "C" void NX_VfsShutdown(void)
{
    if (!s_vfsInited)
        return;
    NX_Lz4VfsExit();
#ifdef __SWITCH__
    if (s_hasAssets)
    {
        romfsUnmount("assets");
        s_hasAssets = false;
    }
    if (s_hasRomfs)
    {
        romfsExit();
        s_hasRomfs = false;
    }
#endif
    vfsLock();
    s_romfsIndex.clear();
    s_romfsModDirs.clear();
    vfsUnlock();
    s_vfsInited = false;
}

extern "C" bool NX_VfsHasRomfs(void)
{
    return s_hasRomfs;
}

extern "C" bool NX_VfsHasAssets(void)
{
    return s_hasAssets;
}

extern "C" void NX_VfsRefreshRomfsDiscovery(NxVfsTrigger trigger)
{
    if (!s_hasRomfs)
        return;

    // Strict Trigger Rule:
    //  - NX_VFS_TRIGGER_MODS_POPUP: fast shallow scan of romfs:/mods/ only (< 1 ms, zero hitch).
    //  - NX_VFS_TRIGGER_FS_INIT / NX_VFS_TRIGGER_MOD_SWITCH: full discovery across
    //    romfs:/ root, main/, main/video/, kbz/, zone/, and mods/.
    if (trigger == NX_VFS_TRIGGER_MODS_POPUP)
    {
        std::vector<std::string> mods;
        scanRomfsModDirsOnly(mods);
        vfsLock();
        s_romfsModDirs = std::move(mods);
        vfsUnlock();
        return;
    }

    std::unordered_map<std::string, RomfsEntry> freshIndex;
    std::vector<std::string> freshMods;

    // Root files only (depth 0: localization.txt, cod.bmp, codlogo.bmp, etc.)
    scanRomfsDirRecursive(freshIndex, "", 0);
    // Asset subdirectories
    scanRomfsDirRecursive(freshIndex, "main", 3);
    scanRomfsDirRecursive(freshIndex, "kbz", 3);
    scanRomfsDirRecursive(freshIndex, "zone", 3);
    scanRomfsDirRecursive(freshIndex, "mods", 8);
    scanRomfsDirRecursive(freshIndex, "usermaps", 4);
    scanRomfsModDirsOnly(freshMods);

    const size_t fileCount = freshIndex.size();
    const size_t modCount = freshMods.size();

    vfsLock();
    s_romfsIndex = std::move(freshIndex);
    s_romfsModDirs = std::move(freshMods);
    vfsUnlock();

    std::printf("[nx-vfs] RomFS auto-discovery (trigger=%d): %zu override files, %zu romfs mods\n",
                (int)trigger, fileCount, modCount);
}

extern "C" bool NX_VfsFindInRomfsIndex(const char *relPath, char *out, size_t outSize)
{
    if (!s_hasRomfs || !relPath || !*relPath || !out || outSize == 0)
        return false;

    const std::string key = toLowerCopy(normalizeRelPath(relPath));
    if (key.empty())
        return false;

    vfsLock();
    auto it = s_romfsIndex.find(key);
    bool found = false;
    if (it != s_romfsIndex.end())
    {
        std::snprintf(out, outSize, "%s", it->second.resolvedPath.c_str());
        found = true;
    }
    vfsUnlock();
    return found;
}

extern "C" bool NX_VfsResolveReadPath(const char *relPath, char *out, size_t outSize)
{
    if (!relPath || !*relPath || !out || outSize == 0)
        return false;

    const std::string norm = normalizeRelPath(relPath);
    if (norm.empty())
        return false;

    // Tier 1: romfs:/ (from cached discovery index, including transparent romlz4:/)
    if (NX_VfsFindInRomfsIndex(norm.c_str(), out, outSize))
        return true;

    // Tier 2: assets:/ (shared AddOnContent DLC NCA)
    if (s_hasAssets)
    {
        char cand[512];
        const int n = std::snprintf(cand, sizeof(cand), "assets:/%s", norm.c_str());
        if (n > 0 && static_cast<size_t>(n) < sizeof(cand) && probePathExists(cand))
        {
            std::snprintf(out, outSize, "%s", cand);
            return true;
        }
    }

    // Tier 3: sdmc:/switch/OpenBLOPS-NX/ (writable SD directory)
    {
        char cand[512];
        const int n = std::snprintf(cand, sizeof(cand), "%s/%s", nx_get_install_dir(), norm.c_str());
        if (n > 0 && static_cast<size_t>(n) < sizeof(cand) && probePathExists(cand))
        {
            std::snprintf(out, outSize, "%s", cand);
            return true;
        }
    }

    return false;
}

extern "C" bool NX_VfsResolveZoneKbz(const char *zoneName, const char *ffFilename, bool besideFirst,
                                     char *out, size_t outSize)
{
    if (!zoneName || !*zoneName || !out || outSize == 0)
        return false;

    std::string besideRel;
    if (ffFilename && *ffFilename)
    {
        besideRel = normalizeRelPath(ffFilename);
        if (besideRel.size() >= 3 && strcasecmp(besideRel.c_str() + besideRel.size() - 3, ".ff") == 0)
            besideRel.replace(besideRel.size() - 3, 3, ".kbz");
        else if (besideRel.size() < 4 || strcasecmp(besideRel.c_str() + besideRel.size() - 4, ".kbz") != 0)
            besideRel += ".kbz";
    }

    char baseRel[256];
    std::snprintf(baseRel, sizeof(baseRel), "kbz/%s.kbz", zoneName);

    const char *ordered[2];
    int count = 0;
    if (besideFirst)
    {
        if (!besideRel.empty()) ordered[count++] = besideRel.c_str();
        ordered[count++] = baseRel;
    }
    else
    {
        ordered[count++] = baseRel;
        if (!besideRel.empty()) ordered[count++] = besideRel.c_str();
    }

    for (int i = 0; i < count; ++i)
    {
        if (NX_VfsResolveReadPath(ordered[i], out, outSize))
            return true;
    }
    return false;
}

extern "C" void NX_VfsEnumerateRomfsDir(const char *relDir, const char *extFilter,
                                        NxVfsDirEntryCb cb, void *user)
{
    if (!s_hasRomfs || !cb)
        return;

    const std::string targetDir = toLowerCopy(normalizeRelPath(relDir ? relDir : ""));
    std::string extDot;
    if (extFilter && *extFilter)
    {
        extDot = (extFilter[0] == '.') ? toLowerCopy(extFilter) : ("." + toLowerCopy(extFilter));
    }

    std::vector<std::pair<std::string, std::string>> matches;
    vfsLock();
    for (const auto &kv : s_romfsIndex)
    {
        const RomfsEntry &e = kv.second;
        if (e.relDir != targetDir)
            continue;
        if (!extDot.empty())
        {
            const std::string lowerV = toLowerCopy(e.virtualName);
            if (lowerV.size() < extDot.size()
                || lowerV.compare(lowerV.size() - extDot.size(), extDot.size(), extDot) != 0)
                continue;
        }
        matches.emplace_back(e.virtualName, e.resolvedPath);
    }
    vfsUnlock();

    std::sort(matches.begin(), matches.end());
    for (const auto &m : matches)
        cb(m.first.c_str(), m.second.c_str(), user);
}

extern "C" void NX_VfsEnumerateRomfsModDirs(NxVfsModDirCb cb, void *user)
{
    if (!s_hasRomfs || !cb)
        return;
    std::vector<std::string> copy;
    vfsLock();
    copy = s_romfsModDirs;
    vfsUnlock();
    for (const auto &name : copy)
        cb(name.c_str(), user);
}
