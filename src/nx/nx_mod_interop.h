#pragma once

#include <cstddef>

#ifdef __cplusplus
#include <string>
#include <vector>

// Pure deterministic mod inspection (also directly host-testable).
// Returns true ONLY if the mod directories contain NO custom maps, NO overhauls,
// NO texture/material/shader changes, and NO custom weapons/equipment.
bool NX_ModInterop_InspectModDirectories(const std::vector<std::string> &modRoots,
                                         std::string &outReason);
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Re-evaluate mod interop rules for the current fs_game (call ONLY on FS init/restart
// and mod load/unload, NEVER per-frame).
void NX_ModInterop_Evaluate(const char *fsGame);

// Strict rule: ZMSaver is ALWAYS disabled whenever ANY mod is loaded via MODS.
bool NX_ModInterop_IsZMSaverAllowed(void);

// Strict rule: Animated Camos is disabled whenever a mod is loaded, UNLESS the mod
// is neither a custom map nor an overhaul and changes zero textures and adds zero
// custom weapons/equipment.
bool NX_ModInterop_IsAnimatedCamosAllowed(void);

// Human-readable reason for the last Animated Camos interop decision.
const char *NX_ModInterop_GetAnimatedCamosReason(void);

#ifdef __cplusplus
}
#endif
