#include "r_model_pose.h"
#if defined(__aarch64__) && !defined(_MSC_VER)
#include <arm_neon.h>
#endif
#ifdef KISAK_NX
extern "C" {
#include <switch/kernel/svc.h>
}
#endif
#include <xanim/xmodel.h>
#include <xanim/dobj_utils.h>
#include "r_dvars.h"
#include <cgame_mp/cg_pose_mp.h>
#include <EffectsCore/fx_marks.h>

float4 g_worldMins = { { -131072.0, -131072.0, -131072.0, 0.0 } }; // KISAKTODO: better spot
float4 g_worldMaxs = { { 131072.0, 131072.0, 131072.0, 0.0 } }; // KISAKTODO: better spot


DObjAnimMat * R_UpdateSceneEntBounds(
                GfxSceneEntity *sceneEnt,
                GfxSceneEntity **pLocalSceneEnt,
                const DObj **pObj,
                int waitForCullState)
{
    // aislop!
    float radiusSqMaxs;
    float radiusSqMins;
    float radiusHi;
    float radiusLo;
    float *maxs;
    float *mins;
    int v_neg[12]; // sign mask temporaries
    float v42, v43, v44, v45, v46, v47; // bone bounds
    XBoneInfo *boneInfo;
    DObjSkelMat boneAxis;
    DObjAnimMat *bone;
    int boneIndex;
    unsigned int animPartBit;
    int boneCount;
    XBoneInfo *boneInfoArray[160];
    float4 minWorld;
    float4 maxWorld;
    DObjAnimMat *boneMatrix;
    int surfaceCount;
    int partBits[5];
    int offscreenCull;
    const DpvsPlane *frustumPlanes;
    int frustumPlaneIdx;
    int frustumPlaneCount;
    DpvsView *dpvsView;
    bool offscreen;
    DObj *obj;
    GfxSceneEntity *localSceneEnt;
    unsigned int state;

    // Bitmask min/max helpers
    // selects a or b per-component based on sign mask
    // min: pick whichever is smaller
    // max: pick whichever is larger
    // implemented via integer bitmask trick: (a & mask) | (b & ~mask)
    // where mask = -1 if condition true, 0 otherwise

    if (InterlockedCompareExchange((volatile LONG *)&sceneEnt->cull, 1, 0))
    {
        *pLocalSceneEnt = 0;
        if (waitForCullState)
        {
            unsigned int spins = 0;
            do
            {
                state = __atomic_load_n(&sceneEnt->cull.state, __ATOMIC_ACQUIRE);
                iassert(state >= CULL_STATE_BOUNDED_PENDING);
                if (state == CULL_STATE_BOUNDED_PENDING)
                {
#ifdef KISAK_NX
                    if (spins < 16u)
                    {
                        ++spins;
                        __asm__ __volatile__("yield" ::: "memory");
                    }
                    else if (spins < 32u)
                    {
                        ++spins;
                        svcSleepThread(YieldType_WithCoreMigration);
                    }
                    else if (spins < 48u)
                    {
                        ++spins;
                        svcSleepThread(YieldType_ToAnyThread);
                    }
                    else
                    {
                        svcSleepThread(50000ll);
                    }
#elif defined(__aarch64__)
                    ++spins;
                    __asm__ __volatile__("yield" ::: "memory");
#endif
                }
            } while (state == CULL_STATE_BOUNDED_PENDING);

            if (state == CULL_STATE_DONE)
            {
                return 0;
            }
            else
            {
                localSceneEnt = sceneEnt;
                *pLocalSceneEnt = sceneEnt;
                obj = localSceneEnt->obj;
                *pObj = obj;
                iassert(obj);
                return I_dmaGetDObjSkel(obj);
            }
        }
        else
        {
            return 0;
        }
    }
    else
    {
        localSceneEnt = sceneEnt;
        *pLocalSceneEnt = sceneEnt;
        iassert(localSceneEnt->obj);
        obj = localSceneEnt->obj;
        *pObj = obj;
        iassert(obj);

        // New in this version: offscreen LOD scaling
        offscreen = false;
        if (r_offscreenCasterLodScale->current.value > 1.0f)
        {
            dpvsView = dpvsGlob.views[scene.dpvs.localClientNum];
            if (localSceneEnt->cull.state >= CULL_STATE_BOUNDED)
            {
                frustumPlaneCount = dpvsView->frustumPlaneCount;
                frustumPlaneIdx = 0;
                frustumPlanes = dpvsView->frustumPlanes;
                offscreenCull = 0;
                while (frustumPlaneIdx < frustumPlaneCount)
                {
                    if (R_DpvsPlaneMaxSignedDistToBox(frustumPlanes, localSceneEnt->cull.mins) <= 0.0f)
                    {
                        offscreenCull = 1;
                        break;
                    }
                    ++frustumPlaneIdx;
                    ++frustumPlanes;
                }
                if (offscreenCull)
                    offscreen = true;
            }
        }

        DObjGetSurfaceData(
            obj,
            localSceneEnt->placement.base.origin,
            localSceneEnt->placement.scale,
            offscreen,
            localSceneEnt->cull.lods);

        if (useFastFile->current.enabled || !DObjBad(obj))
        {
            if (obj->localModels)
                surfaceCount = DObjGetSurfaces(obj, partBits, localSceneEnt->cull.lods);
            else
                surfaceCount = 0;

            if (!surfaceCount)
                goto LABEL_NODRAW;

            // New in this version: recorded DObj path
            if (DObjIsRecorded(obj) && DObjGetRotTransArray(obj))
            {
                boneMatrix = I_dmaGetDObjSkel(obj);
                DObjGetSetBones(obj, partBits);
                DObjSkelSetSkel(obj, partBits);
            }
            else
            {
                boneMatrix = R_DObjCalcPose(localSceneEnt, obj, partBits);
            }

            if (boneMatrix)
            {
                iassert(DObjSkelAreBonesUpToDate(obj, partBits));

                // New in this version: use g_worldMaxs/g_worldMins instead of hardcoded 131072
                minWorld = g_worldMaxs;
                maxWorld = g_worldMins;
#if defined(__aarch64__) && !defined(_MSC_VER)
                float32x4_t vMinWorld = vld1q_f32(minWorld.v);
                float32x4_t vMaxWorld = vld1q_f32(maxWorld.v);
#endif

                DObjGetBoneInfo(obj, boneInfoArray);
                boneCount = DObjNumBones(obj);
                animPartBit = 0x80000000;
                boneIndex = 0;

                while (boneIndex < boneCount)
                {
                    if ((animPartBit & partBits[boneIndex >> 5]) != 0)
                    {
                        bone = &boneMatrix[boneIndex];

                        // New in this version: ConvertQuatToSkelMat instead of manual quat math
                        ConvertQuatToSkelMat(bone, &boneAxis);

                        boneInfo = boneInfoArray[boneIndex];
                        v42 = boneInfo->bounds[0][0];
                        v43 = boneInfo->bounds[0][1];
                        v44 = boneInfo->bounds[0][2];
                        v45 = boneInfo->bounds[1][0];
                        v46 = boneInfo->bounds[1][1];
                        v47 = boneInfo->bounds[1][2];

#if defined(__aarch64__) && !defined(_MSC_VER)
                        // Branchless NEON AABB transform (bit-exact even for degenerate bounds)
                        const float32x4_t ax0 = vld1q_f32(boneAxis.axis[0]);
                        const float32x4_t ax1 = vld1q_f32(boneAxis.axis[1]);
                        const float32x4_t ax2 = vld1q_f32(boneAxis.axis[2]);
                        const float32x4_t org = vld1q_f32(boneAxis.origin);
                        const float32x4_t t0a = vmulq_n_f32(ax0, v42);
                        const float32x4_t t0b = vmulq_n_f32(ax0, v45);
                        const float32x4_t t1a = vmulq_n_f32(ax1, v43);
                        const float32x4_t t1b = vmulq_n_f32(ax1, v46);
                        const float32x4_t t2a = vmulq_n_f32(ax2, v44);
                        const float32x4_t t2b = vmulq_n_f32(ax2, v47);
                        const float32x4_t bMin = vaddq_f32(vaddq_f32(vminq_f32(t0a, t0b), vminq_f32(t1a, t1b)), vaddq_f32(vminq_f32(t2a, t2b), org));
                        const float32x4_t bMax = vaddq_f32(vaddq_f32(vmaxq_f32(t0a, t0b), vmaxq_f32(t1a, t1b)), vaddq_f32(vmaxq_f32(t2a, t2b), org));
                        vMinWorld = vminq_f32(vMinWorld, bMin);
                        vMaxWorld = vmaxq_f32(vMaxWorld, bMax);
#else
                        for (int k = 0; k < 3; ++k)
                        {
                            const float a0 = boneAxis.axis[0][k] * v42, b0 = boneAxis.axis[0][k] * v45;
                            const float a1 = boneAxis.axis[1][k] * v43, b1 = boneAxis.axis[1][k] * v46;
                            const float a2 = boneAxis.axis[2][k] * v44, b2 = boneAxis.axis[2][k] * v47;
                            const float lo = (a0 < b0 ? a0 : b0) + (a1 < b1 ? a1 : b1) + (a2 < b2 ? a2 : b2) + boneAxis.origin[k];
                            const float hi = (a0 > b0 ? a0 : b0) + (a1 > b1 ? a1 : b1) + (a2 > b2 ? a2 : b2) + boneAxis.origin[k];
                            if (lo < minWorld.v[k]) minWorld.v[k] = lo;
                            if (hi > maxWorld.v[k]) maxWorld.v[k] = hi;
                        }
#endif
                    }
                    ++boneIndex;
                    animPartBit = (animPartBit << 31) | (animPartBit >> 1);
                }
#if defined(__aarch64__) && !defined(_MSC_VER)
                vst1q_f32(minWorld.v, vMinWorld);
                vst1q_f32(maxWorld.v, vMaxWorld);
#endif

                mins = localSceneEnt->cull.mins;
                mins[0] = minWorld.v[0];
                mins[1] = minWorld.v[1];
                mins[2] = minWorld.v[2];

                maxs = localSceneEnt->cull.maxs;
                maxs[0] = maxWorld.v[0];
                maxs[1] = maxWorld.v[1];
                maxs[2] = maxWorld.v[2];

                iassert(localSceneEnt->cull.state == CULL_STATE_BOUNDED_PENDING);

                // New in this version: radius validation
                radiusLo = obj->radius - 16.0f;
                if (radiusLo < 0.0f) radiusLo = 0.0f;
                radiusHi = obj->radius + 16.0f;
                radiusSqMins = Vec3DistanceSq(localSceneEnt->placement.base.origin, localSceneEnt->cull.mins);
                radiusSqMaxs = Vec3DistanceSq(localSceneEnt->placement.base.origin, localSceneEnt->cull.maxs);
                float radiusSqActual = radiusSqMins > radiusSqMaxs ? radiusSqMins : radiusSqMaxs;
                if ((radiusLo * radiusLo) > radiusSqActual || radiusSqActual > (radiusHi * radiusHi))
                    localSceneEnt->obj->radius = sqrtf(radiusSqActual);

                __atomic_store_n(&localSceneEnt->cull.state, CULL_STATE_BOUNDED, __ATOMIC_RELEASE);
                return boneMatrix;
            }
            else
            {
            LABEL_NODRAW:
                R_SetNoDraw(sceneEnt);
                return 0;
            }
        }
        else
        {
            R_SetNoDraw(sceneEnt);
            return 0;
        }
    }
}

DObjAnimMat *__cdecl R_DObjCalcPose(const GfxSceneEntity *sceneEnt, DObj *obj, int *partBits)
{
    int i; // [esp+0h] [ebp-1Ch]
    int completePartBits[5]; // [esp+8h] [ebp-14h] BYREF

    if ( !sceneEnt
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_pose.cpp", 49, 0, "%s", "sceneEnt") )
    {
        __debugbreak();
    }
    if ( !obj && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_pose.cpp", 50, 0, "%s", "obj") )
        __debugbreak();
    for ( i = 0; i < 5; ++i )
        completePartBits[i] = partBits[i];
    return CG_DObjCalcPose(sceneEnt->info.pose, obj, completePartBits);
}

void __cdecl R_SetNoDraw(GfxSceneEntity *sceneEnt)
{
    if ( sceneEnt->cull.state != 1
        && !Assert_MyHandler(
                    "C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_pose.cpp",
                    71,
                    0,
                    "%s\n\t(sceneEnt->cull.state) = %i",
                    "(sceneEnt->cull.state == CULL_STATE_BOUNDED_PENDING)",
                    sceneEnt->cull.state) )
    {
        __debugbreak();
    }
    __atomic_store_n(&sceneEnt->cull.state, 4, __ATOMIC_RELEASE);
}

void __cdecl R_UpdateGfxEntityBoundsCmd(GfxSceneEntity **data)
{
    const DObj *obj; // [esp+0h] [ebp-10h] BYREF
    GfxSceneEntity *localSceneEnt; // [esp+4h] [ebp-Ch] BYREF
    GfxSceneEntity *sceneEnt; // [esp+8h] [ebp-8h]
    GfxSceneEntity **pSceneEnt; // [esp+Ch] [ebp-4h]
    int savedregs; // [esp+10h] [ebp+0h] BYREF

    localSceneEnt = 0;
    obj = 0;
    if ( !data && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_pose.cpp", 413, 0, "%s", "data") )
        __debugbreak();
    pSceneEnt = data;
    sceneEnt = *data;
    if ( R_UpdateSceneEntBounds(sceneEnt, &localSceneEnt, &obj, 0)
        && !localSceneEnt
        && !Assert_MyHandler("C:\\projects_pc\\cod\\codsrc\\src\\gfx_d3d\\r_model_pose.cpp", 423, 0, "%s", "localSceneEnt") )
    {
        __debugbreak();
    }
}

