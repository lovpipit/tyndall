#pragma once

// The analysis results on disk (PRODUCT_SPEC §13): one file per analysed sample, named by a
// hash of everything the analysis depends on (the audio at the host's rate, the rate, the
// keys and alignment, the analysis version); kept under a size limit, the least recently used
// going first. Load and store from the analysis thread only; a file that cannot be read or does
// not pass validation is ignored (and removed), so a damaged cache only costs an analysis.

#include "core/asset/AssetFile.h"

#include <juce_core/juce_core.h>

#include <atomic>
#include <cstdint>

class AnalysisCache
{
public:
    static constexpr juce::int64 defaultLimitBytes = juce::int64 { 2 } * 1024 * 1024 * 1024;  // 2 GB

    AnalysisCache (juce::File folder, juce::int64 limitBytes = defaultLimitBytes);
    // Per user, on the local machine (Windows: Local AppData; macOS: ~/Library/Caches).
    static juce::File defaultFolder();

    // The asset stored under `key` (its file touched: recently used), else false.
    bool load (std::uint64_t key, gss::SlotAsset& asset);
    // Written to a temporary file and renamed (a reader never sees half a file); then the
    // oldest files go until the folder is under the limit (this one kept). False if it could
    // not be written (no space, no folder: the analysis is simply not cached).
    bool store (std::uint64_t key, const gss::SlotAsset& asset);
    // Every cache file (the folder's .gssa files) removed.
    void clear();
    juce::File fileFor (std::uint64_t key) const;
    juce::int64 bytesUsed() const;
    const juce::File& folder() const noexcept { return dir; }

private:
    void evict (const juce::File& keep);

    juce::File dir;
    juce::int64 limit;
};
