// Switch implementation of the zone loader's platform hooks (database/db_kbz.h).
#include <database/db_kbz.h>

#include "nx_load_boost.h"
#include "nx_animated_camos.h"
#include "nx_mod_interop.h"
#include <universal/dvar.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <unistd.h>

extern "C" void nx_normalize_path(const char *in, char *out, size_t outSize);
extern "C" const char *nx_get_install_dir(void);
extern "C" bool NX_D3D_IsTexture(const void *p);
extern "C" void NX_D3D_HoldDeviceLock(bool hold);

const char *Sys_KbzInstallDir()
{
    return nx_get_install_dir();
}

void Sys_KbzNativePath(const char *path, char *out, size_t outSize)
{
    nx_normalize_path(path, out, outSize);
}

bool Sys_KbzIsTexture(const void *texture)
{
    return NX_D3D_IsTexture(texture);
}

void Sys_KbzHoldDeviceLock(bool hold)
{
    NX_D3D_HoldDeviceLock(hold);
}

bool Sys_KbzBackgroundLoading()
{
    return NX_LoadBoostBackgroundLoading();
}

static constexpr unsigned CAMO_SETTINGS_INSTALLED = 1u << 5;
static std::atomic<unsigned> s_camoSettings{0};

void NX_RegisterCamoSettings()
{
    std::printf("[nx-mod] T5-NX-MOD/animated-camos/1\n");
    for (const auto &setting : nxCamoSettings)
        _Dvar_RegisterBool(setting.dvar, true, 1u, setting.label);
}

void NX_LoadCamoSettings()
{
    char marker[512];
    const int len = std::snprintf(marker, sizeof(marker), "%s/kbz/animatedcamos/settings-v1",
                                  Sys_KbzInstallDir());
    unsigned settings = 0;
    if (len > 0 && len < int(sizeof(marker)) && access(marker, R_OK) == 0)
    {
        settings = CAMO_SETTINGS_INSTALLED;
        for (const auto &setting : nxCamoSettings)
            if (!Dvar_GetBool(setting.dvar))
                settings |= setting.option;
    }
    s_camoSettings.store(settings);
}

bool NX_HasCamoSettings()
{
    return (s_camoSettings.load() & CAMO_SETTINGS_INSTALLED) != 0;
}

bool NX_CamoEnabled(NxCamoOption option)
{
    if (!NX_ModInterop_IsAnimatedCamosAllowed())
        return false;
    return (s_camoSettings.load() & (NX_CAMO_MASTER | option)) == 0;
}

bool NX_SkipCamoZone(const char *zoneName)
{
    if (std::strcmp(zoneName, "patch_ui") == 0)
        return !NX_CamoEnabled(NX_CAMO_TVS);
    return !NX_CamoEnabled(NX_CAMO_MASTER)
        && (std::strcmp(zoneName, "mod") == 0 || std::strcmp(zoneName, "mp_animatedcamos") == 0);
}

const char *NX_CamoZoneProfile(const char *zoneName)
{
    static constexpr struct
    {
        const char *name;
        unsigned optionalProps;
    } maps[] = {
        {"zombie_coast_patch",          NX_CAMO_GEORGE},
        {"zombie_cod5_asylum_patch",    NX_CAMO_TRAPS},
        {"zombie_cod5_factory_patch",   NX_CAMO_TRAPS},
        {"zombie_cod5_prototype_patch", 0},
        {"zombie_cod5_sumpf_patch",     NX_CAMO_TRAPS},
        {"zombie_cosmodrome_patch",     NX_CAMO_TRAPS},
        {"zombie_moon_patch",           0},
        {"zombie_pentagon_patch",       NX_CAMO_TRAPS},
        {"zombie_temple_patch",         0},
        {"zombie_theater_patch",        NX_CAMO_TRAPS},
    };
    const unsigned settings = s_camoSettings.load();
    if (!NX_ModInterop_IsAnimatedCamosAllowed())
    {
        for (const auto &map : maps)
            if (std::strcmp(zoneName, map.name) == 0)
                return "stock";
        return nullptr;
    }
    if ((settings & (NX_CAMO_MASTER | NX_CAMO_BOX | NX_CAMO_GEORGE | NX_CAMO_TRAPS)) == 0)
        return nullptr;
    for (const auto &map : maps)
    {
        if (std::strcmp(zoneName, map.name) != 0)
            continue;
        if (settings & NX_CAMO_MASTER)
            return "stock";
        switch (settings & (map.optionalProps | NX_CAMO_BOX))
        {
        case NX_CAMO_BOX:                  return "box";
        case NX_CAMO_GEORGE:               return "george";
        case NX_CAMO_TRAPS:                return "traps";
        case NX_CAMO_BOX | NX_CAMO_GEORGE: return "box+george";
        case NX_CAMO_BOX | NX_CAMO_TRAPS:  return "box+traps";
        default:                          return nullptr;
        }
    }
    return nullptr;
}
