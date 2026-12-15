#pragma once

#include <cstddef>

// 3-tier Nintendo Switch Virtual Filesystem:
//   Tier 1 (Highest): romfs:/  (Atmosphere LayeredFS overrides + new assets/mods,
//                               including transparent OPLZ .lz4 via romlz4:/)
//   Tier 2 (Base):    assets:/ (Installed LZ4-compressed AddOnContent DLC NCA)
//   Tier 3 (Writable): sdmc:/switch/OpenBLOPS-NX/ (configs, players/, saves, caches, logs)

enum NxVfsTrigger
{
    NX_VFS_TRIGGER_FS_INIT    = 0, // Boot, FS_Startup, FS_Restart
    NX_VFS_TRIGGER_MODS_POPUP = 1, // Opening the Solo MODS popup (fast shallow refresh)
    NX_VFS_TRIGGER_MOD_SWITCH = 2, // Loading or unloading a mod (Com_ReloadModSession)
};

#ifdef __cplusplus
extern "C" {
#endif

// Mount romfs:/, mount shared AddOnContent DLC at assets:/, init romlz4:/,
// and run initial RomFS asset auto-discovery. Safe to call once at startup.
void NX_VfsInit(void);
void NX_VfsShutdown(void);

bool NX_VfsHasRomfs(void);
bool NX_VfsHasAssets(void);

// Strict-trigger RomFS asset auto-discovery.
// ONLY call on FS init/start/restart, opening Solo MODS popup, or mod load/unload.
void NX_VfsRefreshRomfsDiscovery(NxVfsTrigger trigger);

// Resolve a game-relative read path (e.g. "localization.txt", "cod.bmp",
// "main/video/intro.bik", "kbz/zombie_theater.kbz") using strict 3-tier priority:
//   1. romfs:/ (cached discovery index, supporting .lz4 -> romlz4:/)
//   2. assets:/ (if mounted)
//   3. sdmc:/switch/OpenBLOPS-NX/ (or OpenBLOPS-NX2/)
// Writes the resolved path to `out` and returns true if an existing file was found.
bool NX_VfsResolveReadPath(const char *relPath, char *out, size_t outSize);

// Lookup only the cached RomFS discovery index (no filesystem I/O).
bool NX_VfsFindInRomfsIndex(const char *relPath, char *out, size_t outSize);

// Resolve a zone .kbz path with 3-tier priority (honoring active mod folder when
// besideFirst is true). Returns true if a candidate exists and writes it to `out`.
bool NX_VfsResolveZoneKbz(const char *zoneName, const char *ffFilename, bool besideFirst,
                          char *out, size_t outSize);

// Enumerate discovered RomFS files inside a relative directory (e.g. "main" or "mods/Battery")
// matching an optional extension (e.g. "iwd", without leading dot). Calls cb(virtualFileName, resolvedPath, user).
// Virtual filename strips trailing ".lz4" so "foo.iwd.lz4" is reported as "foo.iwd" with resolvedPath "romlz4:/.../foo.iwd".
typedef void (*NxVfsDirEntryCb)(const char *virtualName, const char *resolvedPath, void *user);
void NX_VfsEnumerateRomfsDir(const char *relDir, const char *extFilter, NxVfsDirEntryCb cb, void *user);

// Enumerate discovered RomFS mod directory names (under romfs:/mods/).
typedef void (*NxVfsModDirCb)(const char *modFolderName, void *user);
void NX_VfsEnumerateRomfsModDirs(NxVfsModDirCb cb, void *user);

#ifdef __cplusplus
}
#endif
