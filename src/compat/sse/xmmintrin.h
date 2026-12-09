// xmmintrin.h -- SSE/MMX intrinsics for targets without SSE (AArch64).
//
// Implements exactly the intrinsics KisakBlack uses, on MSVC-style union
// types (the game accesses .m128_f32[] / .m64_u64 members directly).
// Scalar implementations; correctness over speed. The one semantic that
// matters for gameplay determinism: _mm_cvtss_si32 rounds to NEAREST-EVEN,
// which matches AArch64's default FP rounding via lrintf.
#ifndef KISAK_COMPAT_XMMINTRIN_H
#define KISAK_COMPAT_XMMINTRIN_H

#include <stdint.h>
#include <fenv.h>
#include <math.h>

#if defined(__aarch64__) && !defined(_MSC_VER)
#include <arm_neon.h>
#define KISAK_SSE_NEON 1
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#include <malloc.h>   // MSVC's xmmintrin.h provides alloca through it
#define KISAK_SSE_ALIGN(n) __declspec(align(n))
#else
#define KISAK_SSE_ALIGN(n) __attribute__((aligned(n)))
#endif

typedef union KISAK_SSE_ALIGN(16) __m128 {
    float    m128_f32[4];
    uint64_t m128_u64[2];
    int8_t   m128_i8[16];
    int16_t  m128_i16[8];
    int32_t  m128_i32[4];
    int64_t  m128_i64[2];
    uint8_t  m128_u8[16];
    uint16_t m128_u16[8];
    uint32_t m128_u32[4];
#ifdef KISAK_SSE_NEON
    float32x4_t m128_vf;
    int32x4_t   m128_vi;
    uint32x4_t  m128_vu;
#endif
} __m128;

typedef union KISAK_SSE_ALIGN(8) __m64 {
    uint64_t m64_u64;
    float    m64_f32[2];
    int8_t   m64_i8[8];
    int16_t  m64_i16[4];
    int32_t  m64_i32[2];
    int64_t  m64_i64;
    uint8_t  m64_u8[8];
    uint16_t m64_u16[4];
    uint32_t m64_u32[2];
#ifdef KISAK_SSE_NEON
    int32x2_t   m64_vi;
    float32x2_t m64_vf;
    uint16x4_t  m64_vu16;
    uint8x8_t   m64_vu8;
#endif
} __m64;

#define _MM_SHUFFLE(fp3, fp2, fp1, fp0) \
    (((fp3) << 6) | ((fp2) << 4) | ((fp1) << 2) | (fp0))

#define _MM_HINT_NTA 0
#define _MM_HINT_T0  1
#define _MM_HINT_T1  2
#define _MM_HINT_T2  3

#ifndef _mm_prefetch
#if defined(_MSC_VER)
#define _mm_prefetch(p, hint) __prefetch((const void *)(p))
#else
#define _mm_prefetch(p, hint) __builtin_prefetch((const void *)(p))
#endif
#endif

#ifdef KISAK_SSE_NEON

static inline __m128 _mm_set_ss(float w)
{
    __m128 r;
    r.m128_vf = vsetq_lane_f32(w, vdupq_n_f32(0.0f), 0);
    return r;
}
static inline __m128 _mm_set_ps(float z, float y, float x, float w)
{
    const float vals[4] = { w, x, y, z };
    __m128 r;
    r.m128_vf = vld1q_f32(vals);
    return r;
}
static inline __m128 _mm_set_ps1(float w)
{
    __m128 r;
    r.m128_vf = vdupq_n_f32(w);
    return r;
}
#define _mm_set1_ps _mm_set_ps1
static inline __m128 _mm_setzero_ps(void)
{
    __m128 r;
    r.m128_vf = vdupq_n_f32(0.0f);
    return r;
}
static inline __m128 _mm_load_ps(const float *p)
{
    __m128 r;
    r.m128_vf = vld1q_f32(p);
    return r;
}
#define _mm_loadu_ps _mm_load_ps
static inline void _mm_store_ps(float *p, __m128 a)
{
    vst1q_f32(p, a.m128_vf);
}
#define _mm_storeu_ps _mm_store_ps
static inline void _mm_stream_ps(float *p, __m128 a) { vst1q_f32(p, a.m128_vf); }
static inline void _mm_stream_pi(__m64 *p, __m64 a)  { p->m64_u64 = a.m64_u64; }
static inline void _mm_empty(void) {}
#define _m_empty _mm_empty
static inline void _mm_sfence(void) { __asm__ __volatile__("dmb ishst" ::: "memory"); }

static inline __m128 _mm_add_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vaddq_f32(a.m128_vf, b.m128_vf);
    return r;
}
static inline __m128 _mm_sub_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vsubq_f32(a.m128_vf, b.m128_vf);
    return r;
}
static inline __m128 _mm_mul_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vmulq_f32(a.m128_vf, b.m128_vf);
    return r;
}
static inline __m128 _mm_add_ss(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vsetq_lane_f32(vgetq_lane_f32(a.m128_vf, 0) + vgetq_lane_f32(b.m128_vf, 0), a.m128_vf, 0);
    return r;
}
static inline __m128 _mm_sub_ss(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vsetq_lane_f32(vgetq_lane_f32(a.m128_vf, 0) - vgetq_lane_f32(b.m128_vf, 0), a.m128_vf, 0);
    return r;
}
static inline __m128 _mm_mul_ss(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vsetq_lane_f32(vgetq_lane_f32(a.m128_vf, 0) * vgetq_lane_f32(b.m128_vf, 0), a.m128_vf, 0);
    return r;
}
static inline int _mm_cvttss_si32(__m128 a)
{
    const float value = vgetq_lane_f32(a.m128_vf, 0);
    if (__builtin_expect(!(value >= -2147483648.0f && value < 2147483648.0f), 0))
        return INT32_MIN;
    return (int)value;
}
static inline __m128 _mm_div_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vdivq_f32(a.m128_vf, b.m128_vf);
    return r;
}
static inline __m128 _mm_xor_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vu = veorq_u32(a.m128_vu, b.m128_vu);
    return r;
}
static inline __m128 _mm_min_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vbslq_f32(vcltq_f32(a.m128_vf, b.m128_vf), a.m128_vf, b.m128_vf);
    return r;
}
static inline __m128 _mm_max_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vbslq_f32(vcgtq_f32(a.m128_vf, b.m128_vf), a.m128_vf, b.m128_vf);
    return r;
}
static inline __m128 _mm_movehl_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vcombine_f32(vget_high_f32(b.m128_vf), vget_high_f32(a.m128_vf));
    return r;
}
static inline __m128 _mm_movelh_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vcombine_f32(vget_low_f32(a.m128_vf), vget_low_f32(b.m128_vf));
    return r;
}
static inline __m128 _mm_unpackhi_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vzip2q_f32(a.m128_vf, b.m128_vf);
    return r;
}
static inline __m128 _mm_unpacklo_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_vf = vzip1q_f32(a.m128_vf, b.m128_vf);
    return r;
}
#if defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 12)
#define _mm_shuffle_ps(a, b, imm) __extension__ ({ \
    __m128 __kisak_shuf_a = (a); __m128 __kisak_shuf_b = (b); __m128 __kisak_shuf_r; \
    __kisak_shuf_r.m128_vf = __builtin_shufflevector(__kisak_shuf_a.m128_vf, __kisak_shuf_b.m128_vf, \
        ((imm) & 3), (((imm) >> 2) & 3), 4 + (((imm) >> 4) & 3), 4 + (((imm) >> 6) & 3)); \
    __kisak_shuf_r; \
})
#else
static inline __m128 _mm_shuffle_ps_impl(__m128 a, __m128 b, unsigned imm)
{
    __m128 r;
    r.m128_f32[0] = a.m128_f32[imm & 3];
    r.m128_f32[1] = a.m128_f32[(imm >> 2) & 3];
    r.m128_f32[2] = b.m128_f32[(imm >> 4) & 3];
    r.m128_f32[3] = b.m128_f32[(imm >> 6) & 3];
    return r;
}
#define _mm_shuffle_ps(a, b, imm) _mm_shuffle_ps_impl((a), (b), (unsigned)(imm))
#endif

// float -> int conversions; round-to-nearest-even (fcvtns matches x86 default MXCSR mode).
static inline int _mm_cvtss_si32(__m128 a)
{
    return vget_lane_s32(vcvtn_s32_f32(vget_low_f32(a.m128_vf)), 0);
}
static inline __m64 _mm_cvt_ps2pi(__m128 a)
{
    __m64 r;
    r.m64_vi = vcvtn_s32_f32(vget_low_f32(a.m128_vf));
    return r;
}
static inline __m128 _mm_cvtpu16_ps(__m64 a)
{
    __m128 r;
    r.m128_vf = vcvtq_f32_u32(vmovl_u16(a.m64_vu16));
    return r;
}
static inline __m128 _mm_cvtpu8_ps(__m64 a)
{
    __m128 r;
    r.m128_vf = vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(a.m64_vu8))));
    return r;
}
static inline __m128 _mm_cvtsi32_ss(__m128 a, int b)
{
    __m128 r;
    r.m128_vf = vsetq_lane_f32((float)b, a.m128_vf, 0);
    return r;
}
static inline float _mm_cvtss_f32(__m128 a) { return vgetq_lane_f32(a.m128_vf, 0); }

#else // !KISAK_SSE_NEON

static inline __m128 _mm_set_ss(float w)
{
    __m128 r; r.m128_f32[0] = w; r.m128_f32[1] = 0; r.m128_f32[2] = 0; r.m128_f32[3] = 0; return r;
}
static inline __m128 _mm_set_ps(float z, float y, float x, float w)
{
    __m128 r; r.m128_f32[0] = w; r.m128_f32[1] = x; r.m128_f32[2] = y; r.m128_f32[3] = z; return r;
}
static inline __m128 _mm_set_ps1(float w)
{
    __m128 r; r.m128_f32[0] = w; r.m128_f32[1] = w; r.m128_f32[2] = w; r.m128_f32[3] = w; return r;
}
#define _mm_set1_ps _mm_set_ps1
static inline __m128 _mm_setzero_ps(void)
{
    __m128 r; r.m128_f32[0] = 0; r.m128_f32[1] = 0; r.m128_f32[2] = 0; r.m128_f32[3] = 0; return r;
}
static inline __m128 _mm_load_ps(const float *p)
{
    __m128 r; r.m128_f32[0] = p[0]; r.m128_f32[1] = p[1]; r.m128_f32[2] = p[2]; r.m128_f32[3] = p[3]; return r;
}
#define _mm_loadu_ps _mm_load_ps
static inline void _mm_store_ps(float *p, __m128 a)
{
    p[0] = a.m128_f32[0]; p[1] = a.m128_f32[1]; p[2] = a.m128_f32[2]; p[3] = a.m128_f32[3];
}
#define _mm_storeu_ps _mm_store_ps
static inline void _mm_stream_ps(float *p, __m128 a) { _mm_store_ps(p, a); }
static inline void _mm_stream_pi(__m64 *p, __m64 a)  { p->m64_u64 = a.m64_u64; }
static inline void _mm_empty(void) {}
#define _m_empty _mm_empty
#if defined(_MSC_VER)
static inline void _mm_sfence(void) { __dmb(_ARM64_BARRIER_SY); }
#else
static inline void _mm_sfence(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
#endif

static inline __m128 _mm_add_ps(__m128 a, __m128 b)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = a.m128_f32[i] + b.m128_f32[i];
    return r;
}
static inline __m128 _mm_sub_ps(__m128 a, __m128 b)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = a.m128_f32[i] - b.m128_f32[i];
    return r;
}
static inline __m128 _mm_mul_ps(__m128 a, __m128 b)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = a.m128_f32[i] * b.m128_f32[i];
    return r;
}
static inline __m128 _mm_add_ss(__m128 a, __m128 b)
{
    __m128 r = a;
    r.m128_f32[0] = a.m128_f32[0] + b.m128_f32[0];
    return r;
}
static inline __m128 _mm_sub_ss(__m128 a, __m128 b)
{
    __m128 r = a;
    r.m128_f32[0] = a.m128_f32[0] - b.m128_f32[0];
    return r;
}
static inline __m128 _mm_mul_ss(__m128 a, __m128 b)
{
    __m128 r = a;
    r.m128_f32[0] = a.m128_f32[0] * b.m128_f32[0];
    return r;
}
static inline int _mm_cvttss_si32(__m128 a)
{
    const float value = a.m128_f32[0];
    if (!(value >= -2147483648.0f && value < 2147483648.0f))
    {
        feraiseexcept(FE_INVALID);
        return INT32_MIN;
    }
    return (int)value;
}
static inline __m128 _mm_div_ps(__m128 a, __m128 b)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = a.m128_f32[i] / b.m128_f32[i];
    return r;
}
static inline __m128 _mm_xor_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_u64[0] = a.m128_u64[0] ^ b.m128_u64[0];
    r.m128_u64[1] = a.m128_u64[1] ^ b.m128_u64[1];
    return r;
}
static inline __m128 _mm_min_ps(__m128 a, __m128 b)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = a.m128_f32[i] < b.m128_f32[i] ? a.m128_f32[i] : b.m128_f32[i];
    return r;
}
static inline __m128 _mm_max_ps(__m128 a, __m128 b)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = a.m128_f32[i] > b.m128_f32[i] ? a.m128_f32[i] : b.m128_f32[i];
    return r;
}

static inline __m128 _mm_movehl_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_f32[0] = b.m128_f32[2]; r.m128_f32[1] = b.m128_f32[3];
    r.m128_f32[2] = a.m128_f32[2]; r.m128_f32[3] = a.m128_f32[3];
    return r;
}
static inline __m128 _mm_movelh_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_f32[0] = a.m128_f32[0]; r.m128_f32[1] = a.m128_f32[1];
    r.m128_f32[2] = b.m128_f32[0]; r.m128_f32[3] = b.m128_f32[1];
    return r;
}
static inline __m128 _mm_unpackhi_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_f32[0] = a.m128_f32[2]; r.m128_f32[1] = b.m128_f32[2];
    r.m128_f32[2] = a.m128_f32[3]; r.m128_f32[3] = b.m128_f32[3];
    return r;
}
static inline __m128 _mm_unpacklo_ps(__m128 a, __m128 b)
{
    __m128 r;
    r.m128_f32[0] = a.m128_f32[0]; r.m128_f32[1] = b.m128_f32[0];
    r.m128_f32[2] = a.m128_f32[1]; r.m128_f32[3] = b.m128_f32[1];
    return r;
}
static inline __m128 _mm_shuffle_ps_impl(__m128 a, __m128 b, unsigned imm)
{
    __m128 r;
    r.m128_f32[0] = a.m128_f32[imm & 3];
    r.m128_f32[1] = a.m128_f32[(imm >> 2) & 3];
    r.m128_f32[2] = b.m128_f32[(imm >> 4) & 3];
    r.m128_f32[3] = b.m128_f32[(imm >> 6) & 3];
    return r;
}
#define _mm_shuffle_ps(a, b, imm) _mm_shuffle_ps_impl((a), (b), (unsigned)(imm))

// float -> int conversions; round-to-nearest-even (x86 default MXCSR mode,
// AArch64 default FPCR mode; lrintf honours it).
static inline int _mm_cvtss_si32(__m128 a) { return (int)lrintf(a.m128_f32[0]); }
static inline __m64 _mm_cvt_ps2pi(__m128 a)
{
    __m64 r;
    r.m64_i32[0] = (int)lrintf(a.m128_f32[0]);
    r.m64_i32[1] = (int)lrintf(a.m128_f32[1]);
    return r;
}
static inline __m128 _mm_cvtpu16_ps(__m64 a)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = (float)a.m64_u16[i];
    return r;
}
static inline __m128 _mm_cvtpu8_ps(__m64 a)
{
    __m128 r;
    for (int i = 0; i < 4; ++i) r.m128_f32[i] = (float)a.m64_u8[i];
    return r;
}
static inline __m128 _mm_cvtsi32_ss(__m128 a, int b)
{
    __m128 r = a; r.m128_f32[0] = (float)b; return r;
}
static inline float _mm_cvtss_f32(__m128 a) { return a.m128_f32[0]; }

#endif // KISAK_SSE_NEON

#if defined(_MSC_VER)
static inline void _mm_pause(void) { __yield(); }
#else
static inline void _mm_pause(void) { __asm__ __volatile__("yield"); }
#endif

#endif // KISAK_COMPAT_XMMINTRIN_H
