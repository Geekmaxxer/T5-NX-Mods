#pragma once
struct FxSystem;
struct FxEffect;
struct refdef_s;
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
extern bool g_nxHasGuestMuzzles;
bool FX_SplitGuestEffectVisible(const FxSystem *system, const FxEffect *effect);
bool FX_SplitGuestIsDrawing();
static inline bool FX_SplitGuestEffectVisibleFast(const FxSystem *system, const FxEffect *effect)
{
    if (!g_nxHasGuestMuzzles && !FX_SplitGuestIsDrawing())
        return true;
    return FX_SplitGuestEffectVisible(system, effect);
}
void FX_SplitGuestReset();
void FX_SplitGuestMuzzleFlash(const refdef_s *view);
void FX_DrawSharedGuest(const refdef_s *view);
#endif
