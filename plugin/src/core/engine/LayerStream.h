#pragma once

// LayerStream (architecture §3, the T engine's source): one timbre layer of a slot as a
// continuous time-domain signal, one per voice x layer; the vertical-end grains read from its
// ring buffer. Frame by frame along the source:
// - the layer spectrum is magnitude x W[k] x H[k] x e^(i phase);
// - its pitched share (the asset's pitchedShare) moves region by region by the snap
//   correction x strength plus the voice's diatonic shift; every bin of a region is turned by
//   one rotation e^(i (theta + pi delta)), theta carried on from the matching peak of the
//   previous frame (prototype snap._snap_core), so an unmoved region comes out exactly as
//   stored and a moved one stays phase-continuous;
// - the unpitched share stays put and is only rendered by the voice that owns the
//   note-independent parts (PRODUCT_SPEC P2: noise follows 0 %, played once per chord);
// - inverse FFT, synthesis window and overlap-add into a ring buffer addressed by source
//   sample position (frame m is centred on sample m x hop);
// - or, for the time engine's grain shapes above 0, into one ring per sub-band
//   (TimeBandLayout): each band's slice of the spectrum, times its weights, through a smaller
//   inverse FFT, so a band runs at a fraction of the source rate (exact: nothing lies above
//   its half Nyquist). Low bands cost little; all bands together about 1.5..3 full ones.
//
// Storage (K8): the rings keep the finished samples in half precision (one rounding, about
// -70 dB below each sample); the frames still being added up sit in float, in a one-frame
// ring per band, and go into the ring once the next frame no longer reaches them.
//
// The stream runs on source time: at playhead speed v it renders v frames per output hop.
// prepare() allocates; start(), setSnapStrength() and renderFrame() do not (real-time safe).

#include "core/asset/SlotAsset.h"
#include "core/dsp/RealFft.h"
#include "core/engine/GrainEngine.h"
#include "core/engine/Material.h"
#include "core/engine/RegionRun.h"
#include "core/engine/TimeBands.h"

#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

namespace gss
{

struct LayerStreamSettings
{
    int steps = 0;              // diatonic steps of the voice
    float semitones = 0.0f;     // (2026-11-23) and these semitones on top (a prism copy of the chord)
    // (2026-11-25, the user: "can it be like Pitchmap?") Snap to the chord: each pitch class, as
    // moved, pulled to the nearest of these (bits; 0: the key's alone), as far as the snap goes.
    std::uint16_t chordPcs = 0;
    float snapStrength = 1.0f;  // share of each region's snap correction applied (modulatable)
    bool withStatic = true;     // also render the unpitched share (the voice that owns it)
    bool withPitched = true;    // render the pitched share (off: the unpitched share alone, for
                                // the start-window cache's part that no step changes)
    float pitchedGain = 1.0f;   // the tonal / noise balance (S3-6): the pitched share's gain
    float staticGain = 1.0f;    // ... and the unpitched share's
    // The unpitched share moved too (S3-6): by this ratio (the note's root shift times how far the
    // noise follows it) and by its regions' noise corrections times this strength (noise snap).
    float noiseRatio = 1.0f;
    float noiseSnap = 0.0f;
    // (2026-11-26) Tune noise (NoiseTune.h): the unpitched share rung on these pitch classes'
    // notes, this strongly (the comb itself: setTuneMask, the voice's).
    float noiseTune = 0.0f;
    std::uint16_t tunePcs = 0;
    bool operator== (const LayerStreamSettings&) const = default;
};

// A layer stream's state after its first frames (architecture §4 start-window cache): the ring
// contents still valid plus the partial sums ahead of them (per band), and the phase history,
// so a later note with the same settings continues from it as if it had rendered them itself.
// LayerStream::capture fills it (allocates); LayerStream::restore copies it back (real-time
// safe).
struct StartWindow
{
    struct Span
    {
        std::int64_t from = 0;     // ring position (the band's rate) of the first sample
        std::size_t count = 0;     // finished samples per channel (from the ring)
        std::size_t offset = 0;    // into samples[channel]
        std::size_t partialCount = 0, partialOffset = 0;  // the sums in progress after them
    };
    const SlotAsset* asset = nullptr;
    int layer = -1;
    const TimeBandLayout* layout = nullptr;  // null: the full band
    int soloBand = -1;                       // one band of it alone (-1: all)
    LayerStreamSettings settings;
    std::size_t ringCapacity = 0;      // of the full-band ring (band rings follow from it)
    int firstFrame = 0, frame = 0, previousFrame = 0;
    bool havePrevious = false;
    std::int64_t writeEnd = 0;
    std::vector<std::uint32_t> theta;  // the regions of previousFrame
    std::vector<Span> spans;           // one per band (one for the full band)
    std::vector<dsp::half> samples[2];
    std::vector<float> partial[2];

    bool empty() const noexcept { return asset == nullptr; }
    std::size_t bytes() const noexcept
    {
        return (samples[0].size() + samples[1].size()) * 2 + (partial[0].size() + partial[1].size() + theta.size()) * 4;
    }
};

class LayerStream
{
public:
    LayerStream();
    ~LayerStream();
    LayerStream (LayerStream&&) noexcept;
    LayerStream& operator= (LayerStream&&) noexcept;

    // Binds the stream to one layer of the asset (throws std::invalid_argument for a layer the
    // asset does not have; wholeLayer: all of them together, the sample's own spectrum) and
    // allocates. ringSamples is rounded up to a power of two and at least 2 x fftSize; grains
    // can read back ringSamples finished samples (each sub-band ring holds the same span at its
    // own rate). Sub-band rings are sized for any layout down to narrowestBandSemitones (0:
    // full band only).
    static constexpr int wholeLayer = -1;
    void prepare (const SlotAsset& asset, int layer, int ringSamples, float narrowestBandSemitones = 0.0f);
    // The same with the sub-band rings sized for every layout of `layouts` (built for the
    // asset's sample rate and FFT size, else std::invalid_argument); oneBand: for one band of
    // a layout at a time (start's soloBand: Classic, each band a stream of its own).
    void prepare (const SlotAsset& asset, int layer, int ringSamples, const TimeBandLayoutTable& layouts, bool oneBand = false);
    // Another sample of the same shape (the tracks' clips, 2026-11-07: rate, FFT size, hop,
    // layers; at most as many regions a frame as prepared for) read from now on, nothing
    // allocated: its layer's weights; the stream starts afresh at its next start(). False (and
    // nothing changed) if it does not fit. Real-time safe.
    bool bind (const SlotAsset& asset) noexcept;
    // As bind(), its weights copied from a stream of the same layer bound to it already.
    bool bindLike (const LayerStream& bound) noexcept;
    // Starts at source frame firstFrame with no phase history, rendering the full band or the
    // sub-bands of `bands` (kept by the caller), or band soloBand of them alone (its source is
    // band 0). Returns false if the layout does not fit the rings prepared: the stream then
    // renders the full band and only band 0 has a source. Real-time safe.
    bool start (const LayerStreamSettings& settings, int firstFrame, const TimeBandLayout* bands = nullptr, int soloBand = -1) noexcept;

    // Keeps the stream's state in `window` (allocates; not real-time safe). The window records
    // the settings as they are now: a stream whose snap strength changed while it rendered
    // makes a window that misdescribes itself. Windows identify their asset and layout by
    // address, so a cache must drop them when either is rebuilt.
    void capture (StartWindow& window) const;
    // Continues from a window captured on a stream of the same asset, layer and ring size, as
    // if this stream had rendered it; `staticPart` (a window of the same frames and layout
    // rendered with the unpitched share alone, or null; only for a window without that share)
    // is added in and switches withStatic on.
    // Returns false if a window does not fit (other asset, layer or ring size, a layout these
    // rings cannot hold, a static part of other frames): the stream then needs a start().
    // Real-time safe.
    bool restore (const StartWindow& window, const StartWindow* staticPart = nullptr) noexcept;
    const LayerStreamSettings& currentSettings() const noexcept { return settings; }
    // Not prepared (a prism copy its layer has no room for: stage 5d).
    bool empty() const noexcept { return asset == nullptr; }
    // Tests: report a smaller ring than the one allocated (the valid range and the wrap bound
    // as for that ring, while nothing is really overwritten), to see whether grains would have
    // read overwritten samples. 0: the real ring.
    void setReportedRingForTests (std::size_t samples) noexcept { reportedRing = samples; }
    // Tests: the loops of two fours (dsp/Simd4.h: arm64's) where the build has loops of eight too
    // (AVX2), to hold the two against each other. Before start().
    void setFoursForTests (bool fours) noexcept { foursOnly = fours; }
    const TimeBandLayout* layout() const noexcept { return bandLayout; }
    int soloBand() const noexcept { return solo; }
    // 0..1 (clamped; not finite = 0). Takes effect from the next rendered frame. Real-time safe.
    void setSnapStrength (float strength) noexcept;
    void setBalance (float pitchedGain, float staticGain) noexcept
    {
        settings.pitchedGain = pitchedGain;
        settings.staticGain = staticGain;
    }
    // Live: the unpitched share's move (as start's settings), from the next frame on.
    void setNoiseMove (float ratio, float snap) noexcept;
    // Pitch bend (S3-7): the voice's steps plus these, these semitones on top, from the next frame.
    void setBend (int extraSteps, float semitones) noexcept;
    // (2026-11-25) The chord its pitch classes are pulled to (settings' chordPcs), from the next frame.
    void setChordMap (std::uint16_t pcs) noexcept;
    // (2026-11-26) The comb the unpitched share goes through (numBins amplitudes; nullptr: none),
    // from the next frame: kept by the voice, which builds it (NoiseTune.h).
    void setTuneMask (const float* mask) noexcept { tuneMask = mask; }
    // The layer's material (stage 5c, Material.h): stretch, strip, excite, from the next frame
    // on; start() turns it off. Off, the stream renders exactly as before. Real-time safe.
    void setMaterial (const LayerMaterial& material) noexcept;
    const LayerMaterial& currentMaterial() const noexcept { return material; }
    // Renders the next source frame into the ring. Real-time safe.
    void renderFrame() noexcept;
    // A new snap strength (any setting of the frames) for frames rendered already (2026-11-13,
    // ARCHITECTURE 13.15): the stream goes back to source frame `from` (no earlier than its
    // first frame, or than the ring still holds; with no phase history, as a stream started
    // there; at least three frames back, the sums in progress at its head starting over) and
    // the next frames are rendered over what the ring holds, until it is where it was:
    // framesAgain() of them, the value returned (0, and nothing changed, for a frame not
    // rendered yet, or a stream not at four frames a window). Each takes its share of the old
    // out as it adds itself (the window's: the shares of the four frames over a sample add up to
    // one), so where the two meet the ring holds a crossfade between them (at the first frame for
    // good, over three hops; at the last one rendered, moving on with it), and nothing else
    // changes: readyEnd(), validFrom() and every sample outside the frames rendered again stay,
    // and grains may read all of it at any time. Where all four frames over a sample were
    // rendered again the ring holds their sum alone: exactly a stream's started at `from`, and
    // so on from there. Again during it: from the new frame, back to the same place. Not for a
    // stream whose StartWindow is still to be captured. Real-time safe.
    int renderAgainFrom (int from) noexcept;
    // The frames still to render again (0: none; renderFrame() then goes on from where it was),
    // and the frame the stream has got to (while rendering again: where it goes back to).
    int framesAgain() const noexcept { return std::max (0, againEnd - frame); }
    int headFrame() const noexcept { return std::max (frame, againEnd); }

    // The frame renderFrame() renders next (while rendering again: of those).
    int nextFrame() const noexcept { return frame; }
    // Source sample positions [validFrom(), readyEnd()) are complete and still in the ring;
    // until three frames are rendered after start() the range is empty (validFrom >= readyEnd).
    std::int64_t readyEnd() const noexcept;
    std::int64_t validFrom() const noexcept;
    // Copies `count` samples from source position `from` (full band only); positions outside
    // the valid range come out as zeros.
    void read (std::int64_t from, int count, float* left, float* right) const noexcept;
    // Bands rendered: 1 for the full band.
    int numBands() const noexcept { return bandLayout == nullptr || solo >= 0 ? 1 : static_cast<int> (bandLayout->bands.size()); }
    // A band's ring as a grain source (ring position = source position x the band's rate); an
    // empty source (null ring) for a band the stream does not render.
    GrainSource grainSource (int band = 0) const noexcept;
    // Finished full-band samples the ring keeps (band rings hold the same span).
    std::size_t ringLength() const noexcept { return ringSize(); }
    // A finished full-band sample (positions in [validFrom(), readyEnd())).
    float sample (int channel, std::int64_t position) const noexcept
    {
        return dsp::halfToFloat (store[static_cast<std::size_t> (channel)][static_cast<std::size_t> (position) & ringMask]);
    }
    // Memory the stream allocated, in bytes.
    std::size_t bytes() const noexcept;

private:
    void allocate (const SlotAsset& asset, int layer, int ringSamples, const TimeBandLayoutTable* layouts, bool oneBand = false);
    // Where band b (or the full band: b = 0 without a layout) is stored, and the positions a
    // StartWindow keeps of it: finished [from, ready), in progress [ready, to).
    struct BandRing
    {
        std::size_t offset = 0, capacity = 0;  // its ring in store
        std::size_t ordered = 0;               // its spectra in bandOrdered: left, then right (fftSize each)
        std::size_t partial = 0;               // its one-frame ring of sums in progress
        int size = 0;                          // its frame (FFT) size
        std::int64_t down = 1;                 // source samples per band sample
    };
    struct RingView
    {
        dsp::half* data[2];
        float* partial[2];
        std::size_t mask, partialMask;
        std::int64_t from, ready, to;
    };
    const BandRing& bandRing (int band) const noexcept { return bandLayout != nullptr ? bandRings[static_cast<std::size_t> (band)] : fullRing; }
    RingView ringView (int band) const noexcept;
    // Adds a frame's windowed samples (null: silence) to a band's sums from band position
    // `from`, after clearing what it reaches first (from `fresh` on), then moves the `hop`
    // samples now finished into the ring.
    // finish: false leaves the ring alone (accumulateAgain has written the frame's first hop).
    void accumulate (int channel, const BandRing& r, std::int64_t from, std::int64_t fresh, std::int64_t hop,
                     const float* time, const float* window, bool finish = true) noexcept;
    // The same for a frame rendered again (the `since`-th after the first of them; `window` also
    // for silence): below band position `held` the ring holds finished samples, and the frame
    // takes its share of them out as it goes in (see renderAgainFrom), written to the ring at
    // once; from `held` on, and for a first hop all of whose frames were rendered again, as
    // accumulate.
    void accumulateAgain (int channel, const BandRing& r, std::int64_t from, std::int64_t fresh, std::int64_t hop,
                          const float* time, const float* window, std::int64_t held, int since) noexcept;
    bool foursOnly = false;
    void layerSpectrum (int channel, int m) noexcept;
    void moveRegions (int m) noexcept;
    // The material's moves (stage 5c), in place of computeRegionRotations: each region's rotation
    // (stretched and snapped again), its strip gain in it, and the exciter's harmonics as runs of
    // their own (from the pitched share, after layerSpectrum).
    void materialRotations (int m) noexcept;
    bool movesStatic() const noexcept { return settings.withStatic && (settings.noiseRatio != 1.0f || settings.noiseSnap > 0.0f); }
    bool tunesStatic() const noexcept { return settings.withStatic && tuneMask != nullptr; }
    void tuneStatic() noexcept;  // the spectrum (the unpitched share alone, as moved) times the comb
    void takeStatic() noexcept;              // the unpitched share out of the spectrum, to be moved
    void moveStaticRegions (int m) noexcept; // ... and back in, region by region
    void overlapAdd (int m) noexcept;
    void bandSynthesis (int m) noexcept;

    const SlotAsset* asset = nullptr;
    int layer = 0;
    LayerStreamSettings settings;
    int frame = 0, firstFrame = 0;
    // Rendering again (renderAgainFrom): the frames [againFirst, againEnd), of which `frame` is
    // the next; none once frame >= againEnd (start() and restore() leave it so).
    int againFirst = 0, againEnd = 0;
    float windowShare = 0.0f;  // a window sample squared times this: the frame's share of the sum there
    std::int64_t writeEnd = 0;  // source positions below this have been reached by a frame
    float shiftRatio[16] {};    // 2^(diatonic shift / 12) per pitch class; [12..15] = 1

    std::vector<float> weight;  // W[.][layer] per bin (the whole: sum over the layers of W H, per frame)
    // Per region of the current frame: bins moved, theta (which the next frame continues;
    // thetaPrevious is the previous frame's), rotation.
    std::vector<std::int32_t> delta;
    std::vector<std::uint32_t> theta, thetaPrevious;
    std::vector<float> rotCos, rotSin;
    bool havePrevious = false;  // thetaPrevious holds the thetas of previousFrame
    int previousFrame = 0;
    std::vector<RegionRun> runs;           // the frame's regions with a pitched share, clipped
    std::vector<float> runCos, runSin;     // and their rotations
    // The material (stage 5c): each region's pitched energy, where it ends up, its strip gain; the
    // exciter's harmonics (h = 2 .. maxHarmonic of region i at [(h - 2) x regions + i]: their
    // thetas, carried on as the regions' are) and the frame's runs of them.
    LayerMaterial material;
    float materialStatic = 1.0f;  // the unpitched share's gain by the strip
    std::vector<float> regionEnergy, regionOutHz, regionGain;
    std::vector<std::uint32_t> harmonicTheta, harmonicThetaPrevious;
    // (the frame each harmonic's theta was written in: one skipped for a frame starts afresh,
    // not from a theta frames old)
    std::vector<std::int32_t> harmonicStamp, harmonicStampPrevious;
    bool harmonicHistory = false;  // harmonicThetaPrevious holds previousFrame's
    // The last frame's lowest strong partial and that frame (the stretch's reference keeps to it
    // while it is there: material::stretchReference).
    float lowestBefore = 0.0f;
    int lowestFrame = -1000000;
    float bendRatio = 1.0f;  // the bend's semitones as a ratio (the exciter's key test without it)
    int bendStepsNow = 0;     // (2026-11-25) the bend as it is (buildShifts)
    float bendSemisNow = 0.0f;
    void buildShifts() noexcept;  // shiftRatio from the steps, the bend, a copy's semitones, the chord
    std::vector<RegionRun> harmonicRuns;
    std::vector<float> harmonicCos, harmonicSin;
    int harmonicCount = 0;
    // The unpitched share's moves (noise follow / snap): as the pitched share's, every region.
    std::vector<std::complex<float>> noise[2];
    std::vector<std::int8_t> zeroPc;
    std::vector<std::int32_t> staticDelta;
    std::vector<std::uint32_t> staticTheta, staticThetaPrevious;
    std::vector<float> staticRotCos, staticRotSin;
    std::vector<RegionRun> staticRuns;
    std::vector<float> staticRunCos, staticRunSin;
    bool haveStaticPrevious = false;
    int staticPreviousFrame = 0;
    float noiseRatio16[16] {};
    const float* tuneMask = nullptr;  // (2026-11-26) Tune noise's comb, the voice's

    // Per channel: the pitched share before moving, and the frame's output spectrum (both
    // with 4 bins of padding: runs are added in whole four-bin windows, reaching 3 bins past).
    std::vector<std::complex<float>> pitched[2], spectrum[2];
    std::vector<float> timeBuffer, window;
    std::vector<float> againMix;  // (rendering again: a hop of the ring, in float)
    // All rings (the full band's, or each band's back to back) and their sums in progress.
    std::vector<dsp::half> store[2];
    std::vector<float> partials[2];
    std::size_t ringMask = 0;  // of the full-band ring (band b's: (ringMask + 1) / down - 1)
    std::size_t reportedRing = 0;
    std::size_t ringSize() const noexcept { return reportedRing != 0 ? reportedRing : ringMask + 1; }
    std::unique_ptr<dsp::RealFft> fft;

    // Sub-bands: the layout in use (null: full band), each band's place in the storage, one
    // inverse FFT and synthesis window per size (index log2 (size) - 5).
    const TimeBandLayout* bandLayout = nullptr;
    int solo = -1;  // the one band of it rendered (-1: all)
    BandRing fullRing;
    std::vector<BandRing> bandRings;
    std::vector<std::unique_ptr<dsp::RealFft>> bandFfts;
    std::vector<std::vector<float>> bandWindows;
    // Each band keeps its own spectrum buffers (pffft's ordered layout): only its bins change
    // from frame to frame, the rest stays zero since start().
    std::unique_ptr<dsp::AlignedBuffer> bandOrdered, bandTime;
};

// Region moves of one frame for the layer streams (prototype _snap_core). For each of `count`
// regions: ratio = shiftRatio16[pc & 15] x 2^(strength x correction / 12); the peak moves by
// shiftHz = hz (ratio - 1), that is delta = round (shiftHz / binHz) bins, and its phase turns
// shiftHz x hop / sr turns more per frame than the source's; theta (1/2^32 turns, wraps by
// itself) continues region `previous` of thetaPrevious (nullptr = no history); unsnapped
// regions (pc < 0) stay put with theta 0. rotCos / rotSin = e^(i (theta + pi delta)): frames
// start at the window edge, so bin k carries (-1)^k and an odd move flips the sign.
// AVX2 eight at a time; the scalar version is the reference (equal up to float rounding).
void computeRegionRotations (const float* hz, const std::int8_t* pc, const dsp::half* correction,
                             const std::int16_t* previous, int count, const float* shiftRatio16, float strength,
                             float invBinHz, float turnsPerHz, const std::uint32_t* thetaPrevious,
                             std::int32_t* delta, std::uint32_t* theta, float* rotCos, float* rotSin) noexcept;
void computeRegionRotationsScalar (const float* hz, const std::int8_t* pc, const dsp::half* correction,
                                   const std::int16_t* previous, int count, const float* shiftRatio16, float strength,
                                   float invBinHz, float turnsPerHz, const std::uint32_t* thetaPrevious,
                                   std::int32_t* delta, std::uint32_t* theta, float* rotCos, float* rotSin) noexcept;

// Adds in[b] x (rotCos[i] + i rotSin[i]) to out[b + delta] for every bin b of every region i
// (bins [lo, hi), one rotation per region), both channels, even regions then odd ones. The
// AVX2 version works in whole four-bin windows (the lanes past a region's end add zero), so the
// arrays need 4 values of padding past numBins; regions must keep lo + delta >= 0 and
// hi + delta <= numBins. Both versions compute the same products in the same order (equal unless
// the compiler fuses the scalar multiply-adds).
void addRotatedRegions (const RegionRun* regions, const float* rotCos, const float* rotSin, int count,
                        const std::complex<float>* inLeft, const std::complex<float>* inRight,
                        std::complex<float>* outLeft, std::complex<float>* outRight) noexcept;
void addRotatedRegionsScalar (const RegionRun* regions, const float* rotCos, const float* rotSin, int count,
                              const std::complex<float>* inLeft, const std::complex<float>* inRight,
                              std::complex<float>* outLeft, std::complex<float>* outRight) noexcept;

} // namespace gss
