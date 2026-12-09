#pragma once
#include <gfx_d3d/fxprimitives.h>
#include "fx_random.h"

inline FxEffectContainer *__cdecl FX_EffectFromHandle(FxSystem *system, unsigned __int16 handle)
{
    iassert(system);
    iassert(handle < 0xD000u && (handle % 0x34u) == 0);
    return (FxEffectContainer *)((char *)system->effects + 4 * handle);
}

inline FxPool<FxElem,FxElemContainer> *__cdecl FX_ElemFromHandle(FxSystem *system, unsigned __int16 handle)
{
    iassert(system);
    return (FxPool<FxElem,FxElemContainer> *)((char *)system->elems + 4 * handle);
}

inline FxElemVisuals __cdecl FX_GetElemVisuals(const FxElemDef *elemDef, int randomSeed)
{
    iassert(elemDef->visualCount > 0);
    if ( elemDef->visualCount == 1 )
        return elemDef->visuals.instance;
    return (FxElemVisuals)elemDef->visuals.array[(elemDef->visualCount * LOWORD(fx_randomTable[randomSeed + 21])) >> 16];
}

