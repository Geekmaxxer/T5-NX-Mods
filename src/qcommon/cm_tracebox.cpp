#include "cm_tracebox.h"
#include "cm_trace.h"

void __cdecl CM_CalcTraceExtents(TraceExtents *extents)
{
    for ( int i = 0; i < 3; ++i )
    {
        const float diff = extents->start.vec.v[i] - extents->end.vec.v[i];
        extents->invDelta.vec.v[i] = (diff == 0.0f) ? 0.0f : (1.0f / diff);
    }
}

int __cdecl intersect_extents_aabb(const TraceExtents *extents, const float *mins, const float *maxs, float fraction)
{
#ifndef NDEBUG
    nanassertvec3(mins);
    nanassertvec3(maxs);
#endif
    float enterFrac = 0.0f;
    float leaveFrac = fraction;
    const float *bounds = mins;
    float sign = -1.0f;
    for ( int pass = 0; pass < 2; ++pass )
    {
        for ( int t = 0; t < 3; ++t )
        {
            const float dist1 = (extents->start.vec.v[t] - bounds[t]) * sign;
            const float dist2 = (extents->end.vec.v[t] - bounds[t]) * sign;
            if ( dist1 <= 0.0f )
            {
                if ( dist2 > 0.0f )
                {
                    const float fraca = (dist1 * extents->invDelta.vec.v[t]) * sign;
                    if ( enterFrac >= fraca )
                        return 0;
                    if ( fraca < leaveFrac )
                        leaveFrac = fraca;
                }
            }
            else
            {
                if ( dist2 > 0.0f )
                    return 0;
                const float frac = (dist1 * extents->invDelta.vec.v[t]) * sign;
                if ( frac >= leaveFrac )
                    return 0;
                if ( frac > enterFrac )
                    enterFrac = frac;
            }
        }
        sign = 1.0f;
        bounds = maxs;
    }
    return 1;
}

int __cdecl intersect_extents_aabb(
                const TraceExtents *extents,
                const float *mins,
                const float *maxs,
                float *enterFrac,
                float *leaveFrac)
{
#ifndef NDEBUG
    nanassertvec3(mins);
    nanassertvec3(maxs);
#endif
    float eFrac = *enterFrac;
    float lFrac = *leaveFrac;
    const float *bounds = mins;
    float sign = -1.0f;
    for ( int pass = 0; pass < 2; ++pass )
    {
        for ( int t = 0; t < 3; ++t )
        {
            const float dist1 = (extents->start.vec.v[t] - bounds[t]) * sign;
            const float dist2 = (extents->end.vec.v[t] - bounds[t]) * sign;
            if ( dist1 <= 0.0f )
            {
                if ( dist2 > 0.0f )
                {
                    const float fraca = (dist1 * extents->invDelta.vec.v[t]) * sign;
                    if ( eFrac >= fraca )
                        return 0;
                    if ( fraca < lFrac )
                        lFrac = fraca;
                }
            }
            else
            {
                if ( dist2 > 0.0f )
                    return 0;
                const float frac = (dist1 * extents->invDelta.vec.v[t]) * sign;
                if ( frac >= lFrac )
                    return 0;
                if ( frac > eFrac )
                    eFrac = frac;
            }
        }
        sign = 1.0f;
        bounds = maxs;
    }
    *enterFrac = eFrac;
    *leaveFrac = lFrac;
    return 1;
}

bool __cdecl intersect_extents_sphere(const TraceExtents *extents, const float *origin, float radius, float fraction)
{
    const float sx = origin[0] - extents->start.vec.v[0];
    const float sy = origin[1] - extents->start.vec.v[1];
    const float sz = origin[2] - extents->start.vec.v[2];
    const float dx = extents->end.vec.v[0] - extents->start.vec.v[0];
    const float dy = extents->end.vec.v[1] - extents->start.vec.v[1];
    const float dz = extents->end.vec.v[2] - extents->start.vec.v[2];
    const float lenSqRaw = dx * dx + dy * dy + dz * dz;
    const float lenSq = lenSqRaw > 0.0f ? lenSqRaw : 1.0f;
    float t = (sx * dx + sy * dy + sz * dz) / lenSq;
    if ( t > fraction )
        t = fraction;
    if ( t < 0.0f )
        t = 0.0f;
    const float rx = sx - t * dx;
    const float ry = sy - t * dy;
    const float rz = sz - t * dz;
    return (radius * radius) > (rx * rx + ry * ry + rz * rz);
}
