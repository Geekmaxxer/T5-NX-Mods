#pragma once
#include <cmath>

// The client's own view angles (clientActive_t::viewangles). The mouse, the
// sticks and motion aim only ever add to them, so one bad frame (NaN, infinity,
// a huge number) would stay in the yaw for the rest of the level: the view then
// turns up and down only (the pitch has CL_CreateCmd's 90-degree limiter).

// Kept within a turn each frame (CL_WrapViewAngles), so more than this is not
// a real angle. False for NaN.
inline bool CL_ViewAngleValid(float angle)
{
    return angle >= -36000.0f && angle <= 36000.0f;
}

// Puts back the angle from before the bad change, or else the one the server
// last had. True if anything was bad.
inline bool CL_RepairViewAngles(float *angles, const float *previous, const float *fallback)
{
    bool repaired = false;
    for ( int i = 0; i < 3; ++i )
    {
        if ( CL_ViewAngleValid(angles[i]) )
            continue;
        angles[i] = CL_ViewAngleValid(previous[i]) ? previous[i] : CL_ViewAngleValid(fallback[i]) ? fallback[i] : 0.0f;
        repaired = true;
    }
    return repaired;
}

// The view kick is added to the angles in every command and only eases back from
// where it is, so a bad one would stay as well. True if it was bad.
inline bool CL_RepairKick(float *angle, float *velocity)
{
    // The kick is at most 10 degrees; a bad speed makes the angle bad a step later.
    if ( CL_ViewAngleValid(*angle) && std::fabs(*velocity) <= 1.0e6f )
        return false;
    *angle = 0.0f;
    *velocity = 0.0f;
    return true;
}

// Same direction, within a turn: a large angle has no precision left for small moves.
inline void CL_WrapViewAngles(float *angles)
{
    for ( int i = 0; i < 3; ++i )
    {
        if ( angles[i] > 360.0f || angles[i] < -360.0f )
            angles[i] = std::fmod(angles[i], 360.0f);
    }
}
