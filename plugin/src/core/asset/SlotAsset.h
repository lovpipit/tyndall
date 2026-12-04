#pragma once

// Everything the engines read for one sample slot, computed once at load time (architecture
// §1-2): the STFT of the slot without its transients, stored as two planes per channel —
// magnitude already divided by the NMF model sum (|X| / sum_k W H, float16) and phase (uint16,
// a full turn is 65536) — the pitched share of every cell (uint8, linked); the NMF timbre
// layers W, H; and a region table that splits every frame into peaks and their regions with
// the snap correction each needs and the matching peak of the previous frame.
//
// Layer k's spectrum at (m, b) is magnitude * W[b][k] * H[k][m] * e^(i phase): the per-cell
// normaliser is folded into the magnitude, so readers need no third plane.
//
// The asset is immutable after building, so the audio thread can read it without locks.

#include "core/Scale.h"
#include "core/asset/Transients.h"
#include "core/dsp/Half.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gss
{

struct SlotAsset
{
    int sampleRate = 48000;
    int fftSize = 8192;
    int hop = 2048;
    int numFrames = 0;
    int numBins = 0;  // fftSize / 2 + 1
    int numChannels = 2;
    Key key;

    // [channel][frame][bin]
    std::vector<dsp::half> magnitude;
    std::vector<std::uint16_t> phase;
    // [frame][bin], 0..255 = 0..1: the share of the cell that is pitched (moves with its
    // note); the rest is unpitched (noise) and stays put. Prototype transient.harmonic_mask.
    std::vector<std::uint8_t> pitchedShare;
    // NMF layers: W is [bin][layer], H is [layer][frame].
    int numLayers = 0;
    std::vector<float> W;
    std::vector<float> H;

    // Regions (one spectral peak and the bins that move with it), structure of arrays. The
    // regions of frame m are [regionStart[m], regionStart[m + 1]); every frame has at least
    // one; they are sorted, the first starts at bin 0 and each ends where the next starts (the
    // last at numBins). As the prototype, only the analysis band [fmin, fmax] is split into
    // peak regions; the bins below and above it are one region each with pc = -1, so DC and
    // rumble never move. Unsnapped regions (pc = -1) have pitched share 0: they are static,
    // never moved and rendered once. An asset loaded from disk must pass validateSlotAsset().
    std::vector<std::uint32_t> regionStart;
    std::vector<std::uint16_t> regionLo;         // first bin
    std::vector<std::int8_t> regionPc;           // pitch class of the snapped note, -1 = stays put
    std::vector<dsp::half> regionCorrection;     // semitones from the measured pitch to that note
    std::vector<float> regionHz;                 // measured peak frequency (bin centre if unmeasured; 0 for a frame without peaks)
    std::vector<std::int16_t> regionPrev;        // matching region of the previous frame (index within it), -1 = none
    // Noise snap (S3-6): semitones from the measured pitch to the nearest note of the target key
    // (no alignment: the unpitched share has no note names), for every region with a measured
    // peak in the analysis band (static ones too); 0 elsewhere.
    std::vector<dsp::half> regionNoiseCorrection;
    int maxRegionsPerFrame = 0;

    // The transient part (prototype split_transients), float16, per channel transientLead
    // zeros, the numSamples samples, transientTrail zeros (so grains read it in place, their
    // interpolation and eight-wide reads running into silence at both ends); the STFT above is
    // of the input minus it. Empty if the build did not split transients.
    static constexpr int transientLead = 16, transientTrail = 32;
    int numSamples = 0;
    std::vector<dsp::half> transient;
    // Its mean power spectrum, both channels (Hann frames of transientSpectrumSize, half
    // overlapping; bin k at k x sampleRate / transientSpectrumSize): how fast grains reading it
    // stop adding up coherently as their reads spread apart (TransientStream).
    static constexpr int transientSpectrumSize = 2048;
    std::vector<float> transientSpectrum;
    // Its layer activations, [layer][frame] (per-layer playheads: each layer's share of the
    // attacks follows the layer, PRODUCT_SPEC §5): fitted to its linked magnitude in frames of
    // transientSpectrumSize centred on the STFT's frames, with the layers' W held fixed. Layer
    // k's share of the attacks at (m, b) is W[b][k] H_T[k][m] / sum_j W[b][j] H_T[j][m]. Empty
    // without a transient part.
    std::vector<float> transientH;

    // Level tables (K9: output level from expected powers): per frame the energy of the stored
    // STFT (sum over bins and both channels of |X|^2) and of each layer's share of it ([layer]
    // [frame], |X| W H / sum W H squared): the layers' powers add up to less than the frame's
    // where they overlap. And the mean power spectrum of the stored STFT in the transient
    // spectrum's bins (how alike grains reading the layers sound, as for the transients).
    // movedEnergy[m]: the layers' energy once every pitched region has moved (keys, snapping):
    // a cell's pitched and unpitched shares s and 1 - s then sit apart and keep s^2 + (1 - s)^2
    // of its power. Needs fftSize >= transientSpectrumSize.
    std::vector<float> frameEnergy, layerEnergy, movedEnergy, restSpectrum;
    // Its loudness for level matching (measureLoudness; not in the file: measured when built or
    // read). Below 0: not measured (an asset put together or changed by hand).
    double loudness = -1.0;
    // (2026-11-23) Where its hits begin, in seconds, ascending (findHits; not in the file: found
    // when built or read). Empty: none found, or an asset put together by hand.
    std::vector<float> hits;
    // (2026-11-25) Where 10 % and 90 % of its power lie along frequency (Hz; measureSpectrumRange;
    // not in the file: measured when built or read; 0: not known): the spectral motion's range.
    float spectrumLowHz = 0.0f, spectrumHighHz = 0.0f;
    std::size_t transientStride() const noexcept { return static_cast<std::size_t> (numSamples) + transientLead + transientTrail; }
    // Channel c's sample 0 (sample i is at [i], i from -transientLead).
    const dsp::half* transientChannel (int c) const noexcept { return transient.data() + c * transientStride() + transientLead; }

    std::size_t frameOffset (int channel, int m) const noexcept
    {
        return (static_cast<std::size_t> (channel) * static_cast<std::size_t> (numFrames)
                + static_cast<std::size_t> (m)) * static_cast<std::size_t> (numBins);
    }
    const dsp::half* magnitudeFrame (int channel, int m) const noexcept { return magnitude.data() + frameOffset (channel, m); }
    const std::uint16_t* phaseFrame (int channel, int m) const noexcept { return phase.data() + frameOffset (channel, m); }
    const std::uint8_t* pitchedShareFrame (int m) const noexcept
    {
        return pitchedShare.data() + static_cast<std::size_t> (m) * static_cast<std::size_t> (numBins);
    }

    std::size_t bytes() const noexcept;
};

struct AssetBuildOptions
{
    int fftSize = 8192;
    int hop = 2048;
    int numLayers = 6;
    float fminHz = 30.0f;
    float fmaxFraction = 0.45f;   // of the sample rate
    float peakRelDb = -50.0f;     // peaks below the frame maximum by more than this are ignored
    int trackToleranceBins = 3;   // a peak continues one of the previous frame within this distance
    // Pitched share: level held over this many frames against the median of this many bins
    // around it, mapped from peakLoDb (0) to peakHiDb (1). The prototype holds 5 frames at
    // hop 1024; 3 frames at hop 2048 span about the same time.
    int pitchedTimeFrames = 3;
    int pitchedFreqBins = 31;
    float pitchedLoDb = 3.0f;
    float pitchedHiDb = 12.0f;
    // A snapped region whose pitched share stays below this (of 255) in every bin is made
    // static as a whole (its pitched part, at most -38 dB of it, stays with the static part).
    int staticShareBelow = 4;
    // The sample's own key (KeyDetect.h, S3-2): with alignSource each peak lands on
    // snapMidi (snapMidi (midi, sourceKey) + alignShift, key), its note in its own key moved
    // by alignShift semitones, instead of on snapMidi (midi, key).
    bool alignSource = false;
    Key sourceKey;
    int alignShift = 0;
    std::uint64_t seed = 1;       // NMF initialisation
    // Snap speed (S3-6, prototype snap retune_ms): 0 snaps at once (and flattens vibrato); above
    // it each partial's correction follows the needed one with this time constant, so fast
    // movement (vibrato) passes through while slow drift is still pulled into key.
    double retuneMs = 0.0;
    int threads = 4;              // analysis threads, 1 .. 64 (architecture §6: the pool runs at most four)
    bool splitTransients = true;  // keep the transients apart (the STFT is of the rest)
    TransientOptions transients;
    bool realNmf = true;          // false: a quick stand-in with the same shapes (engine tests)
    int nmfIterations = 200;
    // Set (from any thread) to stop the build: it throws AnalysisCancelled (core/asset/Parallel.h)
    // within a few hundred milliseconds.
    const std::atomic<bool>* cancel = nullptr;
};

// Seconds each stage of buildSlotAsset took.
struct AssetBuildTimes
{
    double transients = 0.0, stft = 0.0, regions = 0.0, share = 0.0, nmf = 0.0, fold = 0.0, total = 0.0;
};

// Builds an asset from planar float channels (1 or 2; mono is used for both sides; finite
// samples). Not real-time safe (allocates, starts threads). With the default options:
// transients apart (prototype split_transients), the STFT of the rest, region table, pitched
// share, KL-NMF (prototype nmf_layers_stereo); options.realNmf = false puts a quick
// deterministic stand-in with the same shapes in place of the NMF (for engine tests).
SlotAsset buildSlotAsset (const float* const* channels, int numChannels, int numSamples,
                          int sampleRate, const Key& key, const AssetBuildOptions& options = {}, AssetBuildTimes* times = nullptr);

// Returns an empty string if the asset is consistent (sizes, region table, peak links, layer
// data), else what is wrong. Engines index with these values unchecked, so an asset from disk
// must pass this first.
std::string validateSlotAsset (const SlotAsset& asset);

// A sample's loudness for level matching A and B (PRODUCT_SPEC §3): the gated mean frame energy,
// the transients' included. Not real-time safe (allocates; two FFTs a frame).
double measureLoudness (const SlotAsset& asset);

// (2026-11-23) Where the sample's hits begin, in seconds, ascending: from its transient part in
// 5 ms blocks (a block at least 6 dB over the 50 ms before it, the loudest within 40 ms either
// side, within 40 dB of the loudest block and over -50 dBFS; its start traced back to where the rise begins, at most
// 30 ms; hits 60 ms apart at least, the louder kept), else from its frames' energy (a frame four
// times the one before, within 40 dB of the loudest). Not real-time safe.
std::vector<float> findHits (const SlotAsset& asset);
void measureSpectrumRange (SlotAsset& asset);

// The RMS of a sample's sounding parts in dBFS: 50 ms frames (the channels' mean power), those
// within 50 dB of the loudest, then those over a tenth of their mean (as measureLoudness gates);
// -200 when silent. Load-time level alignment (PRODUCT_SPEC §18.6) reads it from the audio
// itself: the asset's frame energies are not a calibrated power for tonal parts.
double soundingRmsDb (const float* const* channels, int numChannels, int numSamples, int sampleRate);

// For each of numPeaks peaks, the index of the nearest previous-frame peak within `tolerance`
// bins (the lower one on a tie), else -1 (prototype snap._match_prev). Both lists ascending.
void matchPeaks (const int* previous, int numPrevious, const int* peaks, int numPeaks, int tolerance, int* out);

// Pitched share of one frame (prototype transient.harmonic_mask): `frames` are the linked
// magnitudes of the timeFrames (odd) frames around it, mirrored at the ends, the middle one
// being the frame itself. held = median over those frames, around = median of the freqBins
// (odd) bins around each bin in the frame itself (mirrored at the edges, scipy mode
// 'reflect'); out = 255 x clamp ((20 log10 (held / around) - loDb) / (hiDb - loDb), 0, 1).
void computePitchedShareFrame (const float* const* frames, int timeFrames, int numBins, int freqBins,
                               float loDb, float hiDb, std::uint8_t* out);

// Phase as uint16 (a full turn is 65536) and back.
inline std::uint16_t phaseToU16 (double radians) noexcept
{
    const double turns = radians * (1.0 / 6.283185307179586476925286766559);
    return static_cast<std::uint16_t> (static_cast<std::int64_t> (std::llround (turns * 65536.0)) & 0xffff);
}

} // namespace gss
