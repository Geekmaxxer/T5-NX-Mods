#include "r_pointlights.h"
#include <universal/com_math.h>
#include "r_dvars.h"

#include <cstring>
#include "r_init.h"

float gridBasisDirs[56][3];

unsigned int g_heroLightCount;
unsigned int g_heroLightTreeCount;
GfxHeroLight *g_heroLights;
GfxHeroLightTree *g_heroLightTree;

void __cdecl GenerateLightGridBasisDirs()
{
    int x; // [esp+Ch] [ebp-1Ch]
    int y; // [esp+10h] [ebp-18h]
    int z; // [esp+14h] [ebp-14h]
    float dir[3]; // [esp+18h] [ebp-10h] BYREF
    int basisIndex; // [esp+24h] [ebp-4h]

    basisIndex = 0;
    for ( z = 0; z < 4; ++z )
    {
        dir[2] = (float)((float)z * 0.66666669) - 1.0;
        for ( y = 0; y < 4; ++y )
        {
            dir[1] = (float)((float)y * 0.66666669) - 1.0;
            for ( x = 0; x < 4; ++x )
            {
                if ( x <= 0 || x >= 3 || y <= 0 || y >= 3 || z <= 0 || z >= 3 )
                {
                    dir[0] = (float)((float)x * 0.66666669) - 1.0;
                    Vec3NormalizeTo(dir, gridBasisDirs[basisIndex++]);
                }
            }
        }
    }
    if ( basisIndex != 56
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_pointlights.cpp",
                    41,
                    1,
                    "%s",
                    "basisIndex == GFX_LIGHTGRID_SAMPLE_COUNT") )
    {
        __debugbreak();
    }
}

#ifdef __aarch64__
#include <arm_neon.h>
#endif

void __cdecl GatherIncidentEnergyInSpaceForLightFromDir(
                const float *energy,
                const float *lightFromDir,
                float (*incidentEnergy)[3])
{
#ifdef __aarch64__
    const float32x4_t vLx = vdupq_n_f32(lightFromDir[0]);
    const float32x4_t vLy = vdupq_n_f32(lightFromDir[1]);
    const float32x4_t vLz = vdupq_n_f32(lightFromDir[2]);
    const float32x4_t vEr = vdupq_n_f32(energy[0]);
    const float32x4_t vEg = vdupq_n_f32(energy[1]);
    const float32x4_t vEb = vdupq_n_f32(energy[2]);
    const float32x4_t vZero = vdupq_n_f32(0.0f);
    for ( int i = 0; i < 56; i += 4 )
    {
        const float32x4x3_t b = vld3q_f32(&gridBasisDirs[i][0]);
        const float32x4_t dot = vfmaq_f32(vfmaq_f32(vmulq_f32(b.val[0], vLx), b.val[1], vLy), b.val[2], vLz);
        const float32x4_t att = vmaxq_f32(dot, vZero);
        float32x4x3_t inc = vld3q_f32(&(*incidentEnergy)[3 * i]);
        inc.val[0] = vfmaq_f32(inc.val[0], att, vEr);
        inc.val[1] = vfmaq_f32(inc.val[1], att, vEg);
        inc.val[2] = vfmaq_f32(inc.val[2], att, vEb);
        vst3q_f32(&(*incidentEnergy)[3 * i], inc);
    }
#else
    float *v3;
    float attenuation;
    int sampleIndex;

    for ( sampleIndex = 0; sampleIndex < 56; ++sampleIndex )
    {
        attenuation = gridBasisDirs[sampleIndex][0] * lightFromDir[0]
                    + gridBasisDirs[sampleIndex][1] * lightFromDir[1]
                    + gridBasisDirs[sampleIndex][2] * lightFromDir[2];
        if ( attenuation > 0.0f )
        {
            v3 = &(*incidentEnergy)[3 * sampleIndex];
            v3[0] += attenuation * energy[0];
            v3[1] += attenuation * energy[1];
            v3[2] += attenuation * energy[2];
        }
    }
#endif
}

#ifdef __aarch64__
#include <arm_neon.h>
#endif

void __cdecl AddLightGridLightingForDir(float (*lightingForDir)[3], GfxDecodedLightGridColors *colors)
{
#ifdef __aarch64__
    for ( int i = 0; i < 56; i += 4 )
    {
        float32x4x3_t s = vld3q_f32(&(*lightingForDir)[3 * i]);
        s.val[0] = vsqrtq_f32(s.val[0]);
        s.val[1] = vsqrtq_f32(s.val[1]);
        s.val[2] = vsqrtq_f32(s.val[2]);
        vst3q_f32(&(*lightingForDir)[3 * i], s);

        float32x4x4_t d = vld4q_f32(&colors->rgb[i][0]);
        d.val[0] = vaddq_f32(d.val[0], s.val[0]);
        d.val[1] = vaddq_f32(d.val[1], s.val[1]);
        d.val[2] = vaddq_f32(d.val[2], s.val[2]);
        vst4q_f32(&colors->rgb[i][0], d);
    }
#else
    for ( int sampleIndex = 0; sampleIndex < 56; ++sampleIndex )
    {
        float *src = &(*lightingForDir)[3 * sampleIndex];
        src[0] = sqrtf(src[0]);
        src[1] = sqrtf(src[1]);
        src[2] = sqrtf(src[2]);
        float *dest = colors->rgb[sampleIndex];
        dest[0] += src[0];
        dest[1] += src[1];
        dest[2] += src[2];
    }
#endif
}

char __cdecl EvaluateHeroLightForGrid(
                const GfxHeroLight *light,
                const float *xyz,
                float *dirToLight,
                float *attenuatedColor)
{
    float v5; // [esp+0h] [ebp-4Ch]
    float v6; // [esp+4h] [ebp-48h]
    float v7; // [esp+Ch] [ebp-40h]
    float v8; // [esp+10h] [ebp-3Ch]
    float delta; // [esp+20h] [ebp-2Ch]
    float delta_4; // [esp+24h] [ebp-28h]
    float delta_8; // [esp+28h] [ebp-24h]
    float dist; // [esp+2Ch] [ebp-20h]
    float spotScale; // [esp+30h] [ebp-1Ch]
    float spotDot; // [esp+34h] [ebp-18h]
    int exponent; // [esp+38h] [ebp-14h]
    float spotFactor; // [esp+3Ch] [ebp-10h]
    float distSq; // [esp+48h] [ebp-4h]

    delta = light->origin[0] - *xyz;
    delta_4 = light->origin[1] - xyz[1];
    delta_8 = light->origin[2] - xyz[2];
    distSq = (float)((float)(delta * delta) + (float)(delta_4 * delta_4)) + (float)(delta_8 * delta_8);
    if ( distSq > (float)(light->radius * light->radius) )
        return 0;
    dist = sqrtf(distSq);
    if ( dist < 0.001f )
        return 0;
    const float invDist = 1.0f / dist;
    dirToLight[0] = invDist * delta;
    dirToLight[1] = invDist * delta_4;
    dirToLight[2] = invDist * delta_8;
    spotFactor = 1.0f;
    if ( light->type == 2 )
    {
        spotDot = dirToLight[0] * light->dir[0] + dirToLight[1] * light->dir[1] + dirToLight[2] * light->dir[2];
        if ( light->cosHalfFovOuter >= spotDot )
            return 0;
        if ( light->cosHalfFovInner > spotDot )
        {
            spotScale = (spotDot - light->cosHalfFovOuter) / (light->cosHalfFovInner - light->cosHalfFovOuter);
            if ( spotScale < 1.0f )
            {
                for ( exponent = 0; exponent < light->exponent; ++exponent )
                    spotFactor = spotFactor * spotScale;
            }
        }
    }
    v7 = dist / light->radius;
    v5 = v7 < 0.0f ? 0.0f : (v7 > 1.0f ? 1.0f : v7);
    v6 = (1.0f - v5) * spotFactor;
    *attenuatedColor = v6 * light->color[0];
    attenuatedColor[1] = v6 * light->color[1];
    attenuatedColor[2] = v6 * light->color[2];
    return 1;
}

// (aislop)
void R_AdjustLightColorSamples(GfxDecodedLightGridColors *colors)
{
    const float intensity = r_lightGridIntensity->current.value;

    float meanSample = 0.0f;
    for (unsigned int i = 0; i < 0x38; ++i)
    {
        float *rgb = colors->rgb[i];

        rgb[0] *= intensity;
        rgb[1] *= intensity;
        rgb[2] *= intensity;

        meanSample += rgb[0] + rgb[1] + rgb[2];
    }

    meanSample /= (0x38 * 3);

    const float exponent = r_lightGridIntensity->current.value;

    for (unsigned int i = 0; i < 0x38; ++i)
    {
        float *rgb = colors->rgb[i];

        rgb[0] = powf(rgb[0], exponent);
        rgb[1] = powf(rgb[1], exponent);
        rgb[2] = powf(rgb[2], exponent);
    }
}

bool g_initialized;
void __cdecl R_AddHeroOnlyLightsToGridColors(GfxDecodedLightGridColors *packed, const float *heroPos)
{
    GfxHeroLightTree *tree; // [esp+0h] [ebp-354h]
    unsigned int node; // [esp+Ch] [ebp-348h]
    float dirToLight[3]; // [esp+10h] [ebp-344h] BYREF
    unsigned int stack[32]; // [esp+1Ch] [ebp-338h]
    float attenuatedColor[3]; // [esp+9Ch] [ebp-2B8h] BYREF
    unsigned int stackPtr; // [esp+A8h] [ebp-2ACh]
    float incidentEnergy[56][3]; // [esp+ACh] [ebp-2A8h] BYREF
    bool foundAny; // [esp+353h] [ebp-1h]

    if ( r_heroLighting->current.enabled && heroPos )
    {
        if ( r_lightGridEnableTweaks->current.enabled && r_lightGridUseTweakedValues->current.enabled )
            R_AdjustLightColorSamples(packed);
        if ( !g_initialized )
        {
            g_initialized = 1;
            R_InitHeroLights();
        }
        if ( g_heroLightCount )
        {
            stack[0] = 0;
            stackPtr = 1;
            foundAny = 0;
            while ( stackPtr )
            {
                node = stack[--stackPtr];
                if ( node < g_heroLightTreeCount )
                {
                    tree = &g_heroLightTree[node];
                    if ( tree->mins[0] <= *heroPos
                        && tree->mins[1] <= heroPos[1]
                        && tree->mins[2] <= heroPos[2]
                        && *heroPos <= tree->maxs[0]
                        && heroPos[1] <= tree->maxs[1]
                        && heroPos[2] <= tree->maxs[2] )
                    {
                        stack[stackPtr++] = 2 * node + 1;
                        stack[stackPtr++] = 2 * node + 2;
                        if ( stackPtr >= 0x20
                            && !Assert_MyHandler(
                                        "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_pointlights.cpp",
                                        282,
                                        0,
                                        "%s",
                                        "stackPtr < 32") )
                        {
                            __debugbreak();
                        }
                    }
                }
                else if ( node - g_heroLightTreeCount < g_heroLightCount
                             && EvaluateHeroLightForGrid(
                                        &g_heroLights[node - g_heroLightTreeCount],
                                        heroPos,
                                        dirToLight,
                                        attenuatedColor) )
                {
                    if ( !foundAny )
                    {
                        foundAny = 1;
                        memset(incidentEnergy, 0, sizeof(incidentEnergy));
                    }
                    GatherIncidentEnergyInSpaceForLightFromDir(attenuatedColor, dirToLight, incidentEnergy);
                }
            }
            if ( foundAny )
                AddLightGridLightingForDir(incidentEnergy, packed);
        }
    }
}

void R_InitHeroLights()
{
    g_heroLightCount = rgp.world->heroLightCount;
    g_heroLightTreeCount = rgp.world->heroLightTreeCount;
    g_heroLights = rgp.world->heroLights;
    g_heroLightTree = rgp.world->heroLightTree;
}
