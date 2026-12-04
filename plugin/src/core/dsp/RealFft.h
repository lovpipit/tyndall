#pragma once

// Real-input FFT wrapper over pffft (BSD-like licence, SSE / NEON). One object per size and
// per thread: construction allocates, the transforms do not.
//
// Spectrum layout: N/2 + 1 complex bins, bin k at k * sampleRate / N, bins 0 and N/2 purely
// real. forward() is unscaled; inverse() divides by N, so inverse (forward (x)) == x.
//
// pffft needs 16-byte aligned buffers. Aligned caller buffers are used directly; unaligned
// ones (an offset into a ring buffer, say) go through an internal aligned copy, which costs
// about one extra pass over N floats. Use isSimdAligned() / AlignedBuffer to stay on the fast path.

#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>

struct PFFFT_Setup;

namespace gss::dsp
{

inline bool isSimdAligned (const void* p) noexcept
{
    return (reinterpret_cast<std::uintptr_t> (p) & 15u) == 0;
}

// A float array on 64-byte boundaries (fixed size, not resizable).
class AlignedBuffer
{
public:
    explicit AlignedBuffer (std::size_t count);
    float* data() noexcept { return ptr.get(); }
    const float* data() const noexcept { return ptr.get(); }
    std::size_t size() const noexcept { return count; }
    float& operator[] (std::size_t i) noexcept { return ptr[i]; }

private:
    struct Free { void operator() (float* p) const noexcept; };
    std::size_t count;
    std::unique_ptr<float[], Free> ptr;
};

class RealFft
{
public:
    // size must be a power of two between 32 (pffft's real-transform minimum) and 2^24.
    explicit RealFft (int size);
    ~RealFft();
    RealFft (const RealFft&) = delete;
    RealFft& operator= (const RealFft&) = delete;

    int size() const noexcept { return n; }
    int numBins() const noexcept { return n / 2 + 1; }

    void forward (const float* time, std::complex<float>* spectrum) noexcept;
    void inverse (const std::complex<float>* spectrum, float* time) noexcept;

    // pffft's own fast layout (no reordering). Only for element-wise work that does not care
    // where a bin sits (multiplying two spectra, scaling): the layout depends on the SIMD
    // width of the build, so moving bins (the transposition remap) must use forward / inverse.
    // `packed` has size() floats.
    void forwardPacked (const float* time, float* packed) noexcept;
    void inversePacked (const float* packed, float* time) noexcept;

    // Inverse from pffft's ordered real layout: ordered[0] = DC, ordered[1] = Nyquist (real
    // parts), then (re, im) of bins 1 .. n/2 - 1 — a complex spectrum array with the
    // Nyquist real part written over the DC imaginary part. Unscaled: n times inverse().
    void inverseOrderedUnscaled (const float* ordered, float* time) noexcept;

private:
    void release() noexcept;

    int n;
    PFFFT_Setup* setup = nullptr;
    float* work = nullptr;     // n floats, aligned
    float* scratch = nullptr;  // n floats, aligned
    float* staging = nullptr;  // n floats, aligned (for unaligned caller buffers)
};

} // namespace gss::dsp
