#pragma once

// A look-ahead brickwall limiter, the two channels linked (PRODUCT_SPEC §18.6, 2026-11-06).
//
// Each sample's need is the gain that keeps it at the ceiling (1 below it). The gain applied to a
// sample is the mean, over the last `length` samples, of a held need: the least need of the last
// `length` samples, coming back up with the release once nothing needs it. Every held need in that
// mean is no more than the need of the sample `length - 1` ago, so that sample, delayed by
// `length - 1`, never goes over the ceiling; the gain falls in a straight line over `length`
// samples before a peak (the look-ahead), with no click. A last clamp at the ceiling only catches
// rounding (overshoots() counts the samples it had to take down by more than that: none, if the
// windows line up). Below the ceiling the output is the input exactly, delayed. A sample that is
// not finite goes in as 0 (none reaches the host).
//
// The delay (latency()) is the same with the limiter active or not, so turning it on or off does
// not move the sound in time. A change of length starts afresh (the delay line emptied: a short
// gap, as when Low latency is switched). prepare() allocates; everything else is real-time safe.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gss::dsp
{

class BrickwallLimiter
{
public:
    // Room for a look-ahead of up to maxLength samples (at least 1).
    void prepare (int maxLength)
    {
        capacity = std::max (1, maxLength);
        delayLeft.assign (static_cast<std::size_t> (capacity), 0.0f);
        delayRight.assign (static_cast<std::size_t> (capacity), 0.0f);
        box.assign (static_cast<std::size_t> (capacity), 1.0);
        dequeIndex.assign (static_cast<std::size_t> (capacity) + 2, 0);  // (at most `length` held, and a free slot)
        dequeNeed.assign (static_cast<std::size_t> (capacity) + 2, 1.0f);
        length = std::min (length, capacity);
        reset();
    }

    // The look-ahead in samples, 1 .. the prepared maximum (1: none, the gain acts at once); a
    // change starts afresh (reset).
    void setLength (int samples) noexcept
    {
        const int wanted = std::clamp (samples, 1, capacity);
        if (wanted != length)
        {
            length = wanted;
            reset();
        }
    }

    int getLength() const noexcept { return length; }
    int latency() const noexcept { return length - 1; }
    // Samples the last clamp took down by more than rounding (for tests: it should stay 0).
    std::int64_t overshoots() const noexcept { return overshootCount; }

    void setCeiling (float linear) noexcept { ceiling = std::max (1.0e-6f, linear); }
    float getCeiling() const noexcept { return ceiling; }

    // The time constant the gain comes back up with once nothing needs it.
    void setRelease (double seconds, double sampleRate) noexcept
    {
        release = 1.0 - std::exp (-1.0 / std::max (1.0, seconds * sampleRate));
    }

    void reset() noexcept
    {
        std::fill (delayLeft.begin(), delayLeft.end(), 0.0f);
        std::fill (delayRight.begin(), delayRight.end(), 0.0f);
        std::fill (box.begin(), box.end(), 1.0);
        boxSum = static_cast<double> (length);
        boxPos = delayPos = 0;
        dequeHead = dequeTail = 0;
        held = 1.0;
        now = 0;
        overshootCount = 0;
    }

    // In place: the input delayed by latency(), times the gain if active. Returns the least gain of
    // the block (1: nothing taken off), for a meter (none shown yet).
    float process (float* left, float* right, int count, bool active) noexcept
    {
        float least = 1.0f;
        const std::size_t slots = dequeNeed.size();
        const int delay = length - 1;
        const float rounding = ceiling * 1.000001f;
        for (int i = 0; i < count; ++i)
        {
            const float l = std::isfinite (left[i]) ? left[i] : 0.0f, r = std::isfinite (right[i]) ? right[i] : 0.0f;
            const float level = std::max (std::abs (l), std::abs (r));
            const float need = level > ceiling ? ceiling / level : 1.0f;
            // The least need of the last `length` samples (a deque of rising needs): out with what
            // has left the window, out with what this need is under, in with this one.
            while (dequeHead != dequeTail && dequeIndex[dequeHead] <= now - length)
                dequeHead = dequeHead + 1 == slots ? 0 : dequeHead + 1;
            while (dequeTail != dequeHead && dequeNeed[dequeTail == 0 ? slots - 1 : dequeTail - 1] >= need)
                dequeTail = dequeTail == 0 ? slots - 1 : dequeTail - 1;
            dequeIndex[dequeTail] = now;
            dequeNeed[dequeTail] = need;
            dequeTail = dequeTail + 1 == slots ? 0 : dequeTail + 1;
            const double hold = dequeNeed[dequeHead];
            held = hold < held ? hold : held + (hold - held) * release;
            // Its mean over the last `length` samples.
            boxSum += held - box[static_cast<std::size_t> (boxPos)];
            box[static_cast<std::size_t> (boxPos)] = held;
            boxPos = boxPos + 1 == length ? 0 : boxPos + 1;
            const float gain = static_cast<float> (std::min (1.0, boxSum / length));
            ++now;
            // The input delayed by length - 1.
            float dl = l, dr = r;
            if (delay > 0)
            {
                dl = delayLeft[static_cast<std::size_t> (delayPos)];
                dr = delayRight[static_cast<std::size_t> (delayPos)];
                delayLeft[static_cast<std::size_t> (delayPos)] = l;
                delayRight[static_cast<std::size_t> (delayPos)] = r;
                delayPos = delayPos + 1 == delay ? 0 : delayPos + 1;
            }
            if (active)
            {
                dl *= gain;
                dr *= gain;
                if (std::abs (dl) > rounding || std::abs (dr) > rounding)
                    ++overshootCount;
                dl = std::clamp (dl, -ceiling, ceiling);
                dr = std::clamp (dr, -ceiling, ceiling);
                least = std::min (least, gain);
            }
            left[i] = dl;
            right[i] = dr;
        }
        return least;
    }

private:
    int capacity = 1, length = 1;
    float ceiling = 1.0f;
    double release = 1.0;
    std::vector<float> delayLeft, delayRight;
    std::vector<double> box;
    double boxSum = 1.0, held = 1.0;
    int boxPos = 0, delayPos = 0;
    std::vector<std::int64_t> dequeIndex;
    std::vector<float> dequeNeed;
    std::size_t dequeHead = 0, dequeTail = 0;
    std::int64_t now = 0;
    std::int64_t overshootCount = 0;
};

} // namespace gss::dsp
