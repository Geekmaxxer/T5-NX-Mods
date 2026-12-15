#include "nx_mod_hooks.h"
#include "nx_mod_interop.h"

#include <cstring>

extern "C" T5NxModHost g_nxModHost = {
    T5_NX_MOD_ABI_VERSION,
#ifdef KISAK_SP
    T5_NX_TARGET_SP,
#else
    T5_NX_TARGET_MP,
#endif
    {},
    {},
    {}
};

extern "C" bool NX_Mod_AcActive(void)
{
    return g_nxModHost.ac.registered && NX_ModInterop_IsAnimatedCamosAllowed();
}

extern "C" bool NX_Mod_ZmsActive(void)
{
    return g_nxModHost.zms.registered && NX_ModInterop_IsZMSaverAllowed();
}

extern "C" void NX_Mod_OnRegisterDvars(void)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.onRegisterDvars)
        g_nxModHost.ac.onRegisterDvars();
    if (g_nxModHost.zms.registered && g_nxModHost.zms.onRegister)
        g_nxModHost.zms.onRegister();
}

extern "C" void NX_Mod_OnLoadSettings(void)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.onLoadSettings)
        g_nxModHost.ac.onLoadSettings();
}

extern "C" void NX_Mod_OnModSessionChanged(void)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.onModSessionChanged)
        g_nxModHost.ac.onModSessionChanged();
}

extern "C" bool NX_Mod_AcSkipZone(const char *zoneName)
{
    if (!g_nxModHost.ac.registered || !g_nxModHost.ac.skipZone)
        return false;
    // When Animated Camos is loaded but disabled by Mod-Launcher interop,
    // skip AC-only zones (mod, mp_animatedcamos, patch_ui) cleanly.
    if (!NX_ModInterop_IsAnimatedCamosAllowed())
    {
        if (!zoneName)
            return false;
        return std::strcmp(zoneName, "mp_animatedcamos") == 0;
    }
    return g_nxModHost.ac.skipZone(zoneName);
}

extern "C" const char *NX_Mod_AcZoneProfile(const char *zoneName)
{
    if (!NX_Mod_AcActive() || !g_nxModHost.ac.zoneProfile)
        return nullptr;
    return g_nxModHost.ac.zoneProfile(zoneName);
}

extern "C" bool NX_Mod_AcAllowSearchPath(const searchpath_s *search)
{
    if (!g_nxModHost.ac.registered || !g_nxModHost.ac.allowSearchPath)
        return true;
    return g_nxModHost.ac.allowSearchPath(search);
}

extern "C" void NX_Mod_AcOnWorldLoaded(const char *worldName, GfxWorldDpvsStatic *dpvs)
{
    if (NX_Mod_AcActive() && g_nxModHost.ac.onWorldLoaded)
        g_nxModHost.ac.onWorldLoaded(worldName, dpvs);
}

extern "C" bool NX_Mod_AcFovEnabled(void)
{
    return g_nxModHost.ac.registered && g_nxModHost.ac.fovEnabled && g_nxModHost.ac.fovEnabled();
}

extern "C" float NX_Mod_AcAdjustFirstPersonFov(const cg_s *cg, float scriptFov)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.adjustFirstPersonFov)
        return g_nxModHost.ac.adjustFirstPersonFov(cg, scriptFov);
    return scriptFov;
}

extern "C" void NX_Mod_AcMarkZombiesIntermission(void)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.markZombiesIntermission)
        g_nxModHost.ac.markZombiesIntermission();
}

extern "C" bool NX_Mod_AcIsZombiesIntermission(void)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.isZombiesIntermission)
        return g_nxModHost.ac.isZombiesIntermission();
    return false;
}

extern "C" void NX_Mod_AcResetZombiesIntermission(void)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.resetZombiesIntermission)
        g_nxModHost.ac.resetZombiesIntermission();
}

extern "C" bool NX_Mod_UiIsHiddenHighlight(const itemDef_s *item, const char **outChoiceName)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.isHiddenHighlight
        && g_nxModHost.ac.isHiddenHighlight(item, outChoiceName))
        return true;
    if (g_nxModHost.zms.registered && g_nxModHost.zms.uiIsHiddenHighlight
        && g_nxModHost.zms.uiIsHiddenHighlight(item, outChoiceName))
        return true;
    return false;
}

extern "C" bool NX_Mod_UiIsCustomSettingsPage(const menuDef_t *menu)
{
    return g_nxModHost.zms.registered && g_nxModHost.zms.uiIsCustomSettingsPage
        && g_nxModHost.zms.uiIsCustomSettingsPage(menu);
}

extern "C" bool NX_Mod_UiIsCustomSettingsRow(const itemDef_s *item)
{
    return g_nxModHost.zms.registered && g_nxModHost.zms.uiIsCustomSettingsRow
        && g_nxModHost.zms.uiIsCustomSettingsRow(item);
}

extern "C" bool NX_Mod_UiIsSyntheticCategory(const itemDef_s *item)
{
    return g_nxModHost.zms.registered && g_nxModHost.zms.uiIsSyntheticCategory
        && g_nxModHost.zms.uiIsSyntheticCategory(item);
}

extern "C" void NX_Mod_UiPrepareSettingsMenu(UiContext *dc, menuDef_t *menu)
{
    if (g_nxModHost.ac.registered && g_nxModHost.ac.prepareSettingsMenu)
        g_nxModHost.ac.prepareSettingsMenu(dc, menu);
    if (g_nxModHost.zms.registered && g_nxModHost.zms.uiPrepareSettingsMenu)
        g_nxModHost.zms.uiPrepareSettingsMenu(dc, menu);
}

extern "C" void NX_Mod_UiPreparePauseMenu(UiContext *dc, menuDef_t *menu)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiPreparePauseMenu)
        g_nxModHost.zms.uiPreparePauseMenu(dc, menu);
}

extern "C" bool NX_Mod_UiHandleKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key, int down)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiHandleKey)
        return g_nxModHost.zms.uiHandleKey(localClientNum, dc, menu, key, down);
    return false;
}

extern "C" bool NX_Mod_UiHandleAction(int localClientNum, UiContext *dc, const char *action)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiHandleAction)
        return g_nxModHost.zms.uiHandleAction(localClientNum, dc, action);
    return false;
}

extern "C" bool NX_Mod_UiRunEventScript(int localClientNum, UiContext *dc, itemDef_s *item, const char *eventName)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiRunEventScript)
        return g_nxModHost.zms.uiRunEventScript(localClientNum, dc, item, eventName);
    return false;
}

extern "C" void NX_Mod_UiBeforeMenuPaint(menuDef_t *menu)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiBeforeMenuPaint)
        g_nxModHost.zms.uiBeforeMenuPaint(menu);
}

extern "C" void NX_Mod_UiAfterMenuPaint(UiContext *dc, menuDef_t *menu)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiAfterMenuPaint)
        g_nxModHost.zms.uiAfterMenuPaint(dc, menu);
}

extern "C" bool NX_Mod_UiPaintItemBg(UiContext *dc, itemDef_s *item)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiPaintItemBg)
        return g_nxModHost.zms.uiPaintItemBg(dc, item);
    return false;
}

extern "C" void NX_Mod_UiStyleItemText(UiContext *dc, itemDef_s *item, bool *fitText, float *extraPad,
                                       float color[4], int *textStyle, bool *drawArrows, bool *mapSwitcherArrows)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiStyleItemText)
        g_nxModHost.zms.uiStyleItemText(dc, item, fitText, extraPad, color, textStyle, drawArrows, mapSwitcherArrows);
}

extern "C" void NX_Mod_UiPaintOverlay(int localClientNum, UiContext *dc)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiPaintOverlay)
        g_nxModHost.zms.uiPaintOverlay(localClientNum, dc);
}

extern "C" bool NX_Mod_UiDrawOwnerDraw(int localClientNum, UiContext *dc, itemDef_s *item)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiDrawOwnerDraw)
        return g_nxModHost.zms.uiDrawOwnerDraw(localClientNum, dc, item);
    return false;
}

extern "C" bool NX_Mod_UiOnSoloMapSelect(int localClientNum, UiContext *dc, const char *mapName)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiOnSoloMapSelect)
        return g_nxModHost.zms.uiOnSoloMapSelect(localClientNum, dc, mapName);
    return false;
}

extern "C" void NX_Mod_UiOnCloseMenus(void)
{
    if (g_nxModHost.zms.registered && g_nxModHost.zms.uiOnCloseMenus)
        g_nxModHost.zms.uiOnCloseMenus();
}

extern "C" void NX_Mod_UiTick(int localClientNum, UiContext *dc)
{
    if (NX_Mod_ZmsActive() && g_nxModHost.zms.uiTick)
        g_nxModHost.zms.uiTick(localClientNum, dc);
}
