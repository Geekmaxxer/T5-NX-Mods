#include "com_math_anglevectors.h"

#include <cmath>
#include "q_shared.h"

void __cdecl AngleVectors(const float *angles, float *forward, float *right, float *up)
{
    constexpr float toRadians = 0.01745329238474369f;
    const float yaw = angles[1] * toRadians;
    const float cy = cosf(yaw);
    const float sy = sinf(yaw);
    const float pitch = angles[0] * toRadians;
    const float cp = cosf(pitch);
    const float sp = sinf(pitch);
    if (forward)
    {
        forward[0] = cp * cy;
        forward[1] = cp * sy;
        forward[2] = -sp;
    }
    if (right || up)
    {
        const float roll = angles[2] * toRadians;
        const float cr = cosf(roll);
        const float sr = sinf(roll);
        if (right)
        {
            right[0] = cr * sy - sr * sp * cy;
            right[1] = -cr * cy - sr * sp * sy;
            right[2] = -sr * cp;
        }
        if (up)
        {
            up[0] = cr * sp * cy + sr * sy;
            up[1] = cr * sp * sy - sr * cy;
            up[2] = cr * cp;
        }
    }
}

void __cdecl AnglesToAxis(const float *angles, float axis[3][3])
{
    constexpr float toRadians = 0.01745329238474369f;
    const float yaw = angles[1] * toRadians;
    const float cy = cosf(yaw);
    const float sy = sinf(yaw);
    const float pitch = angles[0] * toRadians;
    const float cp = cosf(pitch);
    const float sp = sinf(pitch);

    axis[0][0] = cp * cy;
    axis[0][1] = cp * sy;
    axis[0][2] = -sp;

    const float roll = angles[2] * toRadians;
    const float cr = cosf(roll);
    const float sr = sinf(roll);
    axis[1][0] = sr * sp * cy - cr * sy;
    axis[1][1] = sr * sp * sy + cr * cy;
    axis[1][2] = sr * cp;
    axis[2][0] = cr * sp * cy + sr * sy;
    axis[2][1] = cr * sp * sy - sr * cy;
    axis[2][2] = cr * cp;
}

void __cdecl AnglesToQuat(const float *angles, float *quat)
{
    float axis[3][3]; // [esp+0h] [ebp-24h] BYREF

    AnglesToAxis(angles, axis);
    AxisToQuat(axis, quat);
}

void __cdecl QuatToAxis(const float *quat, float axis[3][3])
{
    const float x = quat[0];
    const float y = quat[1];
    const float z = quat[2];
    const float w = quat[3];
    const float xx = x * x;
    const float yy = y * y;
    const float zz = z * z;
    const float ww = w * w;
    const float magSqr = xx + yy + zz + ww;
    iassert(magSqr > 0.0f);
    const float scale = 2.0f / magSqr;
    const float xxa = xx * scale;
    const float yya = yy * scale;
    const float zza = zz * scale;
    const float scaledX = x * scale;
    const float xy = y * scaledX;
    const float xz = z * scaledX;
    const float xw = w * scaledX;
    const float scaledY = y * scale;
    const float yz = z * scaledY;
    const float yw = w * scaledY;
    const float zw = (w * z) * scale;

    axis[0][0] = 1.0f - (yya + zza);
    axis[0][1] = xy + zw;
    axis[0][2] = xz - yw;
    axis[1][0] = xy - zw;
    axis[1][1] = 1.0f - (xxa + zza);
    axis[1][2] = yz + xw;
    axis[2][0] = xz + yw;
    axis[2][1] = yz - xw;
    axis[2][2] = 1.0f - (xxa + yya);
}

void __cdecl AxisToSignedAngles(const float (*axis)[3], float *angles)
{
    float v2; // [esp+0h] [ebp-38h]
    float rad; // [esp+18h] [ebp-20h]
    float rada; // [esp+18h] [ebp-20h]
    float right[3]; // [esp+1Ch] [ebp-1Ch] BYREF
    float temp; // [esp+28h] [ebp-10h]
    float pitch; // [esp+2Ch] [ebp-Ch]
    float fCos; // [esp+30h] [ebp-8h]
    float fSin; // [esp+34h] [ebp-4h]

    vectosignedangles((const float *)axis, angles);
    right[0] = (*axis)[3];
    right[1] = (*axis)[4];
    right[2] = (*axis)[5];
    rad = -angles[1] * 0.017453292f;
    fCos = cosf(rad);
    fSin = sinf(rad);
    temp = (fCos * right[0]) - (fSin * right[1]);
    right[1] = (fSin * right[0]) + (fCos * right[1]);
    rada = -angles[0] * 0.017453292f;
    fCos = cosf(rada);
    fSin = sinf(rada);
    right[0] = (fSin * right[2]) + (fCos * temp);
    right[2] = (fCos * right[2]) - (fSin * temp);
    pitch = vectosignedpitch(right);
    if ( right[1] >= 0.0 )
    {
        //*((unsigned int *)angles + 2) = LODWORD(pitch) ^ _mask__NegFloat_;
        angles[2] = -pitch;
    }
    else
    {
        if ( pitch >= 0.0 )
            v2 = -180.0f;
        else
            v2 = 180.0f;
        angles[2] = pitch + v2;
    }
}

void __cdecl vectosignedangles(const float *vec, float *angles)
{
#if 0
    double v2; // xmm0_8
    double v3; // xmm0_8
    long double v4; // [esp-10h] [ebp-2Ch]
    long double v5; // [esp-10h] [ebp-2Ch]
    long double v6; // [esp-8h] [ebp-24h]
    long double v7; // [esp-8h] [ebp-24h]
    float v8; // [esp+4h] [ebp-18h]
    float v9; // [esp+8h] [ebp-14h]
    float v10; // [esp+Ch] [ebp-10h]

    if ( vec[1] == 0.0 && *vec == 0.0 )
    {
        v10 = 0.0f;
        //if ( COERCE_FLOAT(*((unsigned int *)vec + 2) ^ _mask__NegFloat_) < 0.0 )
        if ( -vec[2] < 0.0f)
            v9 = -90.0f;
        else
            v9 = 90.0f;
        v8 = v9;
    }
    else
    {
        *((float *)&v6 + 1) = *vec;
        v2 = vec[1];
        __libm_sse2_atan2(v4, v6);
        *(float *)&v2 = v2;
        v10 = (float)(*(float *)&v2 * 180.0) / 3.1415927;
        *(float *)&v7 = (float)(*vec * *vec) + (float)(vec[1] * vec[1]);
        HIDWORD(v5) = sqrtf(*(float *)&v7);
        *(float *)&v5 = vec[2];
        v3 = *(float *)&v5;
        __libm_sse2_atan2(v5, v7);
        *(float *)&v3 = v3;
        v8 = (float)(*(float *)&v3 * -180.0) / 3.1415927;
    }
    *angles = v8;
    angles[1] = v10;
    angles[2] = 0.0f;
#else // aislop
    const float x = vec[0];
    const float y = vec[1];
    const float z = vec[2];

    float pitch, yaw;

    // If pointing straight up/down (no horizontal component)
    if (x == 0.0f && y == 0.0f)
    {
        yaw = 0.0f;

        // Note: engine uses inverted pitch convention
        if (z > 0.0f)
            pitch = -90.0f;
        else
            pitch = 90.0f;
    }
    else
    {
        // Yaw = atan2(y, x)
        yaw = atan2f(y, x) * (180.0f / 3.1415927f);

        // Forward length (horizontal magnitude)
        float forward = sqrtf(x * x + y * y);

        // Pitch = -atan2(z, forward)
        pitch = -atan2f(z, forward) * (180.0f / 3.1415927f);
    }

    angles[0] = pitch;
    angles[1] = yaw;
    angles[2] = 0.0f;
#endif
}

double __cdecl vectosignedpitch(const float *vec)
{
    const float x = vec[0];
    const float y = vec[1];
    const float z = vec[2];
    if (x == 0.0f && y == 0.0f)
        return z > 0.0f ? -90.0 : 90.0;
    const float forward = sqrtf(x * x + y * y);
    return (double)(atan2f(z, forward) * -57.2957763671875f);
}

