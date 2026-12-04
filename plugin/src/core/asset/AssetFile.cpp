#include "core/asset/AssetFile.h"

#include <cstring>
#include <limits>
#include <vector>

namespace gss
{
namespace
{
constexpr char magic[4] { 'G', 'S', 'S', 'A' };
constexpr std::uint64_t maxElements = std::uint64_t { 1 } << 34;  // no field of a 3-minute asset comes near

template <typename T>
bool put (ByteSink& sink, const T& value)
{
    return sink.write (&value, sizeof (T));
}

template <typename T>
bool putVector (ByteSink& sink, const std::vector<T>& v)
{
    const auto count = static_cast<std::uint64_t> (v.size());
    return put (sink, count) && (v.empty() || sink.write (v.data(), v.size() * sizeof (T)));
}

template <typename T>
bool get (ByteSource& source, T& value)
{
    return source.read (&value, sizeof (T));
}

// A vector of exactly `expected` elements (or, with `orEmpty`, none).
template <typename T>
bool getVector (ByteSource& source, std::vector<T>& v, std::uint64_t expected, bool orEmpty = false)
{
    std::uint64_t count = 0;
    if (! get (source, count) || count > maxElements || (count != expected && ! (orEmpty && count == 0)))
        return false;
    v.resize (static_cast<std::size_t> (count));
    return v.empty() || source.read (v.data(), v.size() * sizeof (T));
}

// A vector whose size the header does not give (the regions): bounded only.
template <typename T>
bool getVectorUpTo (ByteSource& source, std::vector<T>& v, std::uint64_t most)
{
    std::uint64_t count = 0;
    if (! get (source, count) || count > most)
        return false;
    v.resize (static_cast<std::size_t> (count));
    return v.empty() || source.read (v.data(), v.size() * sizeof (T));
}
} // namespace

bool writeSlotAsset (const SlotAsset& a, ByteSink& sink)
{
    bool ok = sink.write (magic, 4) && put (sink, assetFileVersion);
    for (const std::int32_t v : { a.sampleRate, a.fftSize, a.hop, a.numFrames, a.numBins, a.numChannels, a.key.rootPc,
                                  static_cast<std::int32_t> (a.key.mode), a.numLayers, a.maxRegionsPerFrame, a.numSamples })
        ok = ok && put (sink, v);
    ok = ok && putVector (sink, a.magnitude) && putVector (sink, a.phase) && putVector (sink, a.pitchedShare) && putVector (sink, a.W)
      && putVector (sink, a.H) && putVector (sink, a.regionStart) && putVector (sink, a.regionLo) && putVector (sink, a.regionPc)
      && putVector (sink, a.regionCorrection) && putVector (sink, a.regionHz) && putVector (sink, a.regionPrev)
      && putVector (sink, a.regionNoiseCorrection)
      && putVector (sink, a.transient) && putVector (sink, a.transientSpectrum) && putVector (sink, a.transientH)
      && putVector (sink, a.frameEnergy) && putVector (sink, a.layerEnergy) && putVector (sink, a.movedEnergy)
      && putVector (sink, a.restSpectrum);
    return ok;
}

bool readSlotAsset (ByteSource& source, SlotAsset& out, std::string& error)
{
    out = SlotAsset {};
    SlotAsset a;
    char head[4] {};
    std::uint32_t version = 0;
    if (! source.read (head, 4) || std::memcmp (head, magic, 4) != 0 || ! get (source, version))
    {
        error = "not an asset file";
        return false;
    }
    if (version != assetFileVersion)
    {
        error = "an asset file of another version";
        return false;
    }
    std::int32_t fields[11] {};
    for (auto& f : fields)
        if (! get (source, f))
        {
            error = "the header is cut short";
            return false;
        }
    a.sampleRate = fields[0];
    a.fftSize = fields[1];
    a.hop = fields[2];
    a.numFrames = fields[3];
    a.numBins = fields[4];
    a.numChannels = fields[5];
    a.key.rootPc = fields[6];
    a.key.mode = static_cast<Mode> (fields[7]);
    a.numLayers = fields[8];
    a.maxRegionsPerFrame = fields[9];
    a.numSamples = fields[10];
    if (a.numFrames < 1 || a.numBins < 1 || a.numLayers < 1 || a.numLayers > 16 || a.numSamples < 1 || a.fftSize < 1 || a.hop < 1
        || a.key.rootPc < 0 || a.key.rootPc > 11 || fields[7] < 0 || fields[7] > 5 || a.numFrames > (1 << 24) || a.numBins > (1 << 16))
    {
        error = "header values";
        return false;
    }
    const auto frames = static_cast<std::uint64_t> (a.numFrames), bins = static_cast<std::uint64_t> (a.numBins);
    const auto layers = static_cast<std::uint64_t> (a.numLayers);
    const std::uint64_t cells = frames * bins;
    const std::uint64_t spectrum = SlotAsset::transientSpectrumSize / 2 + 1;
    const std::uint64_t transient = 2 * a.transientStride();
    bool ok = getVector (source, a.magnitude, 2 * cells) && getVector (source, a.phase, 2 * cells) && getVector (source, a.pitchedShare, cells)
           && getVector (source, a.W, bins * layers) && getVector (source, a.H, layers * frames)
           && getVector (source, a.regionStart, frames + 1) && getVectorUpTo (source, a.regionLo, cells + frames)
           && getVector (source, a.regionPc, a.regionLo.size()) && getVector (source, a.regionCorrection, a.regionLo.size())
           && getVector (source, a.regionHz, a.regionLo.size()) && getVector (source, a.regionPrev, a.regionLo.size())
           && getVector (source, a.regionNoiseCorrection, a.regionLo.size())
           && getVector (source, a.transient, transient, true);
    ok = ok && getVector (source, a.transientSpectrum, spectrum, true) && getVector (source, a.transientH, layers * frames, true)
      && getVector (source, a.frameEnergy, frames) && getVector (source, a.layerEnergy, layers * frames)
      && getVector (source, a.movedEnergy, frames) && getVector (source, a.restSpectrum, spectrum);
    if (! ok)
    {
        error = "a field is missing, cut short or of the wrong size";
        return false;
    }
    error = validateSlotAsset (a);
    if (! error.empty())
        return false;
    a.loudness = measureLoudness (a);
    a.hits = findHits (a);
    measureSpectrumRange (a);
    out = std::move (a);
    return true;
}

std::uint64_t hashBytes (const void* data, std::size_t bytes, std::uint64_t seed) noexcept
{
    // Eight bytes at a time through a multiply-xorshift mix (as splitmix64's finaliser), the
    // tail and the length folded in at the end.
    const auto* p = static_cast<const unsigned char*> (data);
    std::uint64_t h = seed ^ 0x9e3779b97f4a7c15ull;
    const auto mix = [] (std::uint64_t z) {
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    };
    std::size_t i = 0;
    for (; i + 8 <= bytes; i += 8)
    {
        std::uint64_t w = 0;
        for (int b = 0; b < 8; ++b)
            w |= static_cast<std::uint64_t> (p[i + static_cast<std::size_t> (b)]) << (8 * b);
        h = mix (h ^ w) + 0x632be59bd9b4e019ull;
    }
    std::uint64_t tail = 0;
    for (int b = 0; i < bytes; ++i, ++b)
        tail |= static_cast<std::uint64_t> (p[i]) << (8 * b);
    return mix (h ^ tail ^ (static_cast<std::uint64_t> (bytes) * 0xff51afd7ed558ccdull));
}

} // namespace gss
