#pragma once

namespace gss
{

// Bins of one frame that move together: a region (layer streams) or neighbouring regions that
// move by the same number of bins (tile engine).
struct RegionRun
{
    int lo = 0, hi = 0;  // source bins [lo, hi)
    int delta = 0;       // bins moved
};

} // namespace gss
