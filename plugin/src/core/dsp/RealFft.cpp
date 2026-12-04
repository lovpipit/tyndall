#include "core/dsp/RealFft.h"

#include <pffft.h>

#include <cstring>
#include <new>
#include <stdexcept>

namespace gss::dsp
{

AlignedBuffer::AlignedBuffer (std::size_t size)
    : count (size), ptr (static_cast<float*> (pffft_aligned_malloc (sizeof (float) * (size > 0 ? size : 1))))
{
    if (ptr == nullptr)
        throw std::bad_alloc();
    std::memset (ptr.get(), 0, sizeof (float) * size);
}

void AlignedBuffer::Free::operator() (float* p) const noexcept
{
    pffft_aligned_free (p);
}

RealFft::RealFft (int size) : n (size)
{
    if (size < 32 || size > (1 << 24) || (size & (size - 1)) != 0)
        throw std::invalid_argument ("RealFft size must be a power of two between 32 and 2^24");
    setup = pffft_new_setup (size, PFFFT_REAL);
    const auto bytes = sizeof (float) * static_cast<std::size_t> (size);
    work = static_cast<float*> (pffft_aligned_malloc (bytes));
    scratch = static_cast<float*> (pffft_aligned_malloc (bytes));
    staging = static_cast<float*> (pffft_aligned_malloc (bytes));
    if (setup == nullptr || work == nullptr || scratch == nullptr || staging == nullptr)
    {
        release();
        throw std::bad_alloc();
    }
}

RealFft::~RealFft()
{
    release();
}

void RealFft::release() noexcept
{
    if (setup != nullptr)
        pffft_destroy_setup (setup);
    pffft_aligned_free (work);
    pffft_aligned_free (scratch);
    pffft_aligned_free (staging);
    setup = nullptr;
    work = scratch = staging = nullptr;
}

void RealFft::forward (const float* time, std::complex<float>* spectrum) noexcept
{
    const auto bytes = sizeof (float) * static_cast<std::size_t> (n);
    if (! isSimdAligned (time))
    {
        std::memcpy (staging, time, bytes);
        time = staging;
    }
    // Ordered output: [DC, Nyquist, re1, im1, re2, im2, ...].
    pffft_transform_ordered (setup, time, scratch, work, PFFFT_FORWARD);
    const int half = n / 2;
    spectrum[0] = { scratch[0], 0.0f };
    spectrum[half] = { scratch[1], 0.0f };
    std::memcpy (reinterpret_cast<float*> (spectrum + 1), scratch + 2, sizeof (float) * static_cast<std::size_t> (n - 2));
}

void RealFft::inverse (const std::complex<float>* spectrum, float* time) noexcept
{
    const int half = n / 2;
    const float scale = 1.0f / static_cast<float> (n);
    // Pack and scale in one pass; the imaginary parts of DC and Nyquist are ignored.
    scratch[0] = spectrum[0].real() * scale;
    scratch[1] = spectrum[half].real() * scale;
    const float* in = reinterpret_cast<const float*> (spectrum + 1);
    for (int i = 0; i < n - 2; ++i)
        scratch[i + 2] = in[i] * scale;
    float* out = isSimdAligned (time) ? time : staging;
    pffft_transform_ordered (setup, scratch, out, work, PFFFT_BACKWARD);
    if (out != time)
        std::memcpy (time, out, sizeof (float) * static_cast<std::size_t> (n));
}

void RealFft::forwardPacked (const float* time, float* packed) noexcept
{
    const auto bytes = sizeof (float) * static_cast<std::size_t> (n);
    if (! isSimdAligned (time))
    {
        std::memcpy (staging, time, bytes);
        time = staging;
    }
    float* out = isSimdAligned (packed) ? packed : scratch;
    pffft_transform (setup, time, out, work, PFFFT_FORWARD);
    if (out != packed)
        std::memcpy (packed, out, bytes);
}

void RealFft::inverseOrderedUnscaled (const float* ordered, float* time) noexcept
{
    const auto bytes = sizeof (float) * static_cast<std::size_t> (n);
    if (! isSimdAligned (ordered))
    {
        std::memcpy (scratch, ordered, bytes);
        ordered = scratch;
    }
    float* out = isSimdAligned (time) ? time : staging;
    pffft_transform_ordered (setup, ordered, out, work, PFFFT_BACKWARD);
    if (out != time)
        std::memcpy (time, out, bytes);
}

void RealFft::inversePacked (const float* packed, float* time) noexcept
{
    const auto bytes = sizeof (float) * static_cast<std::size_t> (n);
    if (! isSimdAligned (packed))
    {
        std::memcpy (scratch, packed, bytes);
        packed = scratch;
    }
    float* out = isSimdAligned (time) ? time : staging;
    pffft_transform (setup, packed, out, work, PFFFT_BACKWARD);
    const float scale = 1.0f / static_cast<float> (n);
    for (int i = 0; i < n; ++i)
        time[i] = out[i] * scale;
}

} // namespace gss::dsp
