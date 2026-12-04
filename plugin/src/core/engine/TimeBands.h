#pragma once

// Sub-bands of the time-domain engine (prototype shape._band_layout with fmin 40 Hz): band
// centres bandSemitones apart from 40 Hz, raised-cosine crossfades in log frequency between
// neighbouring centres, square-rooted so the bands' powers (not amplitudes) add up to the
// layer: independently granulated bands stay flat. Below the first centre the first band takes
// everything, above the last the last. 120 semitones or more is one full band (grain shape 0).
//
// Each band is synthesised at its own lower rate: an inverse FFT of fftSize (a power of two
// >= 4 x its highest bin, at least 32, at most the stream's size N), so its signal has
// sampleRate x fftSize / N samples per second and is band-limited to half its Nyquist
// (room for the grains' cubic interpolation).

#include <cstddef>
#include <vector>

namespace gss
{

struct TimeBand
{
    int lo = 0, hi = 0;     // bins [lo, hi) of the stream's N-point spectrum with weight > 0
    int fftSize = 0;        // synthesis size (rate = fftSize / N of the source rate)
    std::size_t weightOffset = 0;  // into TimeBandLayout::weights, hi - lo amplitude weights
    int index = 0;          // the band's place in the prototype's layout (some low ones are empty)
    float centreHz = 0.0f;  // its centre (40 Hz x 2^(index x semitones / 12))
    float curveX = 0.5f;    // its place along the playhead curves (Curves.h: its weights' centroid; the full band 0.5)
};

struct TimeBandLayout
{
    std::vector<TimeBand> bands;
    std::vector<float> weights;  // amplitude weights (square roots of the crossfade weights)
    float bandSemitones = 120.0f;

    // Builds the layout for an N-point stream (numBins = N / 2 + 1), with the band width
    // rounded to the nearest value of quantiseBandSemitones' grid (so every layout in use is
    // one the streams' rings were sized for). Not real-time safe.
    void build (int sampleRate, int fftSize, float bandSemitones);
    bool fullBand() const noexcept { return bands.size() == 1 && bands[0].fftSize > 0 && weights.empty(); }
};

// Every layout the time engine can use at one sample rate and stream size, from the full band
// (grid index 0) down to the narrowest band width: built once (not real-time safe) and shared
// by all voices of an instance, so a note-on only looks its layout up (building one costs
// 80..105 us). Rebuilding a table invalidates the layouts streams and windows point to: their
// voices need a new prepare() and the start-window cache a new generation.
class TimeBandLayoutTable
{
public:
    void build (int sampleRate, int fftSize, float narrowestBandSemitones);
    // The layout for grain shape s (timeBandSemitones on the grid), or for a band width; widths
    // narrower than the table's narrowest get the narrowest. Real-time safe.
    const TimeBandLayout& forShape (float shape) const noexcept;
    const TimeBandLayout& forSemitones (float semitones) const noexcept;
    int size() const noexcept { return static_cast<int> (layouts.size()); }
    const TimeBandLayout& at (int gridIndex) const noexcept { return layouts[static_cast<std::size_t> (gridIndex)]; }
    int sampleRate() const noexcept { return rate; }
    int fftSize() const noexcept { return streamSize; }
    std::size_t bytes() const noexcept;

private:
    std::vector<TimeBandLayout> layouts;  // [grid index]
    int rate = 0, streamSize = 0;
};

// Bandwidth (semitones) of the time engine at grain shape s (prototype shape_dims): 120 at 0.
float timeBandSemitones (float shape) noexcept;

// Band widths in use lie on a grid 2 % apart from 120 semitones down (inaudible steps):
// gridIndex 0 = 120; the value of index i is 120 / 1.02^i.
int bandSemitonesGridIndex (float semitones) noexcept;
float bandSemitonesFromGrid (int index) noexcept;
inline float quantiseBandSemitones (float semitones) noexcept { return bandSemitonesFromGrid (bandSemitonesGridIndex (semitones)); }

// What Classic splits the sound into at grain shape s (2026-11-07: the editor shows it, docs/art/
// classic_bands.html): its bands' width in semitones and how many there are at `sampleRate`,
// their centres 40 Hz x 2^(i x semitones / 12). Below shape 0.5 the time engine's (its width on
// the grid, centres up to the first past the Nyquist frequency: TimeBandLayout::build), from 0.5
// on the tiles' (whole semitones, centres below the Nyquist frequency: TileEngine::layoutBands);
// over the crossfade between them (0.4 .. 0.6) the one heard more. 120 semitones: one band, the
// whole sound (shape 0).
struct ClassicBands
{
    static constexpr double lowestHz = 40.0;
    float semitones = 120.0f;
    int count = 1;
    bool whole() const noexcept { return count <= 1; }
    double centreHz (int i) const noexcept;
};
ClassicBands classicBands (float shape, double sampleRate) noexcept;

} // namespace gss
