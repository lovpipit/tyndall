#pragma once

// IEEE 754 binary16 storage for the slot assets (half the memory of float). Conversion uses
// the F16C instructions when the build targets AVX2 (x86), the processor's own conversions on
// arm64 (every 64-bit ARM has them; the first macOS measurements, 2026-11-16: the grains read
// four halves a sample through the portable path, and that was most of their time), and a
// portable path otherwise. F16C and arm64 round to the nearest, ties to even; the portable
// path rounds ties up (a half's last bit: the tests hold either way).

#include <cstdint>
#include <cstring>

#if defined(__AVX2__) || defined(__F16C__)
  #include <immintrin.h>
  #define GSS_HAVE_F16C 1
#else
  #define GSS_HAVE_F16C 0
#endif
#if ! GSS_HAVE_F16C && defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))
  #include <arm_neon.h>
  #define GSS_HAVE_FP16 1
#else
  #define GSS_HAVE_FP16 0
#endif

namespace gss::dsp
{

using half = std::uint16_t;

// (The portable path: what runs where the processor has no conversion of its own, and what the
// tests hold the processor's against.)
inline half floatToHalfPortable (float value) noexcept
{
    std::uint32_t bits;
    std::memcpy (&bits, &value, sizeof bits);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const std::int32_t exponent = static_cast<std::int32_t> ((bits >> 23) & 0xffu) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7fffffu;
    if (((bits >> 23) & 0xffu) == 0xffu)  // inf / nan
        return static_cast<half> (sign | 0x7c00u | (mantissa != 0 ? 0x200u : 0u));
    if (exponent >= 31)
        return static_cast<half> (sign | 0x7c00u);
    if (exponent <= 0)
    {
        if (exponent < -10)
            return static_cast<half> (sign);
        mantissa |= 0x800000u;
        const std::uint32_t shift = static_cast<std::uint32_t> (14 - exponent);
        std::uint32_t result = mantissa >> shift;
        if ((mantissa >> (shift - 1)) & 1u)  // round half up
            ++result;
        return static_cast<half> (sign | result);
    }
    std::uint32_t result = sign | (static_cast<std::uint32_t> (exponent) << 10) | (mantissa >> 13);
    if (mantissa & 0x1000u)
        ++result;  // may carry into the exponent, which is the correct rounding
    return static_cast<half> (result);
}

inline half floatToHalf (float value) noexcept
{
#if GSS_HAVE_F16C
    return static_cast<half> (_mm_cvtsi128_si32 (_mm_cvtps_ph (_mm_set_ss (value), _MM_FROUND_TO_NEAREST_INT)));
#elif GSS_HAVE_FP16
    const __fp16 narrow = static_cast<__fp16> (value);
    half bits;
    std::memcpy (&bits, &narrow, sizeof bits);
    return bits;
#else
    return floatToHalfPortable (value);
#endif
}

// (The portable path: what runs where the processor has no conversion of its own, and what the
// tests hold the processor's against.)
inline float halfToFloatPortable (half value) noexcept
{
    const std::uint32_t sign = static_cast<std::uint32_t> (value & 0x8000u) << 16;
    std::uint32_t exponent = (value >> 10) & 0x1fu;
    std::uint32_t mantissa = value & 0x3ffu;
    std::uint32_t bits;
    if (exponent == 0)
    {
        if (mantissa == 0)
            bits = sign;
        else
        {
            exponent = 1;
            while ((mantissa & 0x400u) == 0)
            {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x3ffu;
            bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
        }
    }
    else if (exponent == 31)
        bits = sign | 0x7f800000u | (mantissa << 13);
    else
        bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
    float out;
    std::memcpy (&out, &bits, sizeof out);
    return out;
}

inline float halfToFloat (half value) noexcept
{
#if GSS_HAVE_F16C
    return _mm_cvtss_f32 (_mm_cvtph_ps (_mm_cvtsi32_si128 (value)));
#elif GSS_HAVE_FP16
    __fp16 narrow;
    std::memcpy (&narrow, &value, sizeof narrow);
    return static_cast<float> (narrow);
#else
    return halfToFloatPortable (value);
#endif
}

// Converts 8 halves to floats (F16C) or one by one.
inline void halfToFloat8 (const half* in, float* out) noexcept
{
#if GSS_HAVE_F16C
    _mm256_storeu_ps (out, _mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (in))));
#elif GSS_HAVE_FP16
    vst1q_f32 (out, vcvt_f32_f16 (vreinterpret_f16_u16 (vld1_u16 (in))));
    vst1q_f32 (out + 4, vcvt_f32_f16 (vreinterpret_f16_u16 (vld1_u16 (in + 4))));
#else
    for (int i = 0; i < 8; ++i)
        out[i] = halfToFloat (in[i]);
#endif
}

} // namespace gss::dsp
