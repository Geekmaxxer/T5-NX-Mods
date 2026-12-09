#include "r_model_skin.h"
#include "r_dvars.h"
#include <win32/win_common.h>
#include "r_dobj_skin.h"
#include <qcommon/threads.h>
#include <EffectsCore/fx_marks.h>
#include <win32/win_main.h>
#if defined(__aarch64__) && !defined(_MSC_VER)
#include <arm_neon.h>
#endif

#if defined(__aarch64__) && !defined(_MSC_VER)
static inline float32x4_t R_TransformSkelMatVec(const float * __restrict__ in1, const DObjSkelMat * __restrict__ mat)
{
    const float32x4_t r0 = vld1q_f32(mat->axis[0]);
    const float32x4_t r1 = vld1q_f32(mat->axis[1]);
    const float32x4_t r2 = vld1q_f32(mat->axis[2]);
    const float32x4_t r3 = vld1q_f32(mat->origin);
    return vfmaq_n_f32(vfmaq_n_f32(vfmaq_n_f32(r3, r0, in1[0]), r1, in1[1]), r2, in1[2]);
}

static inline unsigned int R_PackUnitVecNeon(float32x4_t rot, float32x4_t v127, float32x4_t v127_5)
{
    const int32x4_t i32 = vsetq_lane_s32(63, vcvtq_s32_f32(vfmaq_f32(v127_5, rot, v127)), 3);
    const int16x4_t i16 = vqmovn_s32(i32);
    const uint8x8_t u8 = vqmovun_s16(vcombine_s16(i16, i16));
    return vget_lane_u32(vreinterpret_u32_u8(u8), 0);
}

static inline void MatrixTransformBasisWithRows(
                PackedUnitVec normal,
                PackedUnitVec tangent,
                float32x4_t r0,
                float32x4_t r1,
                float32x4_t r2,
                GfxPackedVertex * __restrict__ vert)
{
    const float32x4_t v127 = vdupq_n_f32(127.0f);
    const float32x4_t v127_5 = vdupq_n_f32(127.5f);
    constexpr float invScale = 1.0f / 32385.0f;

    const float nScale = ((float)normal.array[3] + 192.0f) * invScale;
    const float nx = ((float)normal.array[0] - 127.0f) * nScale;
    const float ny = ((float)normal.array[1] - 127.0f) * nScale;
    const float nz = ((float)normal.array[2] - 127.0f) * nScale;
    const float32x4_t nRot = vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(r0, nx), r1, ny), r2, nz);
    vert->normal.packed = R_PackUnitVecNeon(nRot, v127, v127_5);

    const float tScale = ((float)tangent.array[3] + 192.0f) * invScale;
    const float tx = ((float)tangent.array[0] - 127.0f) * tScale;
    const float ty = ((float)tangent.array[1] - 127.0f) * tScale;
    const float tz = ((float)tangent.array[2] - 127.0f) * tScale;
    const float32x4_t tRot = vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(r0, tx), r1, ty), r2, tz);
    vert->tangent.packed = R_PackUnitVecNeon(tRot, v127, v127_5);
}

static inline void MatrixTransformBasisOnlyInline(
                PackedUnitVec normal,
                PackedUnitVec tangent,
                const DObjSkelMat * __restrict__ mat,
                GfxPackedVertex * __restrict__ vert)
{
    MatrixTransformBasisWithRows(normal, tangent, vld1q_f32(mat->axis[0]), vld1q_f32(mat->axis[1]), vld1q_f32(mat->axis[2]), vert);
}
#endif

static inline void R_TransformSkelMatFast(const float * __restrict__ in1, const DObjSkelMat * __restrict__ mat, float * __restrict__ out)
{
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t r0 = vld1q_f32(mat->axis[0]);
    const float32x4_t r1 = vld1q_f32(mat->axis[1]);
    const float32x4_t r2 = vld1q_f32(mat->axis[2]);
    const float32x4_t r3 = vld1q_f32(mat->origin);
    const float32x4_t p = vfmaq_n_f32(vfmaq_n_f32(vfmaq_n_f32(r3, r0, in1[0]), r1, in1[1]), r2, in1[2]);
    out[0] = vgetq_lane_f32(p, 0);
    out[1] = vgetq_lane_f32(p, 1);
    out[2] = vgetq_lane_f32(p, 2);
#else
    out[0] = in1[0] * mat->axis[0][0] + in1[1] * mat->axis[1][0] + in1[2] * mat->axis[2][0] + mat->origin[0];
    out[1] = in1[0] * mat->axis[0][1] + in1[1] * mat->axis[1][1] + in1[2] * mat->axis[2][1] + mat->origin[1];
    out[2] = in1[0] * mat->axis[0][2] + in1[1] * mat->axis[1][2] + in1[2] * mat->axis[2][2] + mat->origin[2];
#endif
}

static inline void MatrixTransformVertexAndBasisInline(
                const float *offset,
                float binormalSign,
                PackedUnitVec normal,
                PackedUnitVec tangent,
                const DObjSkelMat *mat,
                GfxPackedVertex *vert)
{
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t r0 = vld1q_f32(mat->axis[0]);
    const float32x4_t r1 = vld1q_f32(mat->axis[1]);
    const float32x4_t r2 = vld1q_f32(mat->axis[2]);
    const float32x4_t r3 = vld1q_f32(mat->origin);

    const float32x4_t pos = vsetq_lane_f32(
        binormalSign,
        vfmaq_n_f32(vfmaq_n_f32(vfmaq_n_f32(r3, r0, offset[0]), r1, offset[1]), r2, offset[2]),
        3);
    vst1q_f32(vert->xyz, pos);
    MatrixTransformBasisWithRows(normal, tangent, r0, r1, r2, vert);
#else
    vert->xyz[0] = offset[0] * mat->axis[0][0] + offset[1] * mat->axis[1][0] + offset[2] * mat->axis[2][0] + mat->origin[0];
    vert->xyz[1] = offset[0] * mat->axis[0][1] + offset[1] * mat->axis[1][1] + offset[2] * mat->axis[2][1] + mat->origin[1];
    vert->xyz[2] = offset[0] * mat->axis[0][2] + offset[1] * mat->axis[1][2] + offset[2] * mat->axis[2][2] + mat->origin[2];
    vert->binormalSign = binormalSign;

    const float nScale = ((float)normal.array[3] + 192.0f) / 32385.0f;
    const float nx = ((float)normal.array[0] - 127.0f) * nScale;
    const float ny = ((float)normal.array[1] - 127.0f) * nScale;
    const float nz = ((float)normal.array[2] - 127.0f) * nScale;
    const float nrx = nx * mat->axis[0][0] + ny * mat->axis[1][0] + nz * mat->axis[2][0];
    const float nry = nx * mat->axis[0][1] + ny * mat->axis[1][1] + nz * mat->axis[2][1];
    const float nrz = nx * mat->axis[0][2] + ny * mat->axis[1][2] + nz * mat->axis[2][2];
    PackedUnitVec packedN;
    packedN.array[0] = (unsigned __int8)(int)(nrx * 127.0f + 127.5f);
    packedN.array[1] = (unsigned __int8)(int)(nry * 127.0f + 127.5f);
    packedN.array[2] = (unsigned __int8)(int)(nrz * 127.0f + 127.5f);
    packedN.array[3] = 63;
    vert->normal = packedN;

    const float tScale = ((float)tangent.array[3] + 192.0f) / 32385.0f;
    const float tx = ((float)tangent.array[0] - 127.0f) * tScale;
    const float ty = ((float)tangent.array[1] - 127.0f) * tScale;
    const float tz = ((float)tangent.array[2] - 127.0f) * tScale;
    const float trx = tx * mat->axis[0][0] + ty * mat->axis[1][0] + tz * mat->axis[2][0];
    const float try_ = tx * mat->axis[0][1] + ty * mat->axis[1][1] + tz * mat->axis[2][1];
    const float trz = tx * mat->axis[0][2] + ty * mat->axis[1][2] + tz * mat->axis[2][2];
    PackedUnitVec packedT;
    packedT.array[0] = (unsigned __int8)(int)(trx * 127.0f + 127.5f);
    packedT.array[1] = (unsigned __int8)(int)(try_ * 127.0f + 127.5f);
    packedT.array[2] = (unsigned __int8)(int)(trz * 127.0f + 127.5f);
    packedT.array[3] = 63;
    vert->tangent = packedT;
#endif
}

bool TensionUsage[4];
float TensionBuffer[4][4000];

void __cdecl R_SkinXSurfaceSkinned(
                const XSurface *xsurf,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertex *skinVerticesOut)
{
    if ( (xsurf->flags & 0x80) != 0 )
        R_SkinXSurfaceWeight(xsurf, xsurf->verts0, &xsurf->vertInfo, boneMatrix, skinVerticesOut);
    else
        R_SkinXSurfaceRigid(xsurf, xsurf->vertCount, boneMatrix, skinVerticesOut);
}

void __cdecl R_SkinXSurfaceWeight(
                const XSurface *xsurf,
                const GfxPackedVertex *inVerts,
                const XSurfaceVertexInfo *vertexInfo,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertex *outVerts)
{
    unsigned int numVerts; // [esp+8h] [ebp-20h]
    unsigned int iVert; // [esp+10h] [ebp-18h]
    const unsigned __int16 *vertsBlend; // [esp+18h] [ebp-10h]
    const GfxPackedVertex *pverts; // [esp+1Ch] [ebp-Ch]
    int vertIndex; // [esp+20h] [ebp-8h]

    vertIndex = 0;
    vertsBlend = vertexInfo->vertsBlend;
    numVerts = vertexInfo->vertCount[3] + vertexInfo->vertCount[2] + vertexInfo->vertCount[1] + vertexInfo->vertCount[0];
    pverts = inVerts;
    if ( numVerts )
    {
        if ( vertexInfo->vertCount[0] )
        {
            R_SkinXSurfaceWeight0(inVerts, vertsBlend, vertexInfo->vertCount[0], boneMatrix, outVerts);
            pverts = &inVerts[vertexInfo->vertCount[0]];
            vertIndex = vertexInfo->vertCount[0];
            vertsBlend += vertIndex;
        }
        if ( vertexInfo->vertCount[1] )
        {
            R_SkinXSurfaceWeight1(pverts, vertsBlend, vertexInfo->vertCount[1], boneMatrix, &outVerts[vertIndex]);
            pverts += vertexInfo->vertCount[1];
            vertIndex += vertexInfo->vertCount[1];
            vertsBlend += 3 * vertexInfo->vertCount[1];
        }
        if ( vertexInfo->vertCount[2] )
        {
            R_SkinXSurfaceWeight2(pverts, vertsBlend, vertexInfo->vertCount[2], boneMatrix, &outVerts[vertIndex]);
            pverts += vertexInfo->vertCount[2];
            vertIndex += vertexInfo->vertCount[2];
            vertsBlend += 5 * vertexInfo->vertCount[2];
        }
        if ( vertexInfo->vertCount[3] )
        {
            R_SkinXSurfaceWeight3(pverts, vertsBlend, vertexInfo->vertCount[3], boneMatrix, &outVerts[vertIndex]);
        }
        if ( numVerts <= 0x3E8 && vertexInfo->tensionData && !r_tension_enable->current.enabled )
        {
            for ( iVert = 0; iVert < numVerts; ++iVert )
            {
                outVerts[iVert].binormalSign = outVerts[iVert].binormalSign >= 0.0f ? 1.0f : -1.0f;
            }
        }
    }
}

#ifndef KISAK_RESTRICT
#if defined(_MSC_VER)
#define KISAK_RESTRICT __restrict
#else
#define KISAK_RESTRICT __restrict__
#endif
#endif

void __cdecl R_SkinXSurfaceWeight0(
                const GfxPackedVertex * KISAK_RESTRICT vertsIn,
                const unsigned __int16 * KISAK_RESTRICT vertexBlend,
                int vertCount,
                const DObjSkelMat * KISAK_RESTRICT boneMatrix,
                GfxPackedVertex * KISAK_RESTRICT vertsOut)
{
    int vertIndex;

#ifndef NDEBUG
    if ( !vertsOut
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 1067, 0, "%s", "vertsOut") )
    {
        __debugbreak();
    }
#endif
#if defined(__aarch64__) && !defined(_MSC_VER)
    unsigned int lastOffset = ~0u;
    float32x4_t r0 = vdupq_n_f32(0.0f), r1 = r0, r2 = r0, r3 = r0;
    for ( vertIndex = 0; vertIndex < vertCount; ++vertIndex, ++vertsIn, ++vertexBlend, ++vertsOut )
    {
        const unsigned int off = *vertexBlend;
        if ( off != lastOffset )
        {
            lastOffset = off;
            const DObjSkelMat *mat = (const DObjSkelMat *)((const char *)boneMatrix + off);
            r0 = vld1q_f32(mat->axis[0]);
            r1 = vld1q_f32(mat->axis[1]);
            r2 = vld1q_f32(mat->axis[2]);
            r3 = vld1q_f32(mat->origin);
        }
        const float32x4_t pos = vsetq_lane_f32(
            vertsIn->binormalSign,
            vfmaq_n_f32(vfmaq_n_f32(vfmaq_n_f32(r3, r0, vertsIn->xyz[0]), r1, vertsIn->xyz[1]), r2, vertsIn->xyz[2]),
            3);
        vst1q_f32(vertsOut->xyz, pos);
        MatrixTransformBasisWithRows(vertsIn->normal, vertsIn->tangent, r0, r1, r2, vertsOut);
        vertsOut->color.packed = vertsIn->color.packed;
        vertsOut->texCoord.packed = vertsIn->texCoord.packed;
    }
#else
    vertIndex = 0;
    while ( vertIndex < vertCount )
    {
        MatrixTransformVertexAndBasisInline(
            vertsIn->xyz,
            vertsIn->binormalSign,
            vertsIn->normal,
            vertsIn->tangent,
            (const DObjSkelMat *)((char *)boneMatrix + *vertexBlend),
            vertsOut);
        vertsOut->color.packed = vertsIn->color.packed;
        vertsOut->texCoord.packed = vertsIn->texCoord.packed;
        ++vertIndex;
        ++vertsIn;
        ++vertexBlend;
        ++vertsOut;
    }
#endif
}

void __cdecl MatrixTransformVertexAndBasis(
                const float *offset,
                float binormalSign,
                PackedUnitVec normal,
                PackedUnitVec tangent,
                const DObjSkelMat *mat,
                GfxPackedVertex *vert)
{
    MatrixTransformVertexAndBasisInline(offset, binormalSign, normal, tangent, mat, vert);
}

void __cdecl R_SkinXSurfaceWeight1(
                const GfxPackedVertex * __restrict__ vertsIn,
                const unsigned __int16 * __restrict__ vertexBlend,
                int vertCount,
                const DObjSkelMat * __restrict__ boneMatrix,
                GfxPackedVertex * __restrict__ vertsOut)
{
    int vertIndex;

#ifndef NDEBUG
    if ( !vertsOut
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 1100, 0, "%s", "vertsOut") )
    {
        __debugbreak();
    }
#endif
    vertIndex = 0;
    while ( vertIndex < vertCount )
    {
        const DObjSkelMat *m0 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[0]);
        const DObjSkelMat *m1 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[1]);
        const float w1 = (float)vertexBlend[2] * (1.0f / 65536.0f);
        const float w0 = 1.0f - w1;
#if defined(__aarch64__) && !defined(_MSC_VER)
        const float32x4_t p0 = R_TransformSkelMatVec(vertsIn->xyz, m0);
        const float32x4_t p1 = R_TransformSkelMatVec(vertsIn->xyz, m1);
        const float32x4_t pos = vsetq_lane_f32(vertsIn->binormalSign, vfmaq_n_f32(vmulq_n_f32(p0, w0), p1, w1), 3);
        vst1q_f32(vertsOut->xyz, pos);
        MatrixTransformBasisOnlyInline(vertsIn->normal, vertsIn->tangent, m0, vertsOut);
#else
        float offset[3];
        MatrixTransformVertexAndBasisInline(vertsIn->xyz, vertsIn->binormalSign, vertsIn->normal, vertsIn->tangent, m0, vertsOut);
        R_TransformSkelMatFast(vertsIn->xyz, m1, offset);
        vertsOut->xyz[0] = w0 * vertsOut->xyz[0] + w1 * offset[0];
        vertsOut->xyz[1] = w0 * vertsOut->xyz[1] + w1 * offset[1];
        vertsOut->xyz[2] = w0 * vertsOut->xyz[2] + w1 * offset[2];
#endif
        vertsOut->color.packed = vertsIn->color.packed;
        vertsOut->texCoord.packed = vertsIn->texCoord.packed;
        ++vertIndex;
        ++vertsIn;
        vertexBlend += 3;
        ++vertsOut;
    }
}

void __cdecl R_SkinXSurfaceWeight2(
                const GfxPackedVertex * __restrict__ vertsIn,
                const unsigned __int16 * __restrict__ vertexBlend,
                int vertCount,
                const DObjSkelMat * __restrict__ boneMatrix,
                GfxPackedVertex * __restrict__ vertsOut)
{
    int vertIndex;

#ifndef NDEBUG
    if ( !vertsOut
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 1152, 0, "%s", "vertsOut") )
    {
        __debugbreak();
    }
#endif
    vertIndex = 0;
    while ( vertIndex < vertCount )
    {
        const DObjSkelMat *m0 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[0]);
        const DObjSkelMat *m1 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[1]);
        const DObjSkelMat *m2 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[3]);
        const float w1 = (float)vertexBlend[2] * (1.0f / 65536.0f);
        const float w2 = (float)vertexBlend[4] * (1.0f / 65536.0f);
        const float w0 = 1.0f - (w1 + w2);
#if defined(__aarch64__) && !defined(_MSC_VER)
        const float32x4_t p0 = R_TransformSkelMatVec(vertsIn->xyz, m0);
        const float32x4_t p1 = R_TransformSkelMatVec(vertsIn->xyz, m1);
        const float32x4_t p2 = R_TransformSkelMatVec(vertsIn->xyz, m2);
        const float32x4_t sum = vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(p0, w0), p1, w1), p2, w2);
        vst1q_f32(vertsOut->xyz, vsetq_lane_f32(vertsIn->binormalSign, sum, 3));
        MatrixTransformBasisOnlyInline(vertsIn->normal, vertsIn->tangent, m0, vertsOut);
#else
        float totalOffset[3], offset[3];
        MatrixTransformVertexAndBasisInline(vertsIn->xyz, vertsIn->binormalSign, vertsIn->normal, vertsIn->tangent, m0, vertsOut);
        R_TransformSkelMatFast(vertsIn->xyz, m1, totalOffset);
        totalOffset[0] *= w1; totalOffset[1] *= w1; totalOffset[2] *= w1;
        R_TransformSkelMatFast(vertsIn->xyz, m2, offset);
        totalOffset[0] += w2 * offset[0]; totalOffset[1] += w2 * offset[1]; totalOffset[2] += w2 * offset[2];
        vertsOut->xyz[0] = w0 * vertsOut->xyz[0] + totalOffset[0];
        vertsOut->xyz[1] = w0 * vertsOut->xyz[1] + totalOffset[1];
        vertsOut->xyz[2] = w0 * vertsOut->xyz[2] + totalOffset[2];
#endif
        vertsOut->color.packed = vertsIn->color.packed;
        vertsOut->texCoord.packed = vertsIn->texCoord.packed;
        ++vertIndex;
        ++vertsIn;
        vertexBlend += 5;
        ++vertsOut;
    }
}

void __cdecl R_SkinXSurfaceWeight3(
                const GfxPackedVertex * __restrict__ vertsIn,
                const unsigned __int16 * __restrict__ vertexBlend,
                int vertCount,
                const DObjSkelMat * __restrict__ boneMatrix,
                GfxPackedVertex * __restrict__ vertsOut)
{
    int vertIndex;

#ifndef NDEBUG
    if ( !vertsOut
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 1220, 0, "%s", "vertsOut") )
    {
        __debugbreak();
    }
#endif
    vertIndex = 0;
    while ( vertIndex < vertCount )
    {
        const DObjSkelMat *m0 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[0]);
        const DObjSkelMat *m1 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[1]);
        const DObjSkelMat *m2 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[3]);
        const DObjSkelMat *m3 = (const DObjSkelMat *)((const char *)boneMatrix + vertexBlend[5]);
        const float w1 = (float)vertexBlend[2] * (1.0f / 65536.0f);
        const float w2 = (float)vertexBlend[4] * (1.0f / 65536.0f);
        const float w3 = (float)vertexBlend[6] * (1.0f / 65536.0f);
        const float w0 = 1.0f - (w1 + w2 + w3);
#if defined(__aarch64__) && !defined(_MSC_VER)
        const float32x4_t p0 = R_TransformSkelMatVec(vertsIn->xyz, m0);
        const float32x4_t p1 = R_TransformSkelMatVec(vertsIn->xyz, m1);
        const float32x4_t p2 = R_TransformSkelMatVec(vertsIn->xyz, m2);
        const float32x4_t p3 = R_TransformSkelMatVec(vertsIn->xyz, m3);
        const float32x4_t sum = vfmaq_n_f32(vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(p0, w0), p1, w1), p2, w2), p3, w3);
        vst1q_f32(vertsOut->xyz, vsetq_lane_f32(vertsIn->binormalSign, sum, 3));
        MatrixTransformBasisOnlyInline(vertsIn->normal, vertsIn->tangent, m0, vertsOut);
#else
        float totalOffset[3], offset[3];
        MatrixTransformVertexAndBasisInline(vertsIn->xyz, vertsIn->binormalSign, vertsIn->normal, vertsIn->tangent, m0, vertsOut);
        R_TransformSkelMatFast(vertsIn->xyz, m1, totalOffset);
        totalOffset[0] *= w1; totalOffset[1] *= w1; totalOffset[2] *= w1;
        R_TransformSkelMatFast(vertsIn->xyz, m2, offset);
        totalOffset[0] += w2 * offset[0]; totalOffset[1] += w2 * offset[1]; totalOffset[2] += w2 * offset[2];
        R_TransformSkelMatFast(vertsIn->xyz, m3, offset);
        totalOffset[0] += w3 * offset[0]; totalOffset[1] += w3 * offset[1]; totalOffset[2] += w3 * offset[2];
        vertsOut->xyz[0] = w0 * vertsOut->xyz[0] + totalOffset[0];
        vertsOut->xyz[1] = w0 * vertsOut->xyz[1] + totalOffset[1];
        vertsOut->xyz[2] = w0 * vertsOut->xyz[2] + totalOffset[2];
#endif
        vertsOut->color.packed = vertsIn->color.packed;
        vertsOut->texCoord.packed = vertsIn->texCoord.packed;
        ++vertIndex;
        ++vertsIn;
        vertexBlend += 7;
        ++vertsOut;
    }
}

void __cdecl R_SkinXSurfaceRigid(
                const XSurface *surf,
                int totalVertCount,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertex *vertices)
{
    unsigned int i; // [esp+14h] [ebp-1Ch]
    int vertCount; // [esp+18h] [ebp-18h]
    int vertIndex; // [esp+1Ch] [ebp-14h]
    GfxPackedVertex *vertex; // [esp+20h] [ebp-10h]
    const XRigidVertList *vertList; // [esp+24h] [ebp-Ch]
    GfxPackedVertex *v; // [esp+28h] [ebp-8h]
    const DObjSkelMat *bone; // [esp+2Ch] [ebp-4h]

    if ( !vertices
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 3906, 0, "%s", "vertices") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)vertices & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    3907,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( vertices ) & 15)") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)boneMatrix & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    3908,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( boneMatrix ) & 15)") )
    {
        __debugbreak();
    }
    v = surf->verts0;
    vertex = vertices;
    for ( i = 0; i < surf->vertListCount; ++i )
    {
        vertList = &surf->vertList[i];
        vertCount = vertList->vertCount;
        bone = (const DObjSkelMat *)((const char *)boneMatrix + vertList->boneOffset);
#if defined(__aarch64__) && !defined(_MSC_VER)
        const float32x4_t r0 = vld1q_f32(bone->axis[0]);
        const float32x4_t r1 = vld1q_f32(bone->axis[1]);
        const float32x4_t r2 = vld1q_f32(bone->axis[2]);
        const float32x4_t r3 = vld1q_f32(bone->origin);
        for ( vertIndex = 0; vertIndex < vertCount; ++vertIndex, ++v, ++vertex )
        {
            const float32x4_t pos = vsetq_lane_f32(
                v->binormalSign,
                vfmaq_n_f32(vfmaq_n_f32(vfmaq_n_f32(r3, r0, v->xyz[0]), r1, v->xyz[1]), r2, v->xyz[2]),
                3);
            vst1q_f32(vertex->xyz, pos);
            MatrixTransformBasisWithRows(v->normal, v->tangent, r0, r1, r2, vertex);
            vertex->color.packed = v->color.packed;
            vertex->texCoord.packed = v->texCoord.packed;
        }
#else
        for ( vertIndex = 0; vertIndex < vertCount; ++vertIndex )
        {
            MatrixTransformVertexAndBasisInline(v->xyz, v->binormalSign, v->normal, v->tangent, bone, vertex);
            vertex->color.packed = v->color.packed;
            vertex->texCoord.packed = v->texCoord.packed;
            ++v;
            ++vertex;
        }
#endif
    }
    if ( vertex - vertices != totalVertCount
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    3937,
                    0,
                    "%s",
                    "vertex - vertices == totalVertCount") )
    {
        __debugbreak();
    }
}

void __cdecl R_SkinXSurfaceSkinnedSse(
                const XSurface *xsurf,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertexNormal *skinVertNormalIn,
                GfxPackedVertexNormal *skinVertNormalOut,
                GfxPackedVertex *skinVerticesOut)
{
#ifdef KISAK_SSE_SKINNING
    int savedregs; // [esp+0h] [ebp+0h] BYREF

    if ( skinVertNormalOut )
    {
        if ( skinVertNormalIn )
        {
            if ( (xsurf->flags & 0x80) != 0 )
                R_SkinXSurfaceWeightSseInOut(
                    xsurf->verts0,
                    &xsurf->vertInfo,
                    boneMatrix,
                    skinVertNormalIn,
                    skinVertNormalOut,
                    skinVerticesOut);
            else
                R_SkinXSurfaceRigidSseInOut(
                    xsurf,
                    xsurf->vertCount,
                    boneMatrix,
                    (__m64 *)skinVertNormalIn,
                    (__m64 *)skinVertNormalOut,
                    skinVerticesOut);
        }
        else if ( (xsurf->flags & 0x80) != 0 )
        {
            R_SkinXSurfaceWeightSseOut(xsurf->verts0, &xsurf->vertInfo, boneMatrix, skinVertNormalOut, skinVerticesOut);
        }
        else
        {
            R_SkinXSurfaceRigidSseOut(
                xsurf,
                xsurf->vertCount,
                boneMatrix,
                (__m64 *)skinVertNormalOut,
                skinVerticesOut);
        }
    }
    else
    {
        if ( skinVertNormalIn
            && !Assert_MyHandler(
                        "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                        4216,
                        0,
                        "%s",
                        "!skinVertNormalIn") )
        {
            __debugbreak();
        }
        if ( (xsurf->flags & 0x80) != 0 )
            R_SkinXSurfaceWeightSse(xsurf->verts0, &xsurf->vertInfo, boneMatrix, skinVerticesOut);
        else
            R_SkinXSurfaceRigidSse(xsurf, xsurf->vertCount, boneMatrix, skinVerticesOut);
    }
#endif
}

void __cdecl R_SkinXSurfaceWeightSse(
                const GfxPackedVertex *inVerts,
                const XSurfaceVertexInfo *vertexInfo,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertex *outVerts)
{
#ifdef KISAK_SSE_SKINNING
    const unsigned __int16 *vertsBlend; // [esp+0h] [ebp-8h]
    int vertIndex; // [esp+4h] [ebp-4h] BYREF
    int savedregs; // [esp+8h] [ebp+0h] BYREF

    vertIndex = 0;
    vertsBlend = vertexInfo->vertsBlend;
    if ( vertexInfo->vertCount[0] )
    {
        R_SkinXSurfaceWeightSseBlock_1_Sse_SkinVertex_0_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[0],
            boneMatrix,
            outVerts,
            &vertIndex);
        vertsBlend += vertexInfo->vertCount[0];
    }
    if ( vertexInfo->vertCount[1] )
    {
        R_SkinXSurfaceWeightSseBlock_3_Sse_SkinVertex_1_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[1],
            boneMatrix,
            outVerts,
            &vertIndex);
        vertsBlend += 3 * vertexInfo->vertCount[1];
    }
    if ( vertexInfo->vertCount[2] )
    {
        R_SkinXSurfaceWeightSseBlock_5_Sse_SkinVertex_2_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[2],
            boneMatrix,
            outVerts,
            &vertIndex);
        vertsBlend += 5 * vertexInfo->vertCount[2];
    }
    if ( vertexInfo->vertCount[3] )
        R_SkinXSurfaceWeightSseBlock_7_Sse_SkinVertex_3_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[3],
            boneMatrix,
            outVerts,
            &vertIndex);
#endif
}

void __cdecl R_SkinXSurfaceWeightSseOut(
                const GfxPackedVertex *inVerts,
                const XSurfaceVertexInfo *vertexInfo,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertexNormal *outVertNormals,
                GfxPackedVertex *outVerts)
{
#ifdef KISAK_SSE_SKINNING
    const unsigned __int16 *vertsBlend; // [esp+0h] [ebp-8h]
    int vertIndex; // [esp+4h] [ebp-4h] BYREF
    int savedregs; // [esp+8h] [ebp+0h] BYREF

    vertIndex = 0;
    vertsBlend = vertexInfo->vertsBlend;
    if ( vertexInfo->vertCount[0] )
    {
        R_SkinXSurfaceWeightSseBlockOut_1_Sse_SkinVertex_0_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[0],
            boneMatrix,
            outVertNormals,
            outVerts,
            &vertIndex);
        vertsBlend += vertexInfo->vertCount[0];
    }
    if ( vertexInfo->vertCount[1] )
    {
        R_SkinXSurfaceWeightSseBlockOut_3_Sse_SkinVertex_1_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[1],
            boneMatrix,
            outVertNormals,
            outVerts,
            &vertIndex);
        vertsBlend += 3 * vertexInfo->vertCount[1];
    }
    if ( vertexInfo->vertCount[2] )
    {
        R_SkinXSurfaceWeightSseBlockOut_5_Sse_SkinVertex_2_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[2],
            boneMatrix,
            outVertNormals,
            outVerts,
            &vertIndex);
        vertsBlend += 5 * vertexInfo->vertCount[2];
    }
    if ( vertexInfo->vertCount[3] )
        R_SkinXSurfaceWeightSseBlockOut_7_Sse_SkinVertex_3_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[3],
            boneMatrix,
            outVertNormals,
            outVerts,
            &vertIndex);
#endif
}

void __cdecl R_SkinXSurfaceWeightSseInOut(
                const GfxPackedVertex *inVerts,
                const XSurfaceVertexInfo *vertexInfo,
                const DObjSkelMat *boneMatrix,
                const GfxPackedVertexNormal *inVertNormals,
                GfxPackedVertexNormal *outVertNormals,
                GfxPackedVertex *outVerts)
{
#ifdef KISAK_SSE_SKINNING
    const unsigned __int16 *vertsBlend; // [esp+0h] [ebp-8h]
    int vertIndex; // [esp+4h] [ebp-4h] BYREF
    int savedregs; // [esp+8h] [ebp+0h] BYREF

    vertIndex = 0;
    vertsBlend = vertexInfo->vertsBlend;
    if ( vertexInfo->vertCount[0] )
    {
        R_SkinXSurfaceWeightSseBlockInOut_1_Sse_SkinVertexSimple_0_(
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[0],
            boneMatrix,
            inVertNormals,
            outVertNormals,
            outVerts,
            &vertIndex);
        vertsBlend += vertexInfo->vertCount[0];
    }
    if ( vertexInfo->vertCount[1] )
    {
        R_SkinXSurfaceWeightSseBlockInOut_3_Sse_SkinVertexSimple_1_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[1],
            boneMatrix,
            inVertNormals,
            outVertNormals,
            outVerts,
            &vertIndex);
        vertsBlend += 3 * vertexInfo->vertCount[1];
    }
    if ( vertexInfo->vertCount[2] )
    {
        R_SkinXSurfaceWeightSseBlockInOut_5_Sse_SkinVertexSimple_2_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[2],
            boneMatrix,
            inVertNormals,
            outVertNormals,
            outVerts,
            &vertIndex);
        vertsBlend += 5 * vertexInfo->vertCount[2];
    }
    if ( vertexInfo->vertCount[3] )
        R_SkinXSurfaceWeightSseBlockInOut_7_Sse_SkinVertexSimple_3_(
            (const unsigned __int16 *)&savedregs,
            inVerts,
            vertsBlend,
            vertexInfo->vertCount[3],
            boneMatrix,
            inVertNormals,
            outVertNormals,
            outVerts,
            &vertIndex);
#endif
}

void    R_SkinXSurfaceRigidSse(
                const XSurface *surf,
                int totalVertCount,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertex *dstVerts)
{
#ifdef KISAK_SSE_SKINNING
    __m128 v5; // [esp+D4h] [ebp-63Ch]
    __m128 v6; // [esp+1C4h] [ebp-54Ch]
    __m128 v7; // [esp+214h] [ebp-4FCh]
    __m128 v8; // [esp+234h] [ebp-4DCh]
    __m128 v9; // [esp+244h] [ebp-4CCh]
    __m128 v10; // [esp+344h] [ebp-3CCh]
    __m128 v11; // [esp+434h] [ebp-2DCh]
    __m128 v12; // [esp+484h] [ebp-28Ch]
    __m128 v13; // [esp+4A4h] [ebp-26Ch]
    __m128 v14; // [esp+4F4h] [ebp-21Ch]
    __m128 v15; // [esp+564h] [ebp-1ACh]
    __m64 v16; // [esp+66Ch] [ebp-A4h]
    int i; // [esp+6A0h] [ebp-70h]
    __m128 v18; // [esp+6A4h] [ebp-6Ch]
    __m128 matrix_4; // [esp+6B4h] [ebp-5Ch]
    __m128 matrix_20; // [esp+6C4h] [ebp-4Ch]
    __m128 matrix_36; // [esp+6D4h] [ebp-3Ch]
    __m128 *matrix_56; // [esp+6E8h] [ebp-28h]
    int matrix_60; // [esp+6ECh] [ebp-24h]
    XRigidVertList *v24; // [esp+6F0h] [ebp-20h]
    const __m128 *matrixAddress; // [esp+6F4h] [ebp-1Ch]
    __m64 *vertCount; // [esp+6F8h] [ebp-18h]
    __m128 *vertList; // [esp+6FCh] [ebp-14h]
    GfxPackedVertex *vertex; // [esp+704h] [ebp-Ch] BYREF
    const GfxPackedVertex *v; // [esp+708h] [ebp-8h]
    const GfxPackedVertex *retaddr; // [esp+710h] [ebp+0h]

    vertex = a1;
    v = retaddr;
    if ( !dstVerts
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 3972, 0, "%s", "dstVerts") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)dstVerts & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    3973,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( dstVerts ) & 15)") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)boneMatrix & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    3974,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( boneMatrix ) & 15)") )
    {
        __debugbreak();
    }
    vertList = (__m128 *)surf->verts0;
    vertCount = (__m64 *)dstVerts;
    for ( matrixAddress = 0;
                (unsigned int)matrixAddress < surf->vertListCount;
                matrixAddress = (const __m128 *)((char *)matrixAddress + 1) )
    {
        v24 = &surf->vertList[(unsigned int)matrixAddress];
        matrix_60 = v24->vertCount;
        matrix_56 = (__m128 *)((char *)boneMatrix + v24->boneOffset);
        v18 = *matrix_56;
        matrix_4 = matrix_56[1];
        matrix_20 = matrix_56[2];
        matrix_36 = matrix_56[3];
        for ( i = 0; i < matrix_60; ++i )
        {
            _mm_prefetch((const char *)&vertList[8], 0);
            v16 = (__m64)vertList[1].m128_u64[0];
            v15 = _mm_add_ps(
                            _mm_add_ps(
                                _mm_mul_ps(v18, _mm_shuffle_ps(*vertList, *vertList, 0)),
                                _mm_mul_ps(matrix_4, _mm_shuffle_ps(*vertList, *vertList, 85))),
                            _mm_add_ps(_mm_mul_ps(matrix_20, _mm_shuffle_ps(*vertList, *vertList, 170)), matrix_36));
            v14 = _mm_shuffle_ps(v15, _mm_unpackhi_ps(v15, *vertList), 196);
            _mm_cvtpu16_ps((int)&vertex);
            v12 = _mm_div_ps(_mm_sub_ps(v14, sse_encodeShift), sse_encodeScale);
            v11 = _mm_mul_ps(v12, _mm_shuffle_ps(v12, v12, 255));
            v10 = _mm_add_ps(
                            _mm_add_ps(
                                _mm_mul_ps(v18, _mm_shuffle_ps(v11, v11, 0)),
                                _mm_mul_ps(matrix_4, _mm_shuffle_ps(v11, v11, 85))),
                            _mm_mul_ps(matrix_20, _mm_shuffle_ps(v11, v11, 170)));
            v13 = _mm_add_ps(
                            _mm_mul_ps(_mm_shuffle_ps(v10, _mm_unpackhi_ps(v10, matrix_36), 196), sse_encodeScale),
                            sse_encodeShift);
            _mm_cvtpu16_ps((int)&vertex);
            v9 = _mm_movehl_ps(v13, v13);
            v7 = _mm_div_ps(_mm_sub_ps(v9, sse_encodeShift), sse_encodeScale);
            v6 = _mm_mul_ps(v7, _mm_shuffle_ps(v7, v7, 255));
            v5 = _mm_add_ps(
                         _mm_add_ps(_mm_mul_ps(v18, _mm_shuffle_ps(v6, v6, 0)), _mm_mul_ps(matrix_4, _mm_shuffle_ps(v6, v6, 85))),
                         _mm_mul_ps(matrix_20, _mm_shuffle_ps(v6, v6, 170)));
            v8 = _mm_add_ps(
                         _mm_mul_ps(_mm_shuffle_ps(v5, _mm_unpackhi_ps(v5, matrix_36), 196), sse_encodeScale),
                         sse_encodeShift);
            _mm_stream_ps((float *)vertCount, v14);
            _mm_stream_pi(vertCount + 2, v16);
            _mm_stream_pi(
                vertCount + 3,
                _m_packuswb(
                    _m_packuswb(_mm_cvt_ps2pi(v13), _mm_cvt_ps2pi(v9)),
                    _m_packuswb(_mm_cvt_ps2pi(v8), _mm_cvt_ps2pi(_mm_movehl_ps(v8, v8)))));
            vertList += 2;
            vertCount += 4;
        }
    }
    if ( ((char *)vertCount - (char *)dstVerts) >> 5 != totalVertCount
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4011,
                    0,
                    "%s",
                    "vertex - dstVerts == totalVertCount") )
    {
        __debugbreak();
    }
#endif
}

#ifdef KISAK_SSE_SKINNING
__m128 * _mm_cvtpu16_ps@<eax>(int a1@<ebp>)
{
    __m64 aa; // [esp+50h] [ebp-10h] BYREF
    void *v4; // [esp+58h] [ebp-8h]
    void *retaddr; // [esp+60h] [ebp+0h]

    aa.m64_i32[1] = a1;
    v4 = retaddr;
    return (__m128 *)((unsigned int)&aa.m64_u32[1] ^ __security_cookie);
}
#endif

void    R_SkinXSurfaceRigidSseOut(
                const XSurface *surf,
                int totalVertCount,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertexNormal *dstVertNormals,
                GfxPackedVertex *dstVerts)
{
#ifdef KISAK_SSE_SKINNING
    __m64 v6; // [esp-Ch] [ebp-71Ch]
    __m128 v7; // [esp+D4h] [ebp-63Ch]
    __m128 v8; // [esp+1C4h] [ebp-54Ch]
    __m128 v9; // [esp+214h] [ebp-4FCh]
    __m128 v10; // [esp+234h] [ebp-4DCh]
    __m128 v11; // [esp+244h] [ebp-4CCh]
    __m128 v12; // [esp+344h] [ebp-3CCh]
    __m128 v13; // [esp+434h] [ebp-2DCh]
    __m128 v14; // [esp+484h] [ebp-28Ch]
    __m128 v15; // [esp+4A4h] [ebp-26Ch]
    __m128 v16; // [esp+4F4h] [ebp-21Ch]
    __m128 v17; // [esp+564h] [ebp-1ACh]
    __m64 v18; // [esp+66Ch] [ebp-A4h]
    int v19; // [esp+6A0h] [ebp-70h]
    __m128 v20; // [esp+6A4h] [ebp-6Ch]
    __m128 matrix_4; // [esp+6B4h] [ebp-5Ch]
    __m128 matrix_20; // [esp+6C4h] [ebp-4Ch]
    __m128 matrix_36; // [esp+6D4h] [ebp-3Ch]
    __m128 *matrix_52; // [esp+6E4h] [ebp-2Ch]
    int matrix_56; // [esp+6E8h] [ebp-28h]
    XRigidVertList *matrix_60; // [esp+6ECh] [ebp-24h]
    const __m128 *matrixAddress; // [esp+6F0h] [ebp-20h]
    __m64 *vertCount; // [esp+6F4h] [ebp-1Ch]
    __m64 *vertList; // [esp+6F8h] [ebp-18h]
    __m128 *i; // [esp+6FCh] [ebp-14h]
    GfxPackedVertex *vertex; // [esp+704h] [ebp-Ch] BYREF
    const GfxPackedVertex *v; // [esp+708h] [ebp-8h]
    const GfxPackedVertex *retaddr; // [esp+710h] [ebp+0h]

    vertex = a1;
    v = retaddr;
    if ( !dstVerts
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 4044, 0, "%s", "dstVerts") )
    {
        __debugbreak();
    }
    if ( !dstVertNormals
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4045,
                    0,
                    "%s",
                    "dstVertNormals") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)dstVerts & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4046,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( dstVerts ) & 15)") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)dstVertNormals & 7) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4047,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( dstVertNormals ) & 7)") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)boneMatrix & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4048,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( boneMatrix ) & 15)") )
    {
        __debugbreak();
    }
    i = (__m128 *)surf->verts0;
    vertList = (__m64 *)dstVerts;
    vertCount = dstVertNormals;
    for ( matrixAddress = 0;
                (unsigned int)matrixAddress < surf->vertListCount;
                matrixAddress = (const __m128 *)((char *)matrixAddress + 1) )
    {
        matrix_60 = &surf->vertList[(unsigned int)matrixAddress];
        matrix_56 = matrix_60->vertCount;
        matrix_52 = (__m128 *)((char *)boneMatrix + matrix_60->boneOffset);
        v20 = *matrix_52;
        matrix_4 = matrix_52[1];
        matrix_20 = matrix_52[2];
        matrix_36 = matrix_52[3];
        v19 = 0;
        while ( v19 < matrix_56 )
        {
            _mm_prefetch((const char *)&i[8], 0);
            v18 = (__m64)i[1].m128_u64[0];
            v17 = _mm_add_ps(
                            _mm_add_ps(_mm_mul_ps(v20, _mm_shuffle_ps(*i, *i, 0)), _mm_mul_ps(matrix_4, _mm_shuffle_ps(*i, *i, 85))),
                            _mm_add_ps(_mm_mul_ps(matrix_20, _mm_shuffle_ps(*i, *i, 170)), matrix_36));
            v16 = _mm_shuffle_ps(v17, _mm_unpackhi_ps(v17, *i), 196);
            _mm_cvtpu16_ps((int)&vertex);
            v14 = _mm_div_ps(_mm_sub_ps(v16, sse_encodeShift), sse_encodeScale);
            v13 = _mm_mul_ps(v14, _mm_shuffle_ps(v14, v14, 255));
            v12 = _mm_add_ps(
                            _mm_add_ps(
                                _mm_mul_ps(v20, _mm_shuffle_ps(v13, v13, 0)),
                                _mm_mul_ps(matrix_4, _mm_shuffle_ps(v13, v13, 85))),
                            _mm_mul_ps(matrix_20, _mm_shuffle_ps(v13, v13, 170)));
            v15 = _mm_add_ps(
                            _mm_mul_ps(_mm_shuffle_ps(v12, _mm_unpackhi_ps(v12, matrix_36), 196), sse_encodeScale),
                            sse_encodeShift);
            _mm_cvtpu16_ps((int)&vertex);
            v11 = _mm_movehl_ps(v15, v15);
            v9 = _mm_div_ps(_mm_sub_ps(v11, sse_encodeShift), sse_encodeScale);
            v8 = _mm_mul_ps(v9, _mm_shuffle_ps(v9, v9, 255));
            v7 = _mm_add_ps(
                         _mm_add_ps(_mm_mul_ps(v20, _mm_shuffle_ps(v8, v8, 0)), _mm_mul_ps(matrix_4, _mm_shuffle_ps(v8, v8, 85))),
                         _mm_mul_ps(matrix_20, _mm_shuffle_ps(v8, v8, 170)));
            v10 = _mm_add_ps(
                            _mm_mul_ps(_mm_shuffle_ps(v7, _mm_unpackhi_ps(v7, matrix_36), 196), sse_encodeScale),
                            sse_encodeShift);
            v6 = _m_packuswb(
                         _m_packuswb(_mm_cvt_ps2pi(v15), _mm_cvt_ps2pi(v11)),
                         _m_packuswb(_mm_cvt_ps2pi(v10), _mm_cvt_ps2pi(_mm_movehl_ps(v10, v10))));
            _mm_stream_ps((float *)vertList, v16);
            _mm_stream_pi(vertList + 2, v18);
            _mm_stream_pi(vertList + 3, v6);
            _mm_stream_pi(vertCount, v6);
            ++v19;
            i += 2;
            vertList += 4;
            ++vertCount;
        }
    }
    if ( ((char *)vertList - (char *)dstVerts) >> 5 != totalVertCount
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4086,
                    0,
                    "%s",
                    "vertex - dstVerts == totalVertCount") )
    {
        __debugbreak();
    }
    if ( vertCount - dstVertNormals != totalVertCount
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4087,
                    0,
                    "%s",
                    "vertexNormal - dstVertNormals == totalVertCount") )
    {
        __debugbreak();
    }
#endif
}

void __cdecl R_SkinXSurfaceRigidSseInOut(
                const XSurface *surf,
                int totalVertCount,
                const DObjSkelMat *boneMatrix,
                GfxPackedVertexNormal *srcVertNormals,
                GfxPackedVertexNormal *dstVertNormals,
                GfxPackedVertex *dstVerts)
{
#ifdef KISAK_SSE_SKINNING
    __m128 v6; // [esp+64h] [ebp-1BCh]
    __m64 m64_u64; // [esp+164h] [ebp-BCh]
    __m64 v8; // [esp+16Ch] [ebp-B4h]
    int v9; // [esp+1A0h] [ebp-80h]
    __m128 v10; // [esp+1A4h] [ebp-7Ch]
    __m128 matrix_4; // [esp+1B4h] [ebp-6Ch]
    __m128 matrix_20; // [esp+1C4h] [ebp-5Ch]
    __m128 matrix_36; // [esp+1D4h] [ebp-4Ch]
    __m128 *v14; // [esp+1F0h] [ebp-30h]
    int v15; // [esp+1F4h] [ebp-2Ch]
    XRigidVertList *v16; // [esp+1F8h] [ebp-28h]
    const __m128 *matrixAddress; // [esp+1FCh] [ebp-24h]
    __m64 *vertCount; // [esp+200h] [ebp-20h]
    __m64 *vertList; // [esp+204h] [ebp-1Ch]
    __m128 *vertexNormal; // [esp+20Ch] [ebp-14h]

    if ( !dstVerts
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp", 4121, 0, "%s", "dstVerts") )
    {
        __debugbreak();
    }
    if ( !dstVertNormals
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4122,
                    0,
                    "%s",
                    "dstVertNormals") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)dstVerts & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4123,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( dstVerts ) & 15)") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)dstVertNormals & 7) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4124,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( dstVertNormals ) & 7)") )
    {
        __debugbreak();
    }
    if ( ((unsigned __int8)boneMatrix & 0xF) != 0
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4125,
                    0,
                    "%s",
                    "!(reinterpret_cast< unsigned >( boneMatrix ) & 15)") )
    {
        __debugbreak();
    }
    vertexNormal = (__m128 *)surf->verts0;
    vertList = (__m64 *)dstVerts;
    vertCount = dstVertNormals;
    for ( matrixAddress = 0;
                (unsigned int)matrixAddress < surf->vertListCount;
                matrixAddress = (const __m128 *)((char *)matrixAddress + 1) )
    {
        v16 = &surf->vertList[(unsigned int)matrixAddress];
        v15 = v16->vertCount;
        v14 = (__m128 *)((char *)boneMatrix + v16->boneOffset);
        v10 = *v14;
        matrix_4 = v14[1];
        matrix_20 = v14[2];
        matrix_36 = v14[3];
        v9 = 0;
        while ( v9 < v15 )
        {
            _mm_prefetch((const char *)&vertexNormal[8], 0);
            _mm_prefetch((const char *)&srcVertNormals[16], 0);
            v8 = (__m64)vertexNormal[1].m128_u64[0];
            m64_u64 = (__m64)srcVertNormals->m64_u64;
            v6 = _mm_add_ps(
                         _mm_add_ps(
                             _mm_mul_ps(v10, _mm_shuffle_ps(*vertexNormal, *vertexNormal, 0)),
                             _mm_mul_ps(matrix_4, _mm_shuffle_ps(*vertexNormal, *vertexNormal, 85))),
                         _mm_add_ps(_mm_mul_ps(matrix_20, _mm_shuffle_ps(*vertexNormal, *vertexNormal, 170)), matrix_36));
            _mm_stream_ps((float *)vertList, _mm_shuffle_ps(v6, _mm_unpackhi_ps(v6, *vertexNormal), 196));
            _mm_stream_pi(vertList + 2, v8);
            _mm_stream_pi(vertList + 3, m64_u64);
            _mm_stream_pi(vertCount, m64_u64);
            ++v9;
            vertexNormal += 2;
            ++srcVertNormals;
            vertList += 4;
            ++vertCount;
        }
    }
    if ( ((char *)vertList - (char *)dstVerts) >> 5 != totalVertCount
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4165,
                    0,
                    "%s",
                    "vertex - dstVerts == totalVertCount") )
    {
        __debugbreak();
    }
    if ( vertCount - dstVertNormals != totalVertCount
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_skin.cpp",
                    4166,
                    0,
                    "%s",
                    "vertexNormal - dstVertNormals == totalVertCount") )
    {
        __debugbreak();
    }
#endif
}

void R_SkinXModelCmd(SkinXModelCmd *data)
{
    GfxPackedVertexNormal *normalOut; // [esp-28D0h] [ebp-28DCh]
    GfxPackedVertexNormal *normalIn; // [esp-28CCh] [ebp-28D8h]
    GfxPackedVertex *skinVerticesOut; // [esp-28C8h] [ebp-28D4h]
    const XSurface *xsurf; // [esp-28C4h] [ebp-28D0h]
    DObjSkelMat alignas(16) boneSkelMats[DOBJ_MAX_PARTS]; // [esp-28C0h] [ebp-28CCh] BYREF
    int j; // [esp-30h] [ebp-3Ch]
    GfxModelSkinnedSurface *skinnedSurf; // [esp-24h] [ebp-30h]
    unsigned int i; // [esp-20h] [ebp-2Ch]
    int boneIndex; // [esp-1Ch] [ebp-28h]
    GfxModelSkinnedSurface *surfPos; // [esp-18h] [ebp-24h]
    const DObjAnimMat *mat; // [esp-14h] [ebp-20h]
    GfxModelSkinnedSurface *modelSurfs; // [esp-10h] [ebp-1Ch]
    SkinXModelCmd *skinCmd; // [esp-Ch] [ebp-18h]
    bool fastSkin; // [esp-7h] [ebp-13h]
    char v23; // [esp-6h] [ebp-12h]
    bool useSSE_; // [esp-5h] [ebp-11h]
    BOOL useSSE; // [esp-4h] [ebp-10h]

    if (!Sys_QueryD3DDeviceOKEvent())
    {
        return;
    }

    PROF_SCOPED("R_SkinXModelCmd");

    useSSE = sys_SSE->current.enabled && r_sse_skinning->current.enabled;
    useSSE_ = useSSE;
    v23 = 0;
    fastSkin = gfxBuf.fastSkin;
    skinCmd = data;
    modelSurfs = (GfxModelSkinnedSurface *)data->modelSurfs;
    mat = data->mat;

    iassert(skinCmd);
    iassert(skinCmd->surfCount);
        
    surfPos = modelSurfs;
    boneIndex = -1;
    for (i = 0; i < skinCmd->surfCount; ++i)
    {
        skinnedSurf = surfPos;
        if (surfPos->skinnedCachedOffset == -3)
        {
            surfPos = (GfxModelSkinnedSurface *)((char *)surfPos + 4);
            continue;
        }

        if (boneIndex != skinnedSurf->info.boneIndex)
        {
            boneIndex = skinnedSurf->info.boneIndex;
            const int totalBones = boneIndex + skinnedSurf->info.boneCount;
            const DObjAnimMat *baseMats = &skinnedSurf->info.baseMat[-boneIndex];
            for (j = boneIndex; j < totalBones; ++j)
            {
                if ((skinCmd->surfacePartBits[j >> 5] & (0x80000000 >> (j & 0x1F))) == 0)
                    continue;

                //if (v23)
                //{
                //    v23 = 0;
                //    _m_empty();
                //}

                DObjSkelMat mat0, mat1;

                ConvertQuatToInverseSkelMat(&baseMats[j], &mat0);
                ConvertQuatToSkelMat(&mat[j], &mat1);

                mat1.origin[0] = mat1.origin[0] - skinCmd->viewoffset[0];
                mat1.origin[1] = mat1.origin[1] - skinCmd->viewoffset[1];
                mat1.origin[2] = mat1.origin[2] - skinCmd->viewoffset[2];
                R_MultiplySkelMat(&mat0, &mat1, &boneSkelMats[j]);

                boneSkelMats[j].axis[0][3] = 0.0f;
                boneSkelMats[j].axis[1][3] = 0.0f;
                boneSkelMats[j].axis[2][3] = 0.0f;
                boneSkelMats[j].origin[3] = 1.0f;
            }
        }

        if (skinnedSurf->skinnedCachedOffset == -2)
        {
            surfPos = (GfxModelSkinnedSurface *)((char *)surfPos + sizeof(GfxModelRigidSurface))   /* nx-port: was 56 */;
            continue;
        }

        surfPos = skinnedSurf + 1;
        xsurf = skinnedSurf->xsurf;
        iassert(xsurf);

        if (skinnedSurf->skinnedCachedOffset < 0)
        {
            iassert(((reinterpret_cast<uint>(skinnedSurf->skinnedVert) & 15) == 0));
            skinVerticesOut = skinnedSurf->skinnedVert;
        }
        else
        {
            iassert(gfxBuf.skinnedCacheLockAddr);
            iassert((reinterpret_cast<uint>(gfxBuf.skinnedCacheLockAddr) & 15) == 0);
            iassert((skinnedSurf->skinnedCachedOffset & 15) == 0);

            skinVerticesOut = (GfxPackedVertex *)&gfxBuf.skinnedCacheLockAddr[skinnedSurf->skinnedCachedOffset];
        }

        if (useSSE_)
        {
            if (!v23)
            {
                v23 = 1;
                _m_empty();
            }
            normalIn = 0;
            normalOut = 0;
            if (fastSkin)
            {
                if (skinnedSurf->skinnedCachedOffset >= 0)
                    normalOut = &gfxBuf.skinnedCacheNormalsAddr[skinnedSurf->skinnedCachedOffset >> 5];
                if (skinnedSurf->oldSkinnedCachedOffset >= 0)
                    normalIn = &gfxBuf.oldSkinnedCacheNormalsAddr[skinnedSurf->oldSkinnedCachedOffset >> 5];
            }
            R_SkinXSurfaceSkinnedSse(xsurf, &boneSkelMats[boneIndex], normalIn, normalOut, skinVerticesOut);
        }
        else
        {
            R_SkinXSurfaceSkinned(xsurf, &boneSkelMats[boneIndex], skinVerticesOut);
        }
    }

    //if (v23)
    //    _m_empty();
}

void __cdecl R_MultiplySkelMat(const DObjSkelMat * KISAK_RESTRICT mat0, const DObjSkelMat * KISAK_RESTRICT mat1, DObjSkelMat * KISAK_RESTRICT out)
{
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t b0 = vld1q_f32(mat1->axis[0]);
    const float32x4_t b1 = vld1q_f32(mat1->axis[1]);
    const float32x4_t b2 = vld1q_f32(mat1->axis[2]);
    const float32x4_t b3 = vld1q_f32(mat1->origin);
    for ( int r = 0; r < 3; ++r )
    {
        const float32x4_t a = vld1q_f32(mat0->axis[r]);
        float32x4_t res = vmulq_laneq_f32(b0, a, 0);
        res = vfmaq_laneq_f32(res, b1, a, 1);
        res = vfmaq_laneq_f32(res, b2, a, 2);
        vst1q_f32(out->axis[r], res);
    }
    {
        const float32x4_t a = vld1q_f32(mat0->origin);
        float32x4_t res = vfmaq_laneq_f32(b3, b0, a, 0);
        res = vfmaq_laneq_f32(res, b1, a, 1);
        res = vfmaq_laneq_f32(res, b2, a, 2);
        vst1q_f32(out->origin, res);
    }
#else
    out->axis[0][0] = (float)((float)(mat0->axis[0][0] * mat1->axis[0][0]) + (float)(mat0->axis[0][1] * mat1->axis[1][0]))
                                    + (float)(mat0->axis[0][2] * mat1->axis[2][0]);
    out->axis[0][1] = (float)((float)(mat0->axis[0][0] * mat1->axis[0][1]) + (float)(mat0->axis[0][1] * mat1->axis[1][1]))
                                    + (float)(mat0->axis[0][2] * mat1->axis[2][1]);
    out->axis[0][2] = (float)((float)(mat0->axis[0][0] * mat1->axis[0][2]) + (float)(mat0->axis[0][1] * mat1->axis[1][2]))
                                    + (float)(mat0->axis[0][2] * mat1->axis[2][2]);
    out->axis[1][0] = (float)((float)(mat0->axis[1][0] * mat1->axis[0][0]) + (float)(mat0->axis[1][1] * mat1->axis[1][0]))
                                    + (float)(mat0->axis[1][2] * mat1->axis[2][0]);
    out->axis[1][1] = (float)((float)(mat0->axis[1][0] * mat1->axis[0][1]) + (float)(mat0->axis[1][1] * mat1->axis[1][1]))
                                    + (float)(mat0->axis[1][2] * mat1->axis[2][1]);
    out->axis[1][2] = (float)((float)(mat0->axis[1][0] * mat1->axis[0][2]) + (float)(mat0->axis[1][1] * mat1->axis[1][2]))
                                    + (float)(mat0->axis[1][2] * mat1->axis[2][2]);
    out->axis[2][0] = (float)((float)(mat0->axis[2][0] * mat1->axis[0][0]) + (float)(mat0->axis[2][1] * mat1->axis[1][0]))
                                    + (float)(mat0->axis[2][2] * mat1->axis[2][0]);
    out->axis[2][1] = (float)((float)(mat0->axis[2][0] * mat1->axis[0][1]) + (float)(mat0->axis[2][1] * mat1->axis[1][1]))
                                    + (float)(mat0->axis[2][2] * mat1->axis[2][1]);
    out->axis[2][2] = (float)((float)(mat0->axis[2][0] * mat1->axis[0][2]) + (float)(mat0->axis[2][1] * mat1->axis[1][2]))
                                    + (float)(mat0->axis[2][2] * mat1->axis[2][2]);
    out->origin[0] = (float)((float)((float)(mat0->origin[0] * mat1->axis[0][0])
                                                                 + (float)(mat0->origin[1] * mat1->axis[1][0]))
                                                 + (float)(mat0->origin[2] * mat1->axis[2][0]))
                                 + mat1->origin[0];
    out->origin[1] = (float)((float)((float)(mat0->origin[0] * mat1->axis[0][1])
                                                                 + (float)(mat0->origin[1] * mat1->axis[1][1]))
                                                 + (float)(mat0->origin[2] * mat1->axis[2][1]))
                                 + mat1->origin[1];
    out->origin[2] = (float)((float)((float)(mat0->origin[0] * mat1->axis[0][2])
                                                                 + (float)(mat0->origin[1] * mat1->axis[1][2]))
                                                 + (float)(mat0->origin[2] * mat1->axis[2][2]))
                                 + mat1->origin[2];
#endif
}

#ifdef KISAK_SSE_SKINNING
__m128 * _mm_cvtpu8_ps@<eax>(int a1@<ebp>)
{
    __m64 aa; // [esp+0h] [ebp-10h] BYREF
    void *v4; // [esp+8h] [ebp-8h]
    void *retaddr; // [esp+10h] [ebp+0h]

    aa.m64_i32[1] = a1;
    v4 = retaddr;
    return _mm_cvtpu16_ps((int)&aa.m64_i32[1]);
}
#endif

