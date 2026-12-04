#pragma once

// Transient split at load time (prototype proto/gss/transient.py, split_transients): every
// STFT cell (2048 / 512, periodic Hann) gets a transientness in [0, 1] from
// - a sudden rise: its level, smoothed over 5 bins, against the mean level of the 4 frames
//   before (silence before the first frame), 9 dB = fully;
// - a vertical shape: the median across 17 bins (a broadband event) against the median across
//   17 frames (a sustained sound), as a power share mapped from 0.3 .. 0.8;
// - not a spectral peak: a cell 4 .. 12 dB above the median of its 9 neighbouring bins is a
//   partial and stays (plucks and fast arpeggios keep their notes);
// their product, cells 100 dB below the loudest left out, then held one frame back and three
// forward (weights 0.5 / 1 / 1 / 0.7 / 0.4) so the attack and its first decay move together.
// Stereo uses one mask from the combined power (linked). The transient part is the inverse STFT
// of the masked spectra (normalised by the summed squared windows); the rest is the input minus
// it, so the two always add back to the input.

#include <atomic>

namespace gss
{

struct TransientOptions
{
    int fftSize = 2048;
    int hop = 512;
    float riseDb = 9.0f;
    int riseFrames = 4;
    int freqSmooth = 5;
    int kernel = 17;
    float vertLo = 0.3f, vertHi = 0.8f;
    float floorDb = 100.0f;
    int tonalKernel = 9;
    float tonalLoDb = 4.0f, tonalHiDb = 12.0f;
};

// Writes the transient part of each of the numChannels input channels (1 or 2; numSamples
// each, finite) into transient[channel]. Uses up to `threads` threads; the result does not
// depend on how many. Throws std::invalid_argument for bad options or input, and
// AnalysisCancelled (Parallel.h) once *cancel is set. Not real-time safe.
void splitTransients (const float* const* input, int numChannels, int numSamples, float* const* transient, int threads,
                      const TransientOptions& options = {}, const std::atomic<bool>* cancel = nullptr);

} // namespace gss
