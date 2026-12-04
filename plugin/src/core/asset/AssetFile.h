#pragma once

// A slot asset on disk (the analysis cache, PRODUCT_SPEC §13): every field as it is in memory,
// little-endian, after a header; streamed through a sink / source so a caller can write to a
// file or to memory without a second copy of the asset. Reading checks every size against the
// header before allocating and the whole asset with validateSlotAsset after (a damaged or
// foreign file is refused, never trusted). Load time only (allocates).

#include "core/asset/SlotAsset.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace gss
{

class ByteSink
{
public:
    virtual ~ByteSink() = default;
    virtual bool write (const void* data, std::size_t bytes) = 0;
};

class ByteSource
{
public:
    virtual ~ByteSource() = default;
    virtual bool read (void* data, std::size_t bytes) = 0;  // false: fewer bytes left
};

// The format's version: files of another are refused (an analysis change bumps it, so old
// cache files are analysed again).
constexpr std::uint32_t assetFileVersion = 2;  // 2: the regions' noise corrections (S3-6)

bool writeSlotAsset (const SlotAsset& asset, ByteSink& sink);
// Fills `asset` (left empty on failure, with the reason in `error`).
bool readSlotAsset (ByteSource& source, SlotAsset& asset, std::string& error);

// A 64-bit hash of bytes (for cache keys; not cryptographic): the same input, the same value on
// every platform.
std::uint64_t hashBytes (const void* data, std::size_t bytes, std::uint64_t seed = 0) noexcept;

} // namespace gss
