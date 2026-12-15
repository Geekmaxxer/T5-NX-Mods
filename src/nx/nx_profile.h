#pragma once

#include <cstddef>
#include <cstdint>

// Per-Account Switch Player Profiles under:
//   sdmc:/switch/OpenBLOPS-NX/players/<AccountName>/
//
// Strict Trigger Rule:
//   ONLY run profile auto-discovery/creation on FS init/start/restart or
//   loading/unloading a mod. NEVER run it when opening the MODS popup.

enum NxProfileTrigger
{
    NX_PROFILE_TRIGGER_FS_INIT    = 0,
    NX_PROFILE_TRIGGER_MOD_SWITCH = 1,
};

#ifdef __cplusplus
extern "C" {
#endif

// Sanitize a Nintendo Switch account nickname for safe FAT32/SD folder naming.
void NX_SanitizeAccountFolderName(const char *nickname, uint64_t uidLow, uint64_t uidHigh,
                                  char *out, size_t outSize);

// Set the active Switch account (called during nx_main startup after user selection).
void NX_ProfileSetAccount(const char *nickname, uint64_t uidLow, uint64_t uidHigh);

// Ensure the active account's profile directory exists under NX_GAME_DIR/players/<AccountName>/.
void NX_ProfileEnsureInitialized(NxProfileTrigger trigger);

// Relative directory for configs & stats: "players/<AccountName>" (or "players" if uninitialized).
const char *NX_GetPlayersDir(void);

// Sanitized account folder name (e.g. "Geekmaxxer" or "Default").
const char *NX_GetAccountProfileName(void);

// Absolute path to account's writable saves root:
//   "sdmc:/switch/OpenBLOPS-NX/players/<AccountName>/saves"
void NX_GetAccountSaveRoot(char *out, size_t outSize);

#ifdef __cplusplus
}
#endif
