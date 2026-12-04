#pragma once

// The attacks tuned (2026-11-26, Tune noise; see core/engine/NoiseTune.h): a voice's attacks
// (played from the sample, never moved) through a bank of narrow band-passes, one on every note of
// a set of pitch classes from 82 Hz (E2) to 12.5 kHz (G9): each attack rings on those notes.
// Out = (1 - s) x in + s x makeUp x the bank; the bank made up so that white noise over the whole
// band comes out about as loud (at most +15.6 dB). The strength glides over 10 ms; a band whose note
// changes starts from rest (the glass's lesson: no old note's ring moved under a new one).
// A silent block once the ring has died away costs nothing. Real-time safe throughout; double
// precision (the low bands in tune at high rates).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gss::dsp
{

class AttackTune
{
public:
    static constexpr int maxBands = 96;  // (every pitch class from E2 to G9: 88)
    static constexpr double q = 40.0;
    static constexpr int lowestNote = 40, highestNote = 127;

    void prepare (double rate) noexcept
    {
        sampleRate = rate > 0.0 && std::isfinite (rate) ? rate : 48000.0;
        numBands = 0;
        pcsNow = 0;
        now = target = 0.0f;
        reset();
    }

    void reset() noexcept
    {
        for (Band& b : bands)
            b.z1[0] = b.z1[1] = b.z2[0] = b.z2[1] = 0.0;
        ringing = false;
    }

    // The strength set at once (a note's start: no glide from the voice's last note).
    void snap() noexcept { now = target; }

    // How strongly, on which notes (bits, C = bit 0). Real-time safe.
    void set (float strength, std::uint16_t pcs) noexcept
    {
        target = std::isfinite (strength) ? std::clamp (strength, 0.0f, 1.0f) : 0.0f;
        pcs = static_cast<std::uint16_t> (pcs & 0x0fffu);
        if (pcs == pcsNow)
            return;
        pcsNow = pcs;
        std::array<Band, maxBands> old = bands;
        const int had = numBands;
        numBands = 0;
        double width = 0.0;
        for (int note = lowestNote; note <= highestNote && numBands < maxBands; ++note)
        {
            if (((pcs >> (note % 12)) & 1u) == 0u)
                continue;
            const double hz = 440.0 * std::exp2 ((note - 69) / 12.0);
            if (hz >= 0.45 * sampleRate)
                break;
            Band b;
            const double w0 = 2.0 * 3.14159265358979323846 * hz / sampleRate, alpha = std::sin (w0) / (2.0 * q), a0 = 1.0 + alpha;
            b.b0 = alpha / a0;
            b.a1 = -2.0 * std::cos (w0) / a0;
            b.a2 = (1.0 - alpha) / a0;
            b.note = note;
            for (int i = 0; i < had; ++i)
                if (old[static_cast<std::size_t> (i)].note == note)
                {
                    for (int c = 0; c < 2; ++c)
                    {
                        b.z1[c] = old[static_cast<std::size_t> (i)].z1[c];
                        b.z2[c] = old[static_cast<std::size_t> (i)].z2[c];
                    }
                    break;
                }
            bands[static_cast<std::size_t> (numBands++)] = b;
            width += 3.14159265358979323846 * hz / (2.0 * q);  // (a band's noise bandwidth)
        }
        makeUp = width > 0.0 ? static_cast<float> (std::clamp (std::sqrt (0.5 * sampleRate / width), 1.0, 6.0)) : 1.0f;
    }

    bool idle() const noexcept { return now <= 0.0f && target <= 0.0f; }

    // In place, both channels.
    void process (float* left, float* right, int count) noexcept
    {
        if (count <= 0)
            return;
        if (idle() || numBands == 0)
        {
            if (now > 0.0f || target > 0.0f)
                now = target;  // (no notes: nothing to ring)
            return;
        }
        // (silence in, the ring died away: silence out, as it is)
        bool silent = true;
        for (int i = 0; i < count && silent; ++i)
            silent = (left == nullptr || left[i] == 0.0f) && (right == nullptr || right[i] == 0.0f);
        if (silent && ! ringing)
        {
            now = target;
            return;
        }
        const float step = 1.0f / static_cast<float> (std::max (1.0, 0.01 * sampleRate));
        float* io[2] { left, right };
        float loudest = 0.0f;
        for (int i = 0; i < count; ++i)
        {
            now = now < target ? std::min (target, now + step) : std::max (target, now - step);
            for (int c = 0; c < 2; ++c)
            {
                if (io[c] == nullptr)
                    continue;
                const double x = io[c][i];
                double y = 0.0;
                for (int k = 0; k < numBands; ++k)
                {
                    Band& b = bands[static_cast<std::size_t> (k)];
                    // (transposed direct form II: b1 = 0, b2 = -b0)
                    const double out = b.b0 * x + b.z1[c];
                    b.z1[c] = -b.a1 * out + b.z2[c];
                    b.z2[c] = -b.b0 * x - b.a2 * out;
                    y += out;
                }
                io[c][i] = static_cast<float> ((1.0 - now) * x + now * makeUp * y);
                loudest = std::max (loudest, std::abs (static_cast<float> (y)));
            }
        }
        ringing = ! silent || loudest > 1.0e-7f;  // (about -140 dB)
        if (idle())
            reset();
    }

private:
    struct Band
    {
        double b0 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1[2] {}, z2[2] {};
        int note = -1;
    };
    std::array<Band, maxBands> bands {};
    int numBands = 0;
    double sampleRate = 48000.0;
    std::uint16_t pcsNow = 0;
    float now = 0.0f, target = 0.0f, makeUp = 1.0f;
    bool ringing = false;  // (the bands' ring still above silence)
};

} // namespace gss::dsp
