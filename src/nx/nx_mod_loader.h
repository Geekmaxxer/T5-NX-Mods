#pragma once

#include <cstddef>
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

// Discover, Build-ID-verify, dynamically relocate against main's .dynsym,
// and initialize any Atmosphere-loaded subsdk0..9 engine mods (AnimatedCamos-NSO, ZMSaver-NSO).
int NX_ModLoader_Init(void);

// Returns main NSO's 20-byte SHA-1 Build ID (populated by NX_ModLoader_Init).
const uint8_t *NX_ModLoader_GetMainBuildId(void);

// Format a 20-byte Build ID as 40 lowercase hex chars + NUL (outSize >= 41).
void NX_ModLoader_FormatBuildId(const uint8_t buildId[20], char *out, size_t outSize);

// Pure ELF relocation/validation helper (directly unit-testable on host).
bool NX_ModLoader_ValidateHeader(const void *modBase, uint32_t expectedMode,
                                 const uint8_t mainBuildId[20], char *errOut, size_t errSize);

#ifdef __cplusplus
}
#endif
