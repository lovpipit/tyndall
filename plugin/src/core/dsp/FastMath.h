#pragma once

// Small fast approximations for the audio thread.

#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__AVX2__)
  #include <immintrin.h>
  #define GSS_HAVE_AVX2 1
#else
  #define GSS_HAVE_AVX2 0
#endif

namespace gss::dsp
{

// 2^x, relative error about 3e-7 for |x| <= 100 (round to an integer power, degree-6 Taylor
// series on the remaining [-0.5, 0.5]). Inputs beyond +-100 are clamped.
inline float fastExp2 (float x) noexcept
{
    x = std::fmin (std::fmax (x, -100.0f), 100.0f);
    const float n = std::nearbyint (x);
    const float f = x - n;
    float p = 1.0f
      + f * (0.69314718f
      + f * (0.24022651f
      + f * (0.05550411f
      + f * (0.00961813f
      + f * (0.00133336f
      + f * 0.00015404f)))));
    std::int32_t bits;
    std::memcpy (&bits, &p, sizeof bits);
    bits += static_cast<std::int32_t> (n) << 23;
    std::memcpy (&p, &bits, sizeof bits);
    return p;
}

// cos and sin of a phase in 1/65536 turns (the low 16 bits of `phase16`), error below 4e-7:
// quadrant from the top bits, Taylor series on the remaining [-pi/4, pi/4).
inline void unitFromPhase (std::uint32_t phase16, float& cosine, float& sine) noexcept
{
    const std::uint32_t shifted = (phase16 & 0xffffu) + 8192u;
    const std::uint32_t quadrant = (shifted >> 14) & 3u;
    const float r = static_cast<float> (static_cast<std::int32_t> (shifted & 0x3fffu) - 8192) * (6.28318530717958647692f / 65536.0f);
    const float r2 = r * r;
    const float s = r * (1.0f + r2 * (-1.0f / 6.0f + r2 * (1.0f / 120.0f + r2 * (-1.0f / 5040.0f))));
    const float c = 1.0f + r2 * (-0.5f + r2 * (1.0f / 24.0f + r2 * (-1.0f / 720.0f + r2 * (1.0f / 40320.0f))));
    const bool swap = (quadrant & 1u) != 0;
    const float cc = swap ? s : c, ss = swap ? c : s;
    cosine = ((quadrant + 1u) & 2u) != 0 ? -cc : cc;  // negative in quadrants 1, 2
    sine = (quadrant & 2u) != 0 ? -ss : ss;           // negative in quadrants 2, 3
}

#if GSS_HAVE_AVX2
// Eight lanes of unitFromPhase (phases in the low 16 bits of each 32-bit lane).
inline void unitFromPhase (__m256i phase16, __m256& cosine, __m256& sine) noexcept
{
    const __m256i shifted = _mm256_add_epi32 (_mm256_and_si256 (phase16, _mm256_set1_epi32 (0xffff)), _mm256_set1_epi32 (8192));
    const __m256i quadrant = _mm256_and_si256 (_mm256_srli_epi32 (shifted, 14), _mm256_set1_epi32 (3));
    const __m256 r = _mm256_mul_ps (_mm256_cvtepi32_ps (_mm256_sub_epi32 (_mm256_and_si256 (shifted, _mm256_set1_epi32 (0x3fff)),
                                                                        _mm256_set1_epi32 (8192))),
                                    _mm256_set1_ps (6.28318530717958647692f / 65536.0f));
    const __m256 r2 = _mm256_mul_ps (r, r);
    __m256 s = _mm256_fmadd_ps (r2, _mm256_set1_ps (-1.0f / 5040.0f), _mm256_set1_ps (1.0f / 120.0f));
    s = _mm256_fmadd_ps (r2, s, _mm256_set1_ps (-1.0f / 6.0f));
    s = _mm256_fmadd_ps (r2, s, _mm256_set1_ps (1.0f));
    s = _mm256_mul_ps (r, s);
    __m256 c = _mm256_fmadd_ps (r2, _mm256_set1_ps (1.0f / 40320.0f), _mm256_set1_ps (-1.0f / 720.0f));
    c = _mm256_fmadd_ps (r2, c, _mm256_set1_ps (1.0f / 24.0f));
    c = _mm256_fmadd_ps (r2, c, _mm256_set1_ps (-0.5f));
    c = _mm256_fmadd_ps (r2, c, _mm256_set1_ps (1.0f));
    const __m256 swap = _mm256_castsi256_ps (_mm256_cmpeq_epi32 (_mm256_and_si256 (quadrant, _mm256_set1_epi32 (1)), _mm256_set1_epi32 (1)));
    const __m256 cc = _mm256_blendv_ps (c, s, swap), ss = _mm256_blendv_ps (s, c, swap);
    // Sign bits: cos negative in quadrants 1, 2 ((q + 1) & 2), sin in quadrants 2, 3 (q & 2).
    const __m256i cosSign = _mm256_slli_epi32 (_mm256_and_si256 (_mm256_add_epi32 (quadrant, _mm256_set1_epi32 (1)), _mm256_set1_epi32 (2)), 30);
    const __m256i sinSign = _mm256_slli_epi32 (_mm256_and_si256 (quadrant, _mm256_set1_epi32 (2)), 30);
    cosine = _mm256_xor_ps (cc, _mm256_castsi256_ps (cosSign));
    sine = _mm256_xor_ps (ss, _mm256_castsi256_ps (sinSign));
}

// Eight lanes of fastExp2.
inline __m256 fastExp2 (__m256 x) noexcept
{
    x = _mm256_min_ps (_mm256_max_ps (x, _mm256_set1_ps (-100.0f)), _mm256_set1_ps (100.0f));
    const __m256 n = _mm256_round_ps (x, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    const __m256 f = _mm256_sub_ps (x, n);
    __m256 p = _mm256_set1_ps (0.00015404f);
    p = _mm256_fmadd_ps (p, f, _mm256_set1_ps (0.00133336f));
    p = _mm256_fmadd_ps (p, f, _mm256_set1_ps (0.00961813f));
    p = _mm256_fmadd_ps (p, f, _mm256_set1_ps (0.05550411f));
    p = _mm256_fmadd_ps (p, f, _mm256_set1_ps (0.24022651f));
    p = _mm256_fmadd_ps (p, f, _mm256_set1_ps (0.69314718f));
    p = _mm256_fmadd_ps (p, f, _mm256_set1_ps (1.0f));
    const __m256i e = _mm256_slli_epi32 (_mm256_cvtps_epi32 (n), 23);
    return _mm256_castsi256_ps (_mm256_add_epi32 (_mm256_castps_si256 (p), e));
}
#endif

} // namespace gss::dsp
