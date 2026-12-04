#pragma once

// The transient part of a voice (architecture §3; PRODUCT_SPEC §6, §7): one stream of grains
// over the asset's transient PCM (read in place), at the voice's playhead, with the voice's
// grain settings except that
// - it is never transposed (transients follow key changes 0 %: they stay where they are);
// - its position spray is the voice's times (1 - transient protection) cubed, none under half a
//   millisecond (default 100 %: attacks keep their time while the rest stays a cloud; the cube
//   spreads the knob's effect over its whole range);
// - it has as many grains at once as all the voice's layer streams together (overlap x layers).
//   The prototype split each layer's transients apart, so every layer's grains carried a share
//   of them; one stream with a layer's few grains would drop or dent the attacks that fall
//   between its grains (about one in eight at overlap 2).
// Level: the output's expected power is the transient part's own (the prototype matched each
// part's level to its source). Grains that read the same samples (no spray, playhead at speed
// 1) add up in amplitude, not in power, so the gain follows how alike they are: frequency by
// frequency, from the transient part's spectrum and how far apart the grains read
// (powerFactor).
//
// It does not wait for the time-domain part's layer streams (it sounds from the note's start
// even when they are late) and runs at every grain shape, also where only the spectral tiles
// sound. prepare() allocates; start() and render() are real-time safe.

#include "core/asset/SlotAsset.h"
#include "core/dsp/RealFft.h"
#include "core/engine/GrainEngine.h"

#include <array>
#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

namespace gss
{

class TransientStream
{
public:
    void prepare (const SlotAsset& asset);
    // Another sample's attacks from the next start() (2026-11-07, the tracks' clips; no
    // allocation). Real-time safe.
    void bind (const SlotAsset& asset) noexcept;
    // Note-on: grains as the voice's, spread over `layers` layer streams; protect in [0, 1]; at
    // a layer's playhead if given (its offset, speed and spray scales; its gain is not used).
    void start (const GrainSettings& grains, float protect, int layers, std::uint64_t seed,
                const GrainProgram* playhead = nullptr, float grainKeep = 1.0f) noexcept;
    // Live, as start() takes them, for grains from now on (the playhead going on from where it
    // reads; its offset is not used). Real-time safe.
    void setLive (const GrainSettings& grains, float protect, int layers, const GrainProgram* playhead = nullptr, float grainKeep = 1.0f) noexcept;
    // Where its grains are born (stage 5a): each in one of these clouds, picked by `weights` (see
    // GrainEngine::setPlaces); after start(), which puts them at the centre. Real-time safe.
    void setPlaces (const GrainPlace* places, const float* weights, int count, const GrainMotion* motions = nullptr) noexcept
    {
        engine.setPlaces (places, weights, count, motions);
    }
    // Adds the next `count` samples (nothing if the asset has no transient part).
    void render (float* left, float* right, int count) noexcept;
    bool active() const noexcept { return source.linearLength > 0; }
    float gain() const noexcept { return levelGain; }
    GrainEngine& grains() noexcept { return engine; }
    // The expected output power over the source's of the grains the engine was last started
    // with, at unit program gain (GrainLevel.h, one stream).
    static double powerFactor (const GrainEngine& engine, const float* spectrum, int bins, double binHz) noexcept;
    std::size_t bytes() const noexcept;

private:
    GrainEngine engine;
    GrainSource source;
    const float* spectrum = nullptr;
    int spectrumBins = 0;
    double binHz = 1.0;
    float levelGain = 1.0f;
};

// The transient part with the layers' playheads apart (PRODUCT_SPEC §5; the user's choice of
// 2026-11-04: each layer's attacks follow its playhead, as the prototype's did, where every
// layer had its own transient part). Nothing per layer is stored: the layers with one playhead
// form a group, each group is a TransientStream at that playhead over the whole transient
// part, filtered down to the group's share of it where it reads: per frequency, the sum over
// its layers of gain x W H_T / sum W H_T (SlotAsset::transientH). The filter is a short STFT
// (fftSize, hop, Hann analysis and synthesis); its delay is made up by running the stream that
// far ahead. A group of every layer at gain 1 is the whole part, unfiltered.
// Level: each group gets its layers' fair part of the attacks' power where it reads, as the
// other parts do (Instrument): its layers' powers apart, over the part of the whole that all
// the layers' powers apart keep. Both are measured on the very spectrum being filtered (its
// layers' shares squared against everyone's, and against the group's summed share), the sums
// decaying over a few frames: from what is being rendered, the same every time. The grains'
// own coherence is the stream's.
class TransientGroups
{
public:
    // A short filter: its delay is rendered ahead at each note-on, on the audio thread (K6).
    static constexpr int fftSize = 512, hop = 128, delay = fftSize - hop;
    static constexpr int maxGroups = 16;
    // A group's grains at a time: its layers' (overlap x layers), at least three layers' worth
    // (an attack falls between them about once in 400; the prototype's single layers, at two
    // grains, missed one in eight), not every layer's (six groups would cost six streams).
    static constexpr int minGroupLayers = 3;

    void prepare (const SlotAsset& asset);  // allocates
    // Another sample of the same layer count from the next start() (no allocation). False (nothing
    // changed) if it does not fit. Real-time safe.
    bool bind (const SlotAsset& asset) noexcept;
    // Note-on: programs as Instrument::layerPrograms gives them (one per layer, gains included)
    // and groupOf[k] the first layer with layer k's playhead. Primes each filtered group's
    // filter (renders its stream `delay` samples ahead). Real-time safe.
    void start (const GrainSettings& grains, float protect, int layers, std::uint64_t seed, const GrainProgram* programs,
                const std::int8_t* groupOf) noexcept;
    // Live, with the groups as start() made them (the same groupOf): grain settings, speeds,
    // sprays and the layers' gains from now on. False if the gains no longer fit the groups (a
    // muted group's layer back, a group of every layer at 1 no longer so: it has no filter):
    // the note needs starting again. Real-time safe.
    bool setLive (const GrainSettings& grains, float protect, int layers, const GrainProgram* programs) noexcept;
    // Where the groups' grains are born (stage 5a): each group's in one of its layers' clouds
    // (perLayer, one per layer), picked by the layers' weights (null: alike); after start().
    // Real-time safe.
    void setPlaces (const GrainPlace* perLayer, const float* layerWeights, const GrainMotion* perLayerMotions = nullptr) noexcept;
    // Glitches on the attacks (2026-11-09, Glitch.h): every group's grains from now on, and the
    // beat the ratchet counts in. Real-time safe.
    void setGlitch (const GrainGlitch& glitch, double beatSec) noexcept
    {
        glitchNow = glitch;
        beatNow = beatSec;
        for (Group& g : groupList)
        {
            g.stream.grains().setGlitchAll (glitch);
            g.stream.grains().setBeat (beatSec);
        }
    }
    // Adds the next `count` samples.
    void render (float* left, float* right, int count) noexcept;
    // Display: the attack grains started from the next start() on are told to `sink` (null:
    // none), each group's as its first layer's.
    void setParticleSink (ParticleSink* sink, int slot = 0) noexcept
    {
        particleSink = sink;
        particleSlot = slot;
    }
    bool active() const noexcept { return asset != nullptr && ! asset->transient.empty() && ! asset->transientH.empty(); }
    int groups() const noexcept { return numGroups; }
    std::size_t bytes() const noexcept;

private:
    struct Group
    {
        TransientStream stream;
        std::array<float, maxGroups> gains {};  // its layers' gains, by layer (0: not in it)
        std::array<bool, maxGroups> member {};  // its layers
        int first = 0;                          // its first layer (whose program it runs)
        bool filtered = true;
        double startSec = 0.0, speed = 0.0;     // its playhead: source second at stream time 0, per second
        std::int64_t pushed = 0;                // stream samples through the filter
        std::vector<float> input[2], overlap[2], ready[2];
        int readFrom = hop;                     // into ready (hop: used up)
        int quietHops = 0;                      // hops of silence in a row (up to a window's)
        double power = 0.0, own = 0.0, apart = 0.0, together = 0.0;  // the level's decaying sums
    };
    void step (Group& g) noexcept;   // renders a hop of the stream through the filter
    void shares (const Group& g) noexcept;

    const SlotAsset* asset = nullptr;
    ParticleSink* particleSink = nullptr;
    int particleSlot = 0;
    int numLayers = 0, numGroups = 0, startedLayers = 0;
    std::array<Group, maxGroups> groupList;
    GrainGlitch glitchNow {};  // (2026-11-09: given to each group's grains at its start)
    double beatNow = glitch::defaultBeatSec;
    std::array<bool, maxGroups> silentLayers {};  // in a group start() skipped (all muted)
    std::vector<float> weights;   // W folded to the filter's bins, [bin][layer]
    // Per bin where the group reads: its summed share, its layers' shares squared, everyone's.
    std::vector<float> mask, ownSquares, allSquares;
    std::vector<float> window, frame, streamLeft, streamRight;
    std::vector<std::complex<float>> spec[2];
    std::unique_ptr<dsp::RealFft> fft;
};

} // namespace gss
