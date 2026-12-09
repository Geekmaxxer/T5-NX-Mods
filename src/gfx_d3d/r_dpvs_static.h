#pragma once
#include "r_dpvs.h"

struct DpvsStaticCellCmd;

struct GfxSurface;
union GfxDrawSurf;

struct DpvsPlanes // sizeof=0x8
{                                       // XREF: R_AddCellStaticSurfacesInFrustum/r
    const DpvsPlane *planes;            // XREF: R_AddCellStaticSurfacesInFrustum+AF/w
    int count;                          // XREF: R_AddCellStaticSurfacesInFrustum+4B/w
};

char __cdecl TestOccluders(const float (*bounds)[3], int numOccluders, float (*plane)[4]);
float (*__cdecl TestOccludersPartial(const float (*bounds)[3], int *numOccludersPtr, float (*plane)[4]))[4];
bool __cdecl R_CalcSurfaceNoDynamicShadow(unsigned int bits, GfxSurface *localSurfaces, GfxDrawSurf *localDrawSurfaces);
void __cdecl R_AddCellStaticSurfacesInFrustumCmd(DpvsStaticCellCmd *data);
int __cdecl R_AddCellStaticSurfacesInFrustum(DpvsStaticCellCmd *dpvsCell);
int __cdecl R_AddAabbTreeSurfacesInFrustum_r(
                const GfxAabbTree *tree,
                const DpvsClipPlanes *planes,
                int treeDepth,
                int numOccluders,
                float (*occluderPlanes)[4]);
inline float __cdecl R_DpvsPlaneMinSignedDistToBox(const DpvsPlane *plane, const float *minmax)
{
    const float x = *(const float *)((const char *)minmax + (12 - (int)plane->side[0]));
    const float y = *(const float *)((const char *)minmax + (20 - (int)plane->side[1]));
    const float z = *(const float *)((const char *)minmax + (28 - (int)plane->side[2]));
    return x * plane->coeffs[0] + y * plane->coeffs[1] + z * plane->coeffs[2] + plane->coeffs[3];
}
int __cdecl R_CullBoxLeaf(const float *minmax, DpvsClipPlanes *planes);
void __cdecl R_CopyClipPlanes(const DpvsPlane *in, DpvsPlane *out);
void __cdecl R_AddCellCullGroupsInFrustum(DpvsStaticCellCmd *dpvsCell);
void __cdecl R_AddSkySurfacesDpvs(const DpvsPlane *planes, int planeCount);
