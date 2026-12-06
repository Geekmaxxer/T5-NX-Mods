#include "r_dpvs_static.h"
#include "r_dvars.h"
#include "r_debug.h"
#include <qcommon/threads.h>
#include <string.h>
#if defined(__aarch64__) && !defined(_MSC_VER)
#include <arm_neon.h>
#endif

static inline float R_DpvsEvalPlaneMax(const float p[4], const float bmin[3], const float bmax[3])
{
    const float x = p[0] > 0.0f ? bmax[0] : bmin[0];
    const float y = p[1] > 0.0f ? bmax[1] : bmin[1];
    const float z = p[2] > 0.0f ? bmax[2] : bmin[2];
    return p[0] * x + p[1] * y + p[2] * z - p[3];
}

static inline float R_DpvsEvalPlaneMin(const float p[4], const float bmin[3], const float bmax[3])
{
    const float x = p[0] > 0.0f ? bmin[0] : bmax[0];
    const float y = p[1] > 0.0f ? bmin[1] : bmax[1];
    const float z = p[2] > 0.0f ? bmin[2] : bmax[2];
    return p[0] * x + p[1] * y + p[2] * z - p[3];
}

char __cdecl TestOccluders(const float (*bounds)[3], int numOccluders, float (*plane)[4])
{
    if ( !numOccluders )
        return 0;

    const float *bmin = bounds[0];
    const float *bmax = bounds[1];

#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t vmin = { bmin[0], bmin[1], bmin[2], 0.0f };
    const float32x4_t vmax = { bmax[0], bmax[1], bmax[2], 0.0f };
    const float32x4_t vzero = vdupq_n_f32(0.0f);
    for ( int i = 0; i < numOccluders; ++i )
    {
        bool occluded = true;
        for ( int pIdx = 0; pIdx < 5; ++pIdx )
        {
            const float32x4_t p = vld1q_f32(plane[pIdx]);
            const uint32x4_t gt0 = vcgtq_f32(p, vzero);
            const float32x4_t corner = vbslq_f32(gt0, vmax, vmin);
            const float32x4_t prod = vmulq_f32(p, corner);
            // lane 3 of corner is 0.0f, so vaddvq_f32(prod) == dot(p.xyz, corner.xyz)
            if ( !(vaddvq_f32(prod) - vgetq_lane_f32(p, 3) < 0.0f) )
            {
                occluded = false;
                break;
            }
        }
        plane += 5;
        if ( occluded )
            return 1;
    }
#else
    for ( int i = 0; i < numOccluders; ++i )
    {
        if ( R_DpvsEvalPlaneMax(plane[0], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(plane[1], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(plane[2], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(plane[3], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(plane[4], bmin, bmax) < 0.0f )
        {
            return 1;
        }
        plane += 5;
    }
#endif
    return 0;
}

float (*__cdecl TestOccludersPartial(const float (*bounds)[3], int *numOccludersPtr, float (*plane)[4]))[4]
{
    const float *bmin = bounds[0];
    const float *bmax = bounds[1];

#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t vmin = { bmin[0], bmin[1], bmin[2], 0.0f };
    const float32x4_t vmax = { bmax[0], bmax[1], bmax[2], 0.0f };
    const float32x4_t vzero = vdupq_n_f32(0.0f);
#endif

    for ( int planeIdx = 0; planeIdx < *numOccludersPtr; ++planeIdx )
    {
        float (*cur)[4] = &plane[5 * planeIdx];
#if defined(__aarch64__) && !defined(_MSC_VER)
        float32x4_t p[5];
        uint32x4_t gt0[5];
        bool fullyOccluded = true;
        for ( int k = 0; k < 5; ++k )
        {
            p[k] = vld1q_f32(cur[k]);
            gt0[k] = vcgtq_f32(p[k], vzero);
            const float32x4_t cMax = vbslq_f32(gt0[k], vmax, vmin);
            if ( !(vaddvq_f32(vmulq_f32(p[k], cMax)) - vgetq_lane_f32(p[k], 3) < 0.0f) )
                fullyOccluded = false;
        }
        if ( fullyOccluded )
        {
            *numOccludersPtr = 0;
            return 0;
        }
        bool disjoint = false;
        for ( int k = 0; k < 5; ++k )
        {
            const float32x4_t cMin = vbslq_f32(gt0[k], vmin, vmax);
            if ( vaddvq_f32(vmulq_f32(p[k], cMin)) - vgetq_lane_f32(p[k], 3) >= 0.0f )
            {
                disjoint = true;
                break;
            }
        }
#else
        if ( R_DpvsEvalPlaneMax(cur[0], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(cur[1], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(cur[2], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(cur[3], bmin, bmax) < 0.0f
          && R_DpvsEvalPlaneMax(cur[4], bmin, bmax) < 0.0f )
        {
            *numOccludersPtr = 0;
            return 0;
        }
        const bool disjoint =
             R_DpvsEvalPlaneMin(cur[0], bmin, bmax) >= 0.0f
          || R_DpvsEvalPlaneMin(cur[1], bmin, bmax) >= 0.0f
          || R_DpvsEvalPlaneMin(cur[2], bmin, bmax) >= 0.0f
          || R_DpvsEvalPlaneMin(cur[3], bmin, bmax) >= 0.0f
          || R_DpvsEvalPlaneMin(cur[4], bmin, bmax) >= 0.0f;
#endif
        if ( disjoint )
        {
            const int idx = --*numOccludersPtr;
            if ( idx != planeIdx )
            {
                float tmp[5][4];
                float (*last)[4] = &plane[5 * idx];
                memcpy(tmp, last, sizeof(tmp));
                memcpy(last, cur, sizeof(tmp));
                memcpy(cur, tmp, sizeof(tmp));
            }
        }
    }
    return plane;
}

bool __cdecl R_CalcSurfaceNoDynamicShadow(unsigned int bits, GfxSurface *localSurfaces, GfxDrawSurf *localDrawSurfaces)
{
    unsigned int v3; // ecx
    GfxDrawSurf *surfaceMaterials; // [esp+1Ch] [ebp-30h]
    unsigned int bit; // [esp+30h] [ebp-1Ch]
    unsigned int indexLow; // [esp+34h] [ebp-18h]
    bool index0; // [esp+3Ch] [ebp-10h]
    bool index2; // [esp+40h] [ebp-Ch]
    bool index1; // [esp+48h] [ebp-4h]

    index0 = dpvsGlob.sunShadow.viewDir[0] < 0.0;
    index1 = dpvsGlob.sunShadow.viewDir[1] < 0.0;
    index2 = dpvsGlob.sunShadow.viewDir[2] < 0.0;
    indexLow = 0;
    bit = 0x80000000;
    while ( bits )
    {
        if ( (bits & bit) != 0 )
        {
            bits &= ~bit;
            surfaceMaterials = &localDrawSurfaces[indexLow];
            v3 = (((float)((float)((float)((float)(localSurfaces[indexLow].bounds[index0][0] * dpvsGlob.sunShadow.viewDir[0])
                                                                     + (float)(localSurfaces[indexLow].bounds[index1][1] * dpvsGlob.sunShadow.viewDir[1]))
                                                     + (float)(localSurfaces[indexLow].bounds[index2][2] * dpvsGlob.sunShadow.viewDir[2]))
                                     - dpvsGlob.sunShadow.viewDirDist) > dpvsGlob.sunShadow.sunShadowDrawDist) << 25)
                 | HIDWORD(surfaceMaterials->packed) & 0xFDFFFFFF;
            //*(unsigned int *)&surfaceMaterials->fields = surfaceMaterials->fields;
            surfaceMaterials->packed = surfaceMaterials->packed;
            HIDWORD(surfaceMaterials->packed) = v3;
        }
        ++indexLow;
        bit >>= 1;
    }
    return 0;
}

void __cdecl R_AddCellStaticSurfacesInFrustumCmd(DpvsStaticCellCmd *data)
{
    unsigned int viewIndex; // [esp+4h] [ebp-4h]

    viewIndex = data->viewIndex;
    g_smodelVisData = g_worldDpvs->smodelVisData[viewIndex];
    g_surfaceVisData = g_worldDpvs->surfaceVisData[viewIndex];
    R_AddCellStaticSurfacesInFrustum(data);
    if ( rg.drawWorld )
        R_AddCellCullGroupsInFrustum(data);
}

int __cdecl R_AddCellStaticSurfacesInFrustum(DpvsStaticCellCmd *dpvsCell)
{
    unsigned int v2; // edx

    unsigned int v5; // [esp+8h] [ebp-15DCh]
    unsigned int bits; // [esp+10h] [ebp-15D4h]
    unsigned int k; // [esp+14h] [ebp-15D0h]
    int j; // [esp+18h] [ebp-15CCh]
    float alignas(16) planebuf[320][4];
    float (*occluderPlanes)[4]; // [esp+146Ch] [ebp-178h]
    const GfxCell *cell; // [esp+1470h] [ebp-174h]
    DpvsClipPlanes out; // [esp+1474h] [ebp-170h] BYREF
    GfxAabbTree *tree; // [esp+15C4h] [ebp-20h]
    unsigned int v14; // [esp+15C8h] [ebp-1Ch]
    DpvsPlanes planes; // [esp+15CCh] [ebp-18h]
    unsigned int v16; // [esp+15D4h] [ebp-10h]
    GfxAabbTree *aabbTree; // [esp+15D8h] [ebp-Ch]
    unsigned int i; // [esp+15DCh] [ebp-8h]
    int v19; // [esp+15E0h] [ebp-4h]

    v19 = 0;
    cell = dpvsCell->cell;
    aabbTree = cell->aabbTree;
    if (!aabbTree)
        return v19;

    planes.count = dpvsCell->planeCount;

    iassert(planes.count <= (10 + 4 + 2));
    iassert(planes.count);

    planes.planes = dpvsCell->planes;
    tree = aabbTree;
    for (i = 0; i < planes.count; ++i)
        R_CopyClipPlanes(&planes.planes[i], &out.planes[i]);

    out.count = planes.count;

    if (dpvsCell->viewIndex)
    {
        v19 = R_AddAabbTreeSurfacesInFrustum_r(tree, &out, 1, 0, dpvsGlob.occluderPlanes);
    }
    else
    {
        occluderPlanes = planebuf;
        for (j = 0; j < 5 * dpvsGlob.numOccluders; ++j)
        {
            float *v3 = occluderPlanes[j];
            float *v4 = dpvsGlob.occluderPlanes[j];
            v3[0] = v4[0];
            v3[1] = v4[1];
            v3[2] = v4[2];
            v3[3] = v4[3];
        }
        v19 = R_AddAabbTreeSurfacesInFrustum_r(tree, &out, 1, dpvsGlob.numOccluders, occluderPlanes);
    }
    if ( sm_enable->current.enabled )
    {
        v16 = g_worldDpvs->staticSurfaceCount >> 5;
        for (k = 0; k < v16; ++k)
        {
            bits = g_surfaceVisData[k];
            if (bits)
                R_CalcSurfaceNoDynamicShadow(bits, &g_worldDpvs->surfaces[32 * k], &g_worldDpvs->surfaceMaterials[32 * k]);
        }
        v14 = g_worldDpvs->staticSurfaceCount % 0x20;
        if (v14)
        {
            v5 = g_worldDpvs->staticSurfaceCount >> 5;
            v2 = g_surfaceVisData[v5] & (-1 << (32 - v14));
            if (v2)
                R_CalcSurfaceNoDynamicShadow(v2, &g_worldDpvs->surfaces[32 * v5], &g_worldDpvs->surfaceMaterials[32 * v5]);
        }
    }
    return v19;
}

int __cdecl R_AddAabbTreeSurfacesInFrustum_r(
    const GfxAabbTree *tree,
    const DpvsClipPlanes *planes,
    int treeDepth,
    int numOccluders,
    float (*occluderPlanes)[4])
{
    int v6; // [esp+8h] [ebp-1C8h]
    int v7; // [esp+Ch] [ebp-1C4h]
    GfxSurface *v8; // [esp+14h] [ebp-1BCh]
    int v9; // [esp+18h] [ebp-1B8h]
    int v10; // [esp+1Ch] [ebp-1B4h]
    GfxStaticModelInst *minmax; // [esp+20h] [ebp-1B0h]
    const GfxAabbTree *children; // [esp+2Ch] [ebp-1A4h]
    unsigned int childIndex; // [esp+30h] [ebp-1A0h]
    unsigned int childCount; // [esp+34h] [ebp-19Ch]
    unsigned int v15; // [esp+38h] [ebp-198h]
    unsigned __int16 *v16; // [esp+3Ch] [ebp-194h]
    unsigned __int16 *smodelIndexes; // [esp+40h] [ebp-190h]
    unsigned int v18; // [esp+44h] [ebp-18Ch]
    unsigned int i; // [esp+48h] [ebp-188h]
    unsigned int smodelChildIndex; // [esp+4Ch] [ebp-184h]
    unsigned int surfaceCount; // [esp+50h] [ebp-180h]
    unsigned __int16 *v22; // [esp+54h] [ebp-17Ch]
    unsigned __int16 *indices; // [esp+58h] [ebp-178h]
    unsigned int smodelIndexCount; // [esp+5Ch] [ebp-174h]
    DpvsClipPlanes clipPlanes; // [esp+60h] [ebp-170h] BYREF
    const DpvsPlane *plane; // [esp+1B0h] [ebp-20h]
    unsigned int planeCount; // [esp+1B4h] [ebp-1Ch]
    unsigned int smodelIndexIter; // [esp+1B8h] [ebp-18h]
    unsigned int surfIndex; // [esp+1BCh] [ebp-14h]
    unsigned int surfNodeIndex; // [esp+1C0h] [ebp-10h]
    unsigned int planeIndex; // [esp+1C4h] [ebp-Ch]
    int finalTreeDepth; // [esp+1C8h] [ebp-8h]
    unsigned int smodelIndex; // [esp+1CCh] [ebp-4h]

    finalTreeDepth = treeDepth;
    if (numOccluders)
    {
        occluderPlanes = TestOccludersPartial((const float (*)[3])tree, &numOccluders, occluderPlanes);
        if (occluderPlanes)
        {
            if (!numOccluders && r_showOccluders->current.integer >= 3)
                R_AddDebugBox(&frontEndDataOut->debugGlobals, tree->mins, tree->maxs, colorCyan);
        }
    }
    if (occluderPlanes)
    {
        clipPlanes.count = 0;
        planeCount = planes->count;
        planeIndex = 0;
        plane = (const DpvsPlane *)planes;
        while (planeIndex < planeCount)
        {
            if (R_DpvsPlaneMaxSignedDistToBox(plane, tree->mins) <= 0.0)
                return finalTreeDepth;
            if (R_DpvsPlaneMinSignedDistToBox(plane, tree->mins) < 0.0)
                clipPlanes.planes[clipPlanes.count++] = *plane;
            ++planeIndex;
            ++plane;
        }
    }
    else
    {
        clipPlanes.count = 0;
    }
    if (occluderPlanes)
    {
        if (clipPlanes.count || numOccluders)
        {
            if (tree->childCount)
            {
                children = (const GfxAabbTree *)((char *)tree + tree->childrenOffset);
                childCount = tree->childCount;
                for (childIndex = 0; childIndex < childCount; ++childIndex)
                    R_AddAabbTreeSurfacesInFrustum_r(&children[childIndex], &clipPlanes, 0, numOccluders, occluderPlanes);
            }
            else
            {
                if (r_showAabbTrees->current.integer)
                    R_AddDebugBox(&frontEndDataOut->debugGlobals, tree->mins, tree->maxs, colorOrange);
                if (rg.drawSModels)
                {
                    v18 = tree->smodelIndexCount;
                    if (tree->smodelIndexCount)
                    {
                        smodelIndexes = tree->smodelIndexes;
                        for (smodelChildIndex = 0; smodelChildIndex < v18; ++smodelChildIndex)
                        {
                            v9 = numOccluders;
                            v10 = smodelIndexes[smodelChildIndex];
                            if (!g_smodelVisData[v10])
                            {
                                minmax = &g_worldDpvs->smodelInsts[v10];
                                if (!R_CullBoxLeaf(minmax->mins, &clipPlanes))
                                {
                                    if (TestOccluders((const float (*)[3])minmax, v9, occluderPlanes))
                                    {
                                        if (r_showOccluders->current.integer >= 2)
                                            R_AddDebugBox(&frontEndDataOut->debugGlobals, minmax->mins, minmax->maxs, colorOrange);
                                    }
                                    else
                                    {
                                        g_smodelVisData[v10] = 1;
                                    }
                                }
                            }
                        }
                    }
                }
                if (rg.drawWorld)
                {
                    v15 = tree->surfaceCount;
                    if (tree->surfaceCount)
                    {
                        v16 = &g_worldDpvs->sortedSurfIndex[tree->startSurfIndex];
                        for (i = 0; i < v15; ++i)
                        {
                            v6 = numOccluders;
                            v7 = v16[i];
                            if (!g_surfaceVisData[v7])
                            {
                                v8 = &g_worldDpvs->surfaces[v7];
                                if (!R_CullBoxLeaf(v8->bounds[0], &clipPlanes))
                                {
                                    if (TestOccluders(v8->bounds, v6, occluderPlanes))
                                    {
                                        if (r_showOccluders->current.integer >= 2)
                                            R_AddDebugBox(&frontEndDataOut->debugGlobals, v8->bounds[0], v8->bounds[1], colorOrange);
                                    }
                                    else
                                    {
                                        if ((r_showAabbTrees->current.integer & 2) != 0)
                                            R_AddDebugBox(&frontEndDataOut->debugGlobals, v8->bounds[0], v8->bounds[1], colorGreen);
                                        g_surfaceVisData[v7] = 1;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        else
        {
            if (r_showAabbTrees->current.integer)
                R_AddDebugBox(&frontEndDataOut->debugGlobals, tree->mins, tree->maxs, colorYellow);
            if (rg.drawSModels)
            {
                smodelIndexCount = tree->smodelIndexCount;
                if (tree->smodelIndexCount)
                {
                    indices = tree->smodelIndexes;
                    for (smodelIndexIter = 0; smodelIndexIter < smodelIndexCount; ++smodelIndexIter)
                    {
                        smodelIndex = indices[smodelIndexIter];
                        g_smodelVisData[smodelIndex] = 1;
                    }
                }
            }
            if (rg.drawWorld)
            {
                surfaceCount = tree->surfaceCount;
                if (tree->surfaceCount)
                {
                    v22 = &g_worldDpvs->sortedSurfIndex[tree->startSurfIndex];
                    for (surfNodeIndex = 0; surfNodeIndex < surfaceCount; ++surfNodeIndex)
                    {
                        surfIndex = v22[surfNodeIndex];
                        g_surfaceVisData[surfIndex] = 1;
                    }
                }
            }
        }
    }
    else if (r_showOccluders->current.integer >= 2)
    {
        R_AddDebugBox(&frontEndDataOut->debugGlobals, tree->mins, tree->maxs, colorBlue);
    }
    return finalTreeDepth;
}

double __cdecl R_DpvsPlaneMinSignedDistToBox(const DpvsPlane *plane, const float *minmax)
{
    return (float)((float)(*(const float *)((char *)minmax - plane->side[2] + 28) * plane->coeffs[2])
                             + (float)((float)(*(const float *)((char *)minmax - plane->side[1] + 20) * plane->coeffs[1])
                                             + (float)((float)(*(const float *)((char *)minmax - plane->side[0] + 12) * plane->coeffs[0])
                                                             + plane->coeffs[3])));
}

int __cdecl R_CullBoxLeaf(const float *minmax, DpvsClipPlanes *planes)
{
    DpvsClipPlanes *plane; // [esp+8h] [ebp-8h]
    unsigned int planeIndex; // [esp+Ch] [ebp-4h]

    planeIndex = 0;
    plane = planes;
    while ( planeIndex < planes->count )
    {
        if ( R_DpvsPlaneMaxSignedDistToBox(plane->planes, minmax) <= 0.0 )
            return 1;
        ++planeIndex;
        plane = (DpvsClipPlanes *)((char *)plane + 20);
    }
    return 0;
}

void __cdecl R_CopyClipPlanes(const DpvsPlane *in, DpvsPlane *out)
{
    *out = *in;
}

void __cdecl R_AddCellCullGroupsInFrustum(DpvsStaticCellCmd *dpvsCell)
{
    int v1; // [esp+4h] [ebp-3Ch]
    DpvsPlane *plane; // [esp+Ch] [ebp-34h]
    int v3; // [esp+10h] [ebp-30h]
    const unsigned __int16 *indices; // [esp+1Ch] [ebp-24h]
    GfxCullGroup *group; // [esp+24h] [ebp-1Ch]
    int count; // [esp+28h] [ebp-18h]
    const GfxCell *cell; // [esp+2Ch] [ebp-14h]
    int planeCount; // [esp+30h] [ebp-10h]
    const DpvsPlane *planes; // [esp+34h] [ebp-Ch]
    int groupCount; // [esp+38h] [ebp-8h]
    const int *cullGroup; // [esp+3Ch] [ebp-4h]

    cell = dpvsCell->cell;
    planes = dpvsCell->planes;
    planeCount = dpvsCell->planeCount;
    groupCount = cell->cullGroupCount;
    for (cullGroup = cell->cullGroups; groupCount; ++cullGroup)
    {
        group = &g_worldDpvs->cullGroups[*cullGroup];
        v3 = 0;
        plane = (DpvsPlane *)planes;
        while (v3 < planeCount)
        {
            if (R_DpvsPlaneMaxSignedDistToBox(plane, group->mins) <= 0.0)
            {
                v1 = 1;
                goto LABEL_9;
            }
            ++v3;
            ++plane;
        }
        v1 = 0;
    LABEL_9:
        if (v1)
            break;
        if ((r_showPortals->current.integer & 1) != 0)
            R_AddDebugBox(&frontEndDataOut->debugGlobals, group->mins, group->maxs, colorLtYellow);
        if (!group->surfaceCount)
            break;
        indices = &g_worldDpvs->sortedSurfIndex[group->startSurfIndex];
        for (count = 0; count < group->surfaceCount; ++count)
            g_surfaceVisData[indices[count]] = 1;
        --groupCount;
    }
}

void __cdecl R_AddSkySurfacesDpvs(const DpvsPlane *planes, int planeCount)
{
    int numOccluders; // [esp+0h] [ebp-168h]
    int v3; // [esp+4h] [ebp-164h]
    GfxSurface *v4; // [esp+Ch] [ebp-15Ch]
    DpvsClipPlanes clipPlanes; // [esp+10h] [ebp-158h] BYREF
    int surfIndex; // [esp+160h] [ebp-8h]
    int planeIndex; // [esp+164h] [ebp-4h]

    if (!Sys_IsMainThread()
        && !Assert_MyHandler(
            "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_dpvs_static.cpp",
            1630,
            0,
            "%s",
            "Sys_IsMainThread()"))
    {
        __debugbreak();
    }
    g_smodelVisData = rgp.world->dpvs.smodelVisData[0];
    g_surfaceVisData = rgp.world->dpvs.surfaceVisData[0];
    for (planeIndex = 0; planeIndex < planeCount; ++planeIndex)
        R_CopyClipPlanes(&planes[planeIndex], &clipPlanes.planes[planeIndex]);
    clipPlanes.count = planeCount;
    for (surfIndex = 0; surfIndex < rgp.world->skySurfCount; ++surfIndex)
    {
        numOccluders = dpvsGlob.numOccluders;
        v3 = rgp.world->skyStartSurfs[surfIndex];
        if (!g_surfaceVisData[v3])
        {
            v4 = &g_worldDpvs->surfaces[v3];
            if (!R_CullBoxLeaf(v4->bounds[0], &clipPlanes))
            {
                if (TestOccluders(v4->bounds, numOccluders, dpvsGlob.occluderPlanes))
                {
                    if (r_showOccluders->current.integer >= 2)
                        R_AddDebugBox(&frontEndDataOut->debugGlobals, v4->bounds[0], v4->bounds[1], colorOrange);
                }
                else
                {
                    if ((r_showAabbTrees->current.integer & 2) != 0)
                        R_AddDebugBox(&frontEndDataOut->debugGlobals, v4->bounds[0], v4->bounds[1], colorGreen);
                    g_surfaceVisData[v3] = 1;
                }
            }
        }
    }
}
