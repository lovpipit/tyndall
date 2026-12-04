#pragma once

// Four floats (and four 32-bit integers) at a time, the same operations by the same names on
// arm64 (NEON) and on x86 (SSE4.1 with FMA and F16C: what a build for AVX2 has), and "eight"
// as two fours (f8, i8), so that a loop written for eight AVX2 lanes can be written again line
// for line on these.
//
// Why (2026-11-16, ARCHITECTURE 13.33/13.34): Apple Silicon has no AVX2, and the engine's fast
// paths were AVX2 only: there it ran the per-sample code, two to three times this machine's
// load. No Mac is at hand, so the paths for it are written on this layer: on x86 they do
// operation for operation what the AVX2 paths do (the tests hold them to the same bits), and on
// arm64 only the dozen instructions below differ (testSimd4 holds each to its meaning).
//
// Every operation rounds once (the fused ones included, as their AVX2 twins), converts to
// integers as its name says, and leaves no lane to chance.
//
// Where the two differ, and nothing here may come to depend on it: a NaN (min and max hand on
// the second operand on x86, the NaN on arm64) and a float beyond an integer's range (x86 answers
// the lowest integer, arm64 the nearest end). The loops written on this feed neither.

#include "core/dsp/Half.h"

#include <complex>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))
  #include <arm_neon.h>
  #define GSS_SIMD4_NEON 1
  #define GSS_SIMD4_SSE 0
#elif defined(__AVX2__)
  #include <immintrin.h>
  #define GSS_SIMD4_NEON 0
  #define GSS_SIMD4_SSE 1
#else
  #define GSS_SIMD4_NEON 0
  #define GSS_SIMD4_SSE 0
#endif
// The operations are there (the fours' paths can be compiled).
#define GSS_HAVE_SIMD4_OPS (GSS_SIMD4_NEON || GSS_SIMD4_SSE)

#if GSS_HAVE_SIMD4_OPS
namespace gss::dsp::simd4
{
#if GSS_SIMD4_NEON
using f4 = float32x4_t;
using i4 = int32x4_t;
using m4 = uint32x4_t;  // a comparison's answer: all bits of a lane, or none

inline f4 set1 (float v) noexcept { return vdupq_n_f32 (v); }
inline f4 setr (float a, float b, float c, float d) noexcept
{
    const float v[4] { a, b, c, d };
    return vld1q_f32 (v);
}
inline f4 load (const float* p) noexcept { return vld1q_f32 (p); }
inline void store (float* p, f4 v) noexcept { vst1q_f32 (p, v); }
inline f4 add (f4 a, f4 b) noexcept { return vaddq_f32 (a, b); }
inline f4 sub (f4 a, f4 b) noexcept { return vsubq_f32 (a, b); }
inline f4 mul (f4 a, f4 b) noexcept { return vmulq_f32 (a, b); }
inline f4 min (f4 a, f4 b) noexcept { return vminq_f32 (a, b); }
inline f4 max (f4 a, f4 b) noexcept { return vmaxq_f32 (a, b); }
// a x b + c and a x b - c, rounded once.
inline f4 madd (f4 a, f4 b, f4 c) noexcept { return vfmaq_f32 (c, a, b); }
inline f4 msub (f4 a, f4 b, f4 c) noexcept { return vfmaq_f32 (vnegq_f32 (c), a, b); }
inline f4 floor (f4 a) noexcept { return vrndmq_f32 (a); }
inline f4 roundEven (f4 a) noexcept { return vrndnq_f32 (a); }
inline m4 less (f4 a, f4 b) noexcept { return vcltq_f32 (a, b); }
inline f4 select (m4 mask, f4 yes, f4 no) noexcept { return vbslq_f32 (mask, yes, no); }
inline i4 truncated (f4 a) noexcept { return vcvtq_s32_f32 (a); }   // towards zero
inline i4 rounded (f4 a) noexcept { return vcvtnq_s32_f32 (a); }    // to the nearest, ties to even
inline f4 toFloat (i4 a) noexcept { return vcvtq_f32_s32 (a); }
inline f4 bitsToFloat (i4 a) noexcept { return vreinterpretq_f32_s32 (a); }
inline i4 bitsToInt (f4 a) noexcept { return vreinterpretq_s32_f32 (a); }

inline i4 iset1 (std::int32_t v) noexcept { return vdupq_n_s32 (v); }
inline i4 isetr (std::int32_t a, std::int32_t b, std::int32_t c, std::int32_t d) noexcept
{
    const std::int32_t v[4] { a, b, c, d };
    return vld1q_s32 (v);
}
inline i4 iload (const std::int32_t* p) noexcept { return vld1q_s32 (p); }
inline void istore (std::int32_t* p, i4 v) noexcept { vst1q_s32 (p, v); }
inline i4 iadd (i4 a, i4 b) noexcept { return vaddq_s32 (a, b); }
inline i4 isub (i4 a, i4 b) noexcept { return vsubq_s32 (a, b); }
inline i4 iand (i4 a, i4 b) noexcept { return vandq_s32 (a, b); }
inline i4 ixor (i4 a, i4 b) noexcept { return veorq_s32 (a, b); }
inline i4 imin (i4 a, i4 b) noexcept { return vminq_s32 (a, b); }
inline m4 iequal (i4 a, i4 b) noexcept { return vceqq_s32 (a, b); }
// Shifts of every lane by the same count (0..31): left, and right filling with zeros.
inline i4 shiftLeft (i4 a, int count) noexcept { return vshlq_s32 (a, vdupq_n_s32 (count)); }
inline i4 shiftRight (i4 a, int count) noexcept { return vreinterpretq_s32_u32 (vshlq_u32 (vreinterpretq_u32_s32 (a), vdupq_n_s32 (-count))); }

// Four halves in a row to floats, and back (to the nearest, ties to even).
inline f4 loadHalves (const half* p) noexcept { return vcvt_f32_f16 (vreinterpret_f16_u16 (vld1_u16 (p))); }
inline void storeHalves (half* p, f4 v) noexcept { vst1_u16 (p, vreinterpret_u16_f16 (vcvt_f16_f32 (v))); }
// Four bytes, four 16-bit words in a row, as integers (unsigned: 0..255, 0..65535).
inline i4 loadBytes (const std::uint8_t* p) noexcept
{
    std::uint32_t four;
    std::memcpy (&four, p, sizeof four);
    return vreinterpretq_s32_u32 (vmovl_u16 (vget_low_u16 (vmovl_u8 (vcreate_u8 (static_cast<std::uint64_t> (four))))));
}
inline i4 loadWords (const std::uint16_t* p) noexcept { return vreinterpretq_s32_u32 (vmovl_u16 (vld1_u16 (p))); }
// re[0..4) and im[0..4) as four interleaved complex numbers.
inline void storeComplex (std::complex<float>* out, f4 re, f4 im) noexcept
{
    float* f = reinterpret_cast<float*> (out);
    vst1q_f32 (f, vzip1q_f32 (re, im));
    vst1q_f32 (f + 4, vzip2q_f32 (re, im));
}
// a0 a0 a1 a1 and a2 a2 a3 a3 (a weight for a complex number's two parts).
inline f4 doubledLow (f4 a) noexcept { return vzip1q_f32 (a, a); }
inline f4 doubledHigh (f4 a) noexcept { return vzip2q_f32 (a, a); }

#else  // GSS_SIMD4_SSE
using f4 = __m128;
using i4 = __m128i;
using m4 = __m128;

inline f4 set1 (float v) noexcept { return _mm_set1_ps (v); }
inline f4 setr (float a, float b, float c, float d) noexcept { return _mm_setr_ps (a, b, c, d); }
inline f4 load (const float* p) noexcept { return _mm_loadu_ps (p); }
inline void store (float* p, f4 v) noexcept { _mm_storeu_ps (p, v); }
inline f4 add (f4 a, f4 b) noexcept { return _mm_add_ps (a, b); }
inline f4 sub (f4 a, f4 b) noexcept { return _mm_sub_ps (a, b); }
inline f4 mul (f4 a, f4 b) noexcept { return _mm_mul_ps (a, b); }
inline f4 min (f4 a, f4 b) noexcept { return _mm_min_ps (a, b); }
inline f4 max (f4 a, f4 b) noexcept { return _mm_max_ps (a, b); }
inline f4 madd (f4 a, f4 b, f4 c) noexcept { return _mm_fmadd_ps (a, b, c); }
inline f4 msub (f4 a, f4 b, f4 c) noexcept { return _mm_fmsub_ps (a, b, c); }
inline f4 floor (f4 a) noexcept { return _mm_floor_ps (a); }
inline f4 roundEven (f4 a) noexcept { return _mm_round_ps (a, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC); }
inline m4 less (f4 a, f4 b) noexcept { return _mm_cmp_ps (a, b, _CMP_LT_OQ); }
inline f4 select (m4 mask, f4 yes, f4 no) noexcept { return _mm_blendv_ps (no, yes, mask); }
inline i4 truncated (f4 a) noexcept { return _mm_cvttps_epi32 (a); }
inline i4 rounded (f4 a) noexcept { return _mm_cvtps_epi32 (a); }
inline f4 toFloat (i4 a) noexcept { return _mm_cvtepi32_ps (a); }
inline f4 bitsToFloat (i4 a) noexcept { return _mm_castsi128_ps (a); }
inline i4 bitsToInt (f4 a) noexcept { return _mm_castps_si128 (a); }

inline i4 iset1 (std::int32_t v) noexcept { return _mm_set1_epi32 (v); }
inline i4 isetr (std::int32_t a, std::int32_t b, std::int32_t c, std::int32_t d) noexcept { return _mm_setr_epi32 (a, b, c, d); }
inline i4 iload (const std::int32_t* p) noexcept { return _mm_loadu_si128 (reinterpret_cast<const __m128i*> (p)); }
inline void istore (std::int32_t* p, i4 v) noexcept { _mm_storeu_si128 (reinterpret_cast<__m128i*> (p), v); }
inline i4 iadd (i4 a, i4 b) noexcept { return _mm_add_epi32 (a, b); }
inline i4 isub (i4 a, i4 b) noexcept { return _mm_sub_epi32 (a, b); }
inline i4 iand (i4 a, i4 b) noexcept { return _mm_and_si128 (a, b); }
inline i4 ixor (i4 a, i4 b) noexcept { return _mm_xor_si128 (a, b); }
inline i4 imin (i4 a, i4 b) noexcept { return _mm_min_epi32 (a, b); }
inline m4 iequal (i4 a, i4 b) noexcept { return _mm_castsi128_ps (_mm_cmpeq_epi32 (a, b)); }
inline i4 shiftLeft (i4 a, int count) noexcept { return _mm_sll_epi32 (a, _mm_cvtsi32_si128 (count)); }
inline i4 shiftRight (i4 a, int count) noexcept { return _mm_srl_epi32 (a, _mm_cvtsi32_si128 (count)); }

inline f4 loadHalves (const half* p) noexcept { return _mm_cvtph_ps (_mm_loadl_epi64 (reinterpret_cast<const __m128i*> (p))); }
inline void storeHalves (half* p, f4 v) noexcept { _mm_storel_epi64 (reinterpret_cast<__m128i*> (p), _mm_cvtps_ph (v, _MM_FROUND_TO_NEAREST_INT)); }
inline i4 loadBytes (const std::uint8_t* p) noexcept
{
    std::int32_t four;
    std::memcpy (&four, p, sizeof four);
    return _mm_cvtepu8_epi32 (_mm_cvtsi32_si128 (four));
}
inline i4 loadWords (const std::uint16_t* p) noexcept { return _mm_cvtepu16_epi32 (_mm_loadl_epi64 (reinterpret_cast<const __m128i*> (p))); }
inline void storeComplex (std::complex<float>* out, f4 re, f4 im) noexcept
{
    float* f = reinterpret_cast<float*> (out);
    _mm_storeu_ps (f, _mm_unpacklo_ps (re, im));
    _mm_storeu_ps (f + 4, _mm_unpackhi_ps (re, im));
}
inline f4 doubledLow (f4 a) noexcept { return _mm_unpacklo_ps (a, a); }
inline f4 doubledHigh (f4 a) noexcept { return _mm_unpackhi_ps (a, a); }
#endif

// What both have the same way: lanes out to an array and in from one (the gathers: no NEON
// instruction reads four places at once, so they are four reads; so are they on x86 here).
inline f4 gather (const float* base, i4 index) noexcept
{
    std::int32_t at[4];
    istore (at, index);
    return setr (base[at[0]], base[at[1]], base[at[2]], base[at[3]]);
}
inline f4 gatherHalves (const half* base, i4 index) noexcept
{
    std::int32_t at[4];
    istore (at, index);
    const half four[4] { base[at[0]], base[at[1]], base[at[2]], base[at[3]] };
    return loadHalves (four);
}
// The halves at `index` and the ones after them (two samples in a row, for each lane).
inline void gatherHalfPairs (const half* base, i4 index, f4& first, f4& second) noexcept
{
    std::int32_t at[4];
    istore (at, index);
    const half a[4] { base[at[0]], base[at[1]], base[at[2]], base[at[3]] };
    const half b[4] { base[at[0] + 1], base[at[1] + 1], base[at[2] + 1], base[at[3] + 1] };
    first = loadHalves (a);
    second = loadHalves (b);
}
// A float's sign flipped where `signs` has its top bit set (and nothing else of it used).
inline f4 flipSign (f4 a, i4 signs) noexcept { return bitsToFloat (ixor (bitsToInt (a), signs)); }

// cos and sin of four phases in 1/65536 turns (the low 16 bits of each lane), as the scalar
// unitFromPhase and its AVX2 twin of eight (FastMath.h), operation for operation.
inline void unitFromPhase (i4 phase16, f4& cosine, f4& sine) noexcept
{
    const i4 shifted = iadd (iand (phase16, iset1 (0xffff)), iset1 (8192));
    const i4 quadrant = iand (shiftRight (shifted, 14), iset1 (3));
    const f4 r = mul (toFloat (isub (iand (shifted, iset1 (0x3fff)), iset1 (8192))), set1 (6.28318530717958647692f / 65536.0f));
    const f4 r2 = mul (r, r);
    f4 s = madd (r2, set1 (-1.0f / 5040.0f), set1 (1.0f / 120.0f));
    s = madd (r2, s, set1 (-1.0f / 6.0f));
    s = madd (r2, s, set1 (1.0f));
    s = mul (r, s);
    f4 c = madd (r2, set1 (1.0f / 40320.0f), set1 (-1.0f / 720.0f));
    c = madd (r2, c, set1 (1.0f / 24.0f));
    c = madd (r2, c, set1 (-0.5f));
    c = madd (r2, c, set1 (1.0f));
    const m4 swap = iequal (iand (quadrant, iset1 (1)), iset1 (1));
    const f4 cc = select (swap, s, c), ss = select (swap, c, s);
    cosine = flipSign (cc, shiftLeft (iand (iadd (quadrant, iset1 (1)), iset1 (2)), 30));
    sine = flipSign (ss, shiftLeft (iand (quadrant, iset1 (2)), 30));
}

// Eight as two fours: the first four lanes, then the next four.
struct f8
{
    f4 lo, hi;
};
struct i8
{
    i4 lo, hi;
};
struct m8
{
    m4 lo, hi;
};

inline f8 set1x8 (float v) noexcept { return { set1 (v), set1 (v) }; }
inline f8 lanes8() noexcept { return { setr (0.0f, 1.0f, 2.0f, 3.0f), setr (4.0f, 5.0f, 6.0f, 7.0f) }; }
inline f8 load8 (const float* p) noexcept { return { load (p), load (p + 4) }; }
inline void store8 (float* p, f8 v) noexcept
{
    store (p, v.lo);
    store (p + 4, v.hi);
}
inline f8 add (f8 a, f8 b) noexcept { return { add (a.lo, b.lo), add (a.hi, b.hi) }; }
inline f8 sub (f8 a, f8 b) noexcept { return { sub (a.lo, b.lo), sub (a.hi, b.hi) }; }
inline f8 mul (f8 a, f8 b) noexcept { return { mul (a.lo, b.lo), mul (a.hi, b.hi) }; }
inline f8 min (f8 a, f8 b) noexcept { return { min (a.lo, b.lo), min (a.hi, b.hi) }; }
inline f8 madd (f8 a, f8 b, f8 c) noexcept { return { madd (a.lo, b.lo, c.lo), madd (a.hi, b.hi, c.hi) }; }
inline f8 msub (f8 a, f8 b, f8 c) noexcept { return { msub (a.lo, b.lo, c.lo), msub (a.hi, b.hi, c.hi) }; }
inline f8 floor (f8 a) noexcept { return { floor (a.lo), floor (a.hi) }; }
inline m8 less (f8 a, f8 b) noexcept { return { less (a.lo, b.lo), less (a.hi, b.hi) }; }
inline f8 select (m8 mask, f8 yes, f8 no) noexcept { return { select (mask.lo, yes.lo, no.lo), select (mask.hi, yes.hi, no.hi) }; }
inline i8 truncated (f8 a) noexcept { return { truncated (a.lo), truncated (a.hi) }; }
inline i8 rounded (f8 a) noexcept { return { rounded (a.lo), rounded (a.hi) }; }
inline f8 toFloat (i8 a) noexcept { return { toFloat (a.lo), toFloat (a.hi) }; }
inline i8 iset1x8 (std::int32_t v) noexcept { return { iset1 (v), iset1 (v) }; }
inline i8 iadd (i8 a, i8 b) noexcept { return { iadd (a.lo, b.lo), iadd (a.hi, b.hi) }; }
inline i8 isub (i8 a, i8 b) noexcept { return { isub (a.lo, b.lo), isub (a.hi, b.hi) }; }
inline i8 iand (i8 a, i8 b) noexcept { return { iand (a.lo, b.lo), iand (a.hi, b.hi) }; }
inline i8 imin (i8 a, i8 b) noexcept { return { imin (a.lo, b.lo), imin (a.hi, b.hi) }; }
inline f8 gather (const float* base, i8 index) noexcept { return { gather (base, index.lo), gather (base, index.hi) }; }
inline f8 loadHalves8 (const half* p) noexcept { return { loadHalves (p), loadHalves (p + 4) }; }
inline f8 gatherHalves (const half* base, i8 index) noexcept { return { gatherHalves (base, index.lo), gatherHalves (base, index.hi) }; }
inline void gatherHalfPairs (const half* base, i8 index, f8& first, f8& second) noexcept
{
    gatherHalfPairs (base, index.lo, first.lo, second.lo);
    gatherHalfPairs (base, index.hi, first.hi, second.hi);
}

} // namespace gss::dsp::simd4
#endif
