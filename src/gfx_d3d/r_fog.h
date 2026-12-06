#pragma once

void __cdecl R_ClearFogs();
void __cdecl R_SetFogFromServer(
                unsigned int localClientNum,
                float start,
                float r,
                float g,
                float b,
                float density,
                float heightDensity,
                float baseHeight,
                float fogColorScale,
                float sunFogColorR,
                float sunFogColorG,
                float sunFogColorB,
                float sunFogDirX,
                float sunFogDirY,
                float sunFogDirZ,
                float sunFogStartAng,
                float sunFogEndAng,
                float fogMaxOpacity);
void __cdecl R_GetFogSettings(float *fogSettings);
void __cdecl R_SwitchFog(unsigned int localClientNum, unsigned int fogvar, int startTime, int transitionTime);
#ifdef KISAK_SP
struct WaterFogDef;
struct GfxFog;
void __cdecl R_SetWaterFog_SP(const WaterFogDef *waterFog);
bool __cdecl R_GetClientVolFogTransition_SP(unsigned int localClientNum, int currentTime,
    GfxFog *outFrom, GfxFog *outTo, int *outRemainingMs);
void __cdecl R_RestoreClientVolFogTransition_SP(unsigned int localClientNum, int currentTime,
    const GfxFog *from, const GfxFog *to, int remainingMs);
#endif
