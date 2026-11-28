#pragma once

enum NxCamoOption : unsigned
{
    NX_CAMO_MASTER = 1u << 0,
    NX_CAMO_TVS    = 1u << 1,
    NX_CAMO_BOX    = 1u << 2,
    NX_CAMO_GEORGE = 1u << 3,
    NX_CAMO_TRAPS  = 1u << 4,
};

struct NxCamoSetting
{
    NxCamoOption option;
    const char *dvar;
    const char *label;
    const char *highlight;
};

inline constexpr NxCamoSetting nxCamoSettings[] = {
    {NX_CAMO_MASTER, "ac_visual_master", "Animated Textures (restart)", "ac_visual_master_hl"},
    {NX_CAMO_TVS,    "ac_visual_tvs",    "Main Menu TVs (restart)",      "ac_visual_tvs_hl"},
    {NX_CAMO_BOX,    "ac_visual_box",    "Mystery Box (restart)",        "ac_visual_box_hl"},
    {NX_CAMO_GEORGE, "ac_visual_george", "George Romero (restart)",      "ac_visual_george_hl"},
    {NX_CAMO_TRAPS,  "ac_visual_traps",  "Trap Switches (restart)",      "ac_visual_traps_hl"},
};

void NX_RegisterCamoSettings();
void NX_LoadCamoSettings();
bool NX_HasCamoSettings();
bool NX_CamoEnabled(NxCamoOption option);
bool NX_SkipCamoZone(const char *zoneName);
const char *NX_CamoZoneProfile(const char *zoneName);
