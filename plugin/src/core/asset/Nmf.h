#pragma once

// Timbre layers at load time (prototype proto/gss/nmf.py): KL-divergence NMF of the linked
// magnitude V (frames x bins) into k spectral templates W and their activations H, by
// multiplicative updates, then sorted dark to bright by each template's log-frequency centroid.
// Each layer is the input times W[k] H[k] / sum_k W H, so the layers always add up to it.
//
// The model sum W H is never stored: each update recomputes it frame by frame (two passes over
// V per iteration), so the memory beyond V is a few templates. Frames are split into fixed
// blocks whose partial sums are added in order, so the result does not depend on the number
// of threads.

#include <atomic>
#include <cstdint>
#include <vector>

namespace gss
{

struct NmfResult
{
    std::vector<float> W;  // [bin][layer]
    std::vector<float> H;  // [layer][frame]
    std::vector<double> divergence;  // generalised KL divergence after each iteration (if asked for)
};

// V is [frame][bin] (numFrames x numBins, non-negative and finite); layers 1 .. 16; binHz for
// the centroids. Uses up to `threads` threads; the result does not depend on how many. Throws
// std::invalid_argument for bad sizes, and AnalysisCancelled (Parallel.h) once *cancel is set
// (checked every iteration).
NmfResult factorise (const float* V, int numFrames, int numBins, int layers, int iterations, double binHz, std::uint64_t seed,
                     int threads, bool trackDivergence = false, const std::atomic<bool>* cancel = nullptr);

} // namespace gss
