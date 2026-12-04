#include "core/dsp/GlassTypes.h"

#include <algorithm>
#include <cmath>

namespace gss::dsp
{
namespace
{
constexpr double pi = 3.14159265358979323846;
// The talking glass's vowels, in the order spoken: a i u e o (formants, Hz).
constexpr double vowels[5][3] { { 800.0, 1150.0, 2900.0 }, { 270.0, 2140.0, 2950.0 }, { 325.0, 700.0, 2530.0 }, { 400.0, 1600.0, 2700.0 }, { 450.0, 800.0, 2830.0 } };
constexpr double talkWidths[3] { 90.0, 110.0, 150.0 };
constexpr double talkGains[3] { 1.0, 0.8, 0.5 };

std::uint64_t nextRandom (std::uint64_t& state) noexcept
{
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
double unit (std::uint64_t& state) noexcept { return static_cast<double> (nextRandom (state) >> 11) * (1.0 / 9007199254740992.0); }

// The key's notes (Hz, rising) into `out` (its room made beforehand: no allocation).
void keyNotes (const Key& key, std::vector<float>& out) noexcept
{
    out.clear();
    for (int m = 12; m < 128; ++m)
        if (degreeIndex (m % 12, key) >= 0 && out.size() < out.capacity())
            out.push_back (static_cast<float> (440.0 * std::pow (2.0, (m - 69) / 12.0)));
}
float nearestNote (const std::vector<float>& notes, double hz) noexcept
{
    if (notes.empty())
        return static_cast<float> (hz);
    const auto it = std::lower_bound (notes.begin(), notes.end(), static_cast<float> (hz));
    if (it == notes.begin())
        return *it;
    if (it == notes.end())
        return notes.back();
    return hz - *(it - 1) < *it - hz ? *(it - 1) : *it;
}
int windowSize (int base, int sampleRate) noexcept
{
    int size = base;
    while (static_cast<double> (size) * 48000.0 < static_cast<double> (sampleRate) * base * 0.75 && size < base * 8)  // (the size follows the rate)
        size *= 2;
    return size;
}
} // namespace

// ---------------------------------------------------------------------------------------------- talk

void TalkGlass::prepare (int rate) noexcept
{
    sampleRate = std::max (8000, rate);
    reset();
}

void TalkGlass::reset() noexcept
{
    for (Band& b : bands)
        for (int c = 0; c < 2; ++c)
            b.z1[c] = b.z2[c] = 0.0;
    inPower = outPower = 0.0;
    follow = 1.0 / (0.3 * sampleRate);
    level = 1.0f;
    quiet = true;
    silent = 0;
    untilCoefficients = 0;
}

void TalkGlass::coefficients (double beat, float tone) noexcept
{
    const double perBeat = tone < 1.0f / 3.0f ? 1.0 : tone < 2.0f / 3.0f ? 2.0 : 4.0;
    const double at = std::max (0.0, beat) * perBeat;
    const auto i = static_cast<std::int64_t> (std::floor (at));
    double glide = std::min (1.0, (at - static_cast<double> (i)) / 0.35);
    glide = glide * glide * (3.0 - 2.0 * glide);
    const double* now = vowels[i % 5];
    const double* before = vowels[(i + 4) % 5];
    for (int k = 0; k < 3; ++k)
    {
        const double hz = std::min (before[k] + (now[k] - before[k]) * glide, 0.45 * sampleRate);
        const double w0 = 2.0 * pi * hz / sampleRate, q = hz / talkWidths[k];
        const double alpha = std::sin (w0) / (2.0 * q), a0 = 1.0 + alpha;
        Band& b = bands[static_cast<std::size_t> (k)];
        b.b0 = alpha / a0;
        b.b2 = -alpha / a0;
        b.a1 = -2.0 * std::cos (w0) / a0;
        b.a2 = (1.0 - alpha) / a0;
        b.gain = talkGains[k];
    }
}

void TalkGlass::process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count, double beats, double beatSamples,
                         float tone) noexcept
{
    const bool any = inLeft != nullptr && inRight != nullptr;
    if (quiet && ! any)
        return;
    const float* in[2] { inLeft, inRight };
    float* out[2] { outLeft, outRight };
    const double perSample = beatSamples > 0.0 ? 1.0 / beatSamples : 0.0;
    bool heard = false;
    {
        for (int i = 0; i < count; ++i)
        {
            if (--untilCoefficients < 0)
            {
                coefficients (beats + i * perSample, tone);
                untilCoefficients = 31;
            }
            double inNow = 0.0, outNow = 0.0;
            double y[2] {};
            for (int c = 0; c < 2; ++c)
            {
                const double x = any ? static_cast<double> (in[c][i]) : 0.0;
                double sum = 0.01 * x;  // (a little of what goes in: a pane, not a filter)
                for (Band& b : bands)
                {
                    const double v = b.b0 * x + b.z1[c];
                    b.z1[c] = -b.a1 * v + b.z2[c];
                    b.z2[c] = b.b2 * x - b.a2 * v;
                    sum += b.gain * v;
                }
                y[c] = sum;
                inNow += x * x;
                outNow += sum * sum;
            }
            inPower += (inNow - inPower) * follow;
            outPower += (outNow - outPower) * follow;
            const auto target = static_cast<float> (std::clamp (std::sqrt (inPower / std::max (outPower, 1e-24)), 1.0, 8.0));
            level += (target - level) * 0.001f;
            for (int c = 0; c < 2; ++c)
                out[c][i] += static_cast<float> (y[c]) * level;
            heard = heard || std::abs (y[0]) + std::abs (y[1]) > 1e-7;
        }
    }
    if (any || heard)
    {
        quiet = false;
        silent = 0;
    }
    else if ((silent += count) > sampleRate)
    {
        reset();
    }
}

// ---------------------------------------------------------------------------------------------- frost

FrostGlass::FrostGlass() = default;
FrostGlass::~FrostGlass() = default;

void FrostGlass::prepare (int rate)
{
    sampleRate = std::max (8000, rate);
    n = windowSize (2048, sampleRate);
    hop = n / 4;
    bins = n / 2 + 1;
    fft = std::make_unique<RealFft> (n);
    window.assign (static_cast<std::size_t> (n), 0.0f);
    for (int i = 0; i < n; ++i)
        window[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (2.0 * pi * i / n));
    for (int c = 0; c < 2; ++c)
    {
        timeIn[c].assign (static_cast<std::size_t> (n), 0.0f);
        ola[c].assign (static_cast<std::size_t> (n), 0.0f);
        ghost[c].assign (static_cast<std::size_t> (bins), 0.0f);
    }
    timeOut.assign (static_cast<std::size_t> (n), 0.0f);
    blurred.assign (static_cast<std::size_t> (bins), 0.0f);
    moved.assign (static_cast<std::size_t> (bins), 0.0f);
    spec.assign (static_cast<std::size_t> (bins), {});
    toBin.assign (static_cast<std::size_t> (bins), 0);
    for (int b = 0; b < bins; ++b)
        toBin[static_cast<std::size_t> (b)] = b;
    notes.reserve (128);
    toneSetting = -1.0f;
    setSettings (0.5f, false, Key {});
    reset();
}

void FrostGlass::reset() noexcept
{
    for (int c = 0; c < 2; ++c)
    {
        std::fill (timeIn[c].begin(), timeIn[c].end(), 0.0f);
        std::fill (ola[c].begin(), ola[c].end(), 0.0f);
        std::fill (ghost[c].begin(), ghost[c].end(), 0.0f);
    }
    filled = 0;
    silentHops = 0;
    hopInput = false;
    quiet = true;
    rng = 0x5eed;  // (as fresh)
}

void FrostGlass::setSettings (float tone, bool inKey, const Key& key) noexcept
{
    tone = std::isfinite (tone) ? std::clamp (tone, 0.0f, 1.0f) : 0.5f;
    if (tone != toneSetting)
    {
        toneSetting = tone;
        const double seconds = 0.1 * std::pow (10.0, static_cast<double> (tone));  // (0.1 .. 1 s; 0.5: 0.32 s)
        decay = static_cast<float> (std::exp (-2.0 * static_cast<double> (hop) / (seconds * sampleRate)));  // (power: twice the amplitude's rate)
        rise = static_cast<float> (1.0 - std::exp (-static_cast<double> (hop) / (0.04 * sampleRate)));
    }
    if (inKey != inKeySetting || ! (key.rootPc == keySetting.rootPc && key.mode == keySetting.mode))
    {
        inKeySetting = inKey;
        keySetting = key;
        keyNotes (key, notes);
        for (int b = 0; b < bins; ++b)
        {
            const double hz = static_cast<double> (b) * sampleRate / n;
            int to = b;
            if (inKey && hz >= 60.0 && hz <= 8000.0)
                to = std::clamp (static_cast<int> (std::lround (nearestNote (notes, hz) * n / sampleRate)), 0, bins - 1);
            toBin[static_cast<std::size_t> (b)] = to;
        }
    }
}

float FrostGlass::random() noexcept { return static_cast<float> (unit (rng)); }

void FrostGlass::frame() noexcept
{
    bool ringing = false;
    for (int c = 0; c < 2; ++c)
    {
        for (int i = 0; i < n; ++i)
            timeOut[static_cast<std::size_t> (i)] = timeIn[c][static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)];
        fft->forward (timeOut.data(), spec.data());
        // Its power blurred a bin either way; the ghost rises to it (40 ms) and dies (the tone).
        for (int b = 0; b < bins; ++b)
        {
            const auto i = static_cast<std::size_t> (b);
            const float here = std::norm (spec[i]);
            const float lo = b > 0 ? std::norm (spec[i - 1]) : here, hi = b + 1 < bins ? std::norm (spec[i + 1]) : here;
            blurred[i] = (lo + here + hi) / 3.0f;
        }
        float* g = ghost[c].data();
        float most = 0.0f;
        for (int b = 0; b < bins; ++b)
        {
            const auto i = static_cast<std::size_t> (b);
            g[i] = blurred[i] > g[i] ? g[i] + (blurred[i] - g[i]) * rise : g[i] * decay;
            most = std::max (most, g[i]);
        }
        ringing = ringing || most > 1.0e-6f;  // (a bin's power: some 90 dB under full scale)
        const float* power = g;
        if (inKeySetting)
        {
            std::fill (moved.begin(), moved.end(), 0.0f);
            for (int b = 0; b < bins; ++b)
            {
                const auto i = static_cast<std::size_t> (b);
                moved[static_cast<std::size_t> (toBin[i])] += 0.85f * g[i];
                moved[i] += 0.15f * g[i];
            }
            power = moved.data();
        }
        // Random phases (each channel its own: wider), 0.7 of the ghost's level.
        for (int b = 0; b < bins; ++b)
        {
            const auto i = static_cast<std::size_t> (b);
            const float angle = static_cast<float> (2.0 * pi) * random();
            spec[i] = std::polar (0.7f * std::sqrt (power[i]), angle);
        }
        spec[0] = {};
        spec[static_cast<std::size_t> (bins - 1)] = {};
        fft->inverse (spec.data(), timeOut.data());
        // (Hann x Hann at a quarter of the window overlaps to 1.5)
        float* o = ola[c].data();
        for (int i = 0; i < n; ++i)
            o[i] += timeOut[static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)] / 1.5f;
    }
    silentHops = hopInput ? 0 : silentHops + 1;
    hopInput = false;
    if (! ringing && silentHops > n / hop)
        reset();
}

void FrostGlass::process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept
{
    if (fft == nullptr)
        return;
    const float* in[2] { inLeft, inRight };
    float* out[2] { outLeft, outRight };
    for (int done = 0; done < count;)
    {
        const int take = std::min (count - done, hop - filled);
        bool any = false;
        for (int c = 0; c < 2 && ! any; ++c)
            for (int i = 0; i < take && ! any; ++i)
                any = in[c] != nullptr && std::abs (in[c][done + i]) > 1.0e-9f;
        if (quiet && ! any)
        {
            done += take;
            filled = 0;
            continue;
        }
        if (any)
        {
            quiet = false;
            hopInput = true;
        }
        for (int c = 0; c < 2; ++c)
        {
            float* t = timeIn[c].data() + (n - hop) + filled;
            const float* o = ola[c].data() + filled;
            for (int i = 0; i < take; ++i)
            {
                t[i] = in[c] != nullptr ? in[c][done + i] : 0.0f;
                out[c][done + i] += o[i];
            }
        }
        filled += take;
        done += take;
        if (filled == hop)
        {
            filled = 0;
            for (int c = 0; c < 2; ++c)
            {
                std::move (ola[c].begin() + hop, ola[c].end(), ola[c].begin());
                std::fill (ola[c].end() - hop, ola[c].end(), 0.0f);
            }
            if (! quiet)
                frame();  // (the whole window, its newest hop at its end)
            for (int c = 0; c < 2; ++c)
                std::move (timeIn[c].begin() + hop, timeIn[c].end(), timeIn[c].begin());
        }
    }
}

// ---------------------------------------------------------------------------------------------- shatter

void ShatterGlass::prepare (int rate)
{
    sampleRate = std::max (8000, rate);
    size = 1;
    while (size < sampleRate)  // (a second: shards thrown up to 0.6 s, reading up to 80 ms of it)
        size *= 2;
    for (auto& b : buffer)
        b.assign (static_cast<std::size_t> (size), 0.0f);
    reset();
}

void ShatterGlass::reset() noexcept
{
    for (auto& b : buffer)
        std::fill (b.begin(), b.end(), 0.0f);
    for (Shard& s : shards)
        s = Shard {};
    written = 0;
    untilNext = 0.0;
    follow = 0.0;
    quiet = true;
    silent = 0;
    rng = 0x5ad;  // (as fresh)
}

double ShatterGlass::uniform() noexcept { return unit (rng); }

void ShatterGlass::process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count, float tone) noexcept
{
    const bool any = inLeft != nullptr && inRight != nullptr;
    if (quiet && ! any)
        return;
    tone = std::isfinite (tone) ? std::clamp (tone, 0.0f, 1.0f) : 0.5f;
    const double furthest = (0.05 + 0.55 * static_cast<double> (tone)) * sampleRate;
    const double near = 0.02 * sampleRate;
    const double rate = 40.0 / sampleRate;  // (shards a second, while something comes in)
    const double a = std::exp (-1.0 / (0.05 * sampleRate));
    const auto mask = static_cast<std::size_t> (size - 1);
    bool active = false;
    for (int i = 0; i < count; ++i)
    {
        const float l = any ? inLeft[i] : 0.0f, r = any ? inRight[i] : 0.0f;
        buffer[0][static_cast<std::size_t> (written) & mask] = l;
        buffer[1][static_cast<std::size_t> (written) & mask] = r;
        follow = follow * a + (static_cast<double> (l) * l + static_cast<double> (r) * r) * (1.0 - a);
        ++written;
        if (follow > 1.0e-10 && (untilNext -= 1.0) <= 0.0)
        {
            untilNext = -std::log (1.0 - uniform()) / rate;
            for (Shard& s : shards)
                if (s.left == 0)
                {
                    const int length = static_cast<int> ((0.015 + 0.025 * uniform()) * sampleRate);
                    const double kind = uniform(), pan = uniform() * 2.0 - 1.0, db = uniform() * 8.0 - 4.0;
                    const bool octave = kind < 0.2, reversed = ! octave && kind < 0.65;
                    const double delay = std::max (near + (furthest - near) * uniform(), 2.0 * length + 4.0);
                    s.length = s.left = length;
                    s.at = 0;
                    s.step = octave ? 2.0 : reversed ? -1.0 : 1.0;
                    s.from = static_cast<double> (written) - delay + (reversed ? length - 1 : 0);
                    const double angle = (pan + 1.0) * pi / 4.0, gain = 0.7 * std::pow (10.0, db / 20.0) * std::sqrt (2.0);
                    s.gainL = static_cast<float> (gain * std::cos (angle));
                    s.gainR = static_cast<float> (gain * std::sin (angle));
                    s.edge = std::max (2, static_cast<int> (0.0015 * sampleRate));
                    break;
                }
        }
        float ol = 0.0f, orr = 0.0f;
        for (Shard& s : shards)
            if (s.left > 0)
            {
                const auto at = static_cast<std::size_t> (static_cast<std::int64_t> (s.from + s.at * s.step)) & mask;
                const float edge = std::min ({ 1.0f, static_cast<float> (s.at + 1) / s.edge, static_cast<float> (s.left) / s.edge });
                ol += buffer[0][at] * s.gainL * edge;
                orr += buffer[1][at] * s.gainR * edge;
                ++s.at;
                --s.left;
                active = true;
            }
        outLeft[i] += ol;
        outRight[i] += orr;
    }
    if (any || active)
    {
        quiet = false;
        silent = 0;
    }
    else if ((silent += count) > size)
        reset();
}

// ---------------------------------------------------------------------------------------------- shift

void ShiftGlass::prepare (int rate)
{
    sampleRate = std::max (8000, rate);
    // (Olli Niemitalo's allpass pair: 90 degrees apart over 20 Hz .. half the rate less 20 Hz)
    constexpr double re[4] { 0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737 };
    constexpr double im[4] { 0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278 };
    for (Hilbert& h : hilbert)
        for (int k = 0; k < 4; ++k)
        {
            h.re[static_cast<std::size_t> (k)].a = re[k] * re[k];
            h.im[static_cast<std::size_t> (k)].a = im[k] * im[k];
        }
    n = windowSize (4096, sampleRate);
    hop = n / 8;
    bins = n / 2 + 1;
    fft = std::make_unique<RealFft> (n);
    window.assign (static_cast<std::size_t> (n), 0.0f);
    for (int i = 0; i < n; ++i)
        window[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (2.0 * pi * i / n));
    for (int c = 0; c < 2; ++c)
    {
        timeIn[c].assign (static_cast<std::size_t> (n), 0.0f);
        ola[c].assign (static_cast<std::size_t> (n), 0.0f);
        wet[c].assign (static_cast<std::size_t> (std::max (1, hop)), 0.0f);
    }
    timeOut.assign (static_cast<std::size_t> (n), 0.0f);
    mag.assign (static_cast<std::size_t> (bins), 0.0f);
    spec.assign (static_cast<std::size_t> (bins), {});
    moved.assign (static_cast<std::size_t> (bins), {});
    notesHz.reserve (128);
    reset();
}

void ShiftGlass::reset() noexcept
{
    for (Hilbert& h : hilbert)
    {
        for (auto* chain : { &h.re, &h.im })
            for (Allpass& a : *chain)
                a.x1 = a.x2 = a.y1 = a.y2 = 0.0;
        h.delayed = 0.0;
    }
    phase = 0.0;
    hzNow = hzTarget = hzSetting;
    untilNew = 0.0;
    for (int c = 0; c < 2; ++c)
    {
        std::fill (timeIn[c].begin(), timeIn[c].end(), 0.0f);
        std::fill (ola[c].begin(), ola[c].end(), 0.0f);
    }
    filled = 0;
    frames = 0;
    quiet = true;
    silent = 0;
    rng = 0x5f1f7;  // (as fresh)
}

void ShiftGlass::setSettings (float hz, bool random, bool inKey, const Key& key) noexcept
{
    hzSetting = std::isfinite (hz) ? std::clamp (hz, -1000.0f, 1000.0f) : 150.0f;
    if (! random)
        hzTarget = hzSetting;
    if (! randomSetting && random)
        untilNew = 0.0;
    randomSetting = random;
    if (inKey != inKeySetting || ! (key.rootPc == keySetting.rootPc && key.mode == keySetting.mode))
    {
        inKeySetting = inKey;
        keySetting = key;
        keyNotes (key, notesHz);
    }
}

void ShiftGlass::intoKey (float* left, float* right, int count) noexcept
{
    // Each hop's shifted sound into the window; a frame: its partials (peaks and the bins up to the
    // valleys either side) moved by whole bins onto the nearest note of the key, turned so each keeps
    // its phase from frame to frame, the frame's power kept; overlap-added (Hann x Hann at an eighth: 3).
    float* io[2] { left, right };
    const double binHz = static_cast<double> (sampleRate) / n;
    for (int done = 0; done < count;)
    {
        const int take = std::min (count - done, hop - filled);
        for (int c = 0; c < 2; ++c)
        {
            float* t = timeIn[c].data() + (n - hop) + filled;
            const float* o = ola[c].data() + filled;
            for (int i = 0; i < take; ++i)
            {
                t[i] = io[c][done + i];
                io[c][done + i] = o[i];
            }
        }
        filled += take;
        done += take;
        if (filled < hop)
            continue;
        filled = 0;
        ++frames;
        for (int c = 0; c < 2; ++c)
        {
            std::move (ola[c].begin() + hop, ola[c].end(), ola[c].begin());
            std::fill (ola[c].end() - hop, ola[c].end(), 0.0f);
            for (int i = 0; i < n; ++i)
                timeOut[static_cast<std::size_t> (i)] = timeIn[c][static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)];
            std::move (timeIn[c].begin() + hop, timeIn[c].end(), timeIn[c].begin());  // (analysed whole: now on)
            fft->forward (timeOut.data(), spec.data());
            float most = 0.0f, before = 0.0f;
            for (int b = 0; b < bins; ++b)
            {
                mag[static_cast<std::size_t> (b)] = std::abs (spec[static_cast<std::size_t> (b)]);
                most = std::max (most, mag[static_cast<std::size_t> (b)]);
                before += mag[static_cast<std::size_t> (b)] * mag[static_cast<std::size_t> (b)];
            }
            std::fill (moved.begin(), moved.end(), std::complex<float> {});
            if (most > 0.0f)
            {
                int regionStart = 0;
                int b = 1;
                while (b < bins - 1)
                {
                    const auto i = static_cast<std::size_t> (b);
                    if (! (mag[i] > mag[i - 1] && mag[i] >= mag[i + 1] && mag[i] > most * 1.0e-3f))
                    {
                        ++b;
                        continue;
                    }
                    // Its region: to the lowest bin before the next peak.
                    int next = b + 1;
                    while (next < bins - 1 && ! (mag[static_cast<std::size_t> (next)] > mag[static_cast<std::size_t> (next - 1)]
                                                 && mag[static_cast<std::size_t> (next)] >= mag[static_cast<std::size_t> (next + 1)]
                                                 && mag[static_cast<std::size_t> (next)] > most * 1.0e-3f))
                        ++next;
                    int regionEnd = next >= bins - 1 ? bins : static_cast<int> (std::min_element (mag.begin() + b, mag.begin() + next) - mag.begin());
                    regionEnd = std::max (regionEnd, b + 1);
                    // The peak between bins (a parabola through its log magnitudes), its note.
                    const double l0 = std::log (mag[i - 1] + 1e-30), l1 = std::log (mag[i] + 1e-30), l2 = std::log (mag[i + 1] + 1e-30);
                    const double den = l0 - 2.0 * l1 + l2;
                    const double peak = b + (std::abs (den) > 1e-12 ? 0.5 * (l0 - l2) / den : 0.0);
                    const double hz = peak * binHz;
                    const int shift = hz >= 60.0 && hz <= 8000.0 ? static_cast<int> (std::lround ((nearestNote (notesHz, hz) - hz) / binHz)) : 0;
                    const double cycles = std::fmod (static_cast<double> (shift) * static_cast<double> (frames % 8) * hop / n, 1.0);
                    const auto turn = std::polar (1.0f, static_cast<float> (2.0 * pi * cycles));
                    for (int k = regionStart; k < regionEnd; ++k)
                        if (const int to = k + shift; to >= 0 && to < bins)
                            moved[static_cast<std::size_t> (to)] += spec[static_cast<std::size_t> (k)] * turn;
                    regionStart = regionEnd;
                    b = next;
                }
                for (int k = regionStart; k < bins; ++k)
                    moved[static_cast<std::size_t> (k)] += spec[static_cast<std::size_t> (k)];
            }
            float after = 0.0f;
            for (const auto& v : moved)
                after += std::norm (v);
            const float keep = after > 0.0f ? std::min (4.0f, std::sqrt (before / after)) : 0.0f;
            for (auto& v : moved)
                v *= keep;
            fft->inverse (moved.data(), timeOut.data());
            float* o = ola[c].data();
            for (int i = 0; i < n; ++i)
                o[i] += timeOut[static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)] / 3.0f;
        }
    }
}

void ShiftGlass::process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept
{
    const bool any = inLeft != nullptr && inRight != nullptr;
    if (quiet && ! any)
        return;
    const float* in[2] { inLeft, inRight };
    const double glide = 1.0 - std::exp (-1.0 / (0.02 * sampleRate));
    bool heard = false;
    for (int done = 0; done < count;)
    {
        const int take = std::min (count - done, std::max (1, hop));
        for (int i = 0; i < take; ++i)
        {
            if (randomSetting && (untilNew -= 1.0) <= 0.0)
            {
                untilNew = 0.15 * sampleRate;
                hzTarget = -250.0 + 600.0 * unit (rng);
            }
            hzNow += (hzTarget - hzNow) * glide;
            phase += 2.0 * pi * hzNow / sampleRate;
            if (phase > pi)
                phase -= 2.0 * pi;
            else if (phase < -pi)
                phase += 2.0 * pi;
            const double cs = std::cos (phase), sn = std::sin (phase);
            for (int c = 0; c < 2; ++c)
            {
                Hilbert& h = hilbert[static_cast<std::size_t> (c)];
                const double x = any ? static_cast<double> (in[c][done + i]) : 0.0;
                double re = x, im = x;
                for (Allpass& a : h.re)
                    re = a.step (re);
                for (Allpass& a : h.im)
                    im = a.step (im);
                const double reDelayed = h.delayed;
                h.delayed = re;
                const auto y = static_cast<float> (reDelayed * cs + im * sn);
                wet[static_cast<std::size_t> (c)][static_cast<std::size_t> (i)] = y;
                heard = heard || std::abs (y) > 1e-7f;
            }
        }
        if (inKeySetting && fft != nullptr)
            intoKey (wet[0].data(), wet[1].data(), take);
        for (int i = 0; i < take; ++i)
        {
            outLeft[done + i] += wet[0][static_cast<std::size_t> (i)];
            outRight[done + i] += wet[1][static_cast<std::size_t> (i)];
        }
        done += take;
    }
    if (any || heard)
    {
        quiet = false;
        silent = 0;
    }
    else if ((silent += count) > 2 * n)
        reset();
}

} // namespace gss::dsp
