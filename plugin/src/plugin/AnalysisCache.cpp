#include "plugin/AnalysisCache.h"

#include <algorithm>
#include <vector>

namespace
{
const juce::String extension = ".gssa";

struct FileSink final : gss::ByteSink
{
    juce::OutputStream& out;
    explicit FileSink (juce::OutputStream& o) : out (o) {}
    bool write (const void* data, std::size_t bytes) override { return out.write (data, bytes); }
};

struct FileSource final : gss::ByteSource
{
    juce::InputStream& in;
    explicit FileSource (juce::InputStream& i) : in (i) {}
    bool read (void* data, std::size_t bytes) override
    {
        auto* p = static_cast<char*> (data);
        while (bytes > 0)
        {
            const int piece = static_cast<int> (std::min<std::size_t> (bytes, 1 << 26));
            if (in.read (p, piece) != piece)
                return false;
            p += piece;
            bytes -= static_cast<std::size_t> (piece);
        }
        return true;
    }
};
} // namespace

AnalysisCache::AnalysisCache (juce::File folder, juce::int64 limitBytes) : dir (std::move (folder)), limit (std::max<juce::int64> (0, limitBytes))
{
}

juce::File AnalysisCache::defaultFolder()
{
#if JUCE_WINDOWS
    return juce::File::getSpecialLocation (juce::File::windowsLocalAppData).getChildFile ("Tyndall").getChildFile ("Analysis cache");
#elif JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Caches").getChildFile ("Tyndall");
#else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile (".cache").getChildFile ("granular-spectral-synth");
#endif
}

juce::File AnalysisCache::fileFor (std::uint64_t key) const
{
    return dir.getChildFile (juce::String::toHexString (static_cast<juce::int64> (key)).paddedLeft ('0', 16) + extension);
}

bool AnalysisCache::load (std::uint64_t key, gss::SlotAsset& asset)
{
    const juce::File file = fileFor (key);
    if (! file.existsAsFile())
        return false;
    bool ok = false;
    {
        juce::FileInputStream raw (file);
        if (raw.openedOk())
        {
            juce::BufferedInputStream in (raw, 1 << 20);
            FileSource source (in);
            std::string error;
            ok = gss::readSlotAsset (source, asset, error);
        }
    }
    if (! ok)
    {
        file.deleteFile();  // damaged or from another version: analysed again, stored anew
        return false;
    }
    file.setLastModificationTime (juce::Time::getCurrentTime());  // recently used
    return true;
}

bool AnalysisCache::store (std::uint64_t key, const gss::SlotAsset& asset)
{
    if (limit <= 0 || ! dir.createDirectory())
        return false;
    const juce::File file = fileFor (key);
    const juce::File part = file.withFileExtension (".part");
    bool ok = false;
    {
        part.deleteFile();
        juce::FileOutputStream out (part, 1 << 20);
        if (out.openedOk())
        {
            FileSink sink (out);
            ok = gss::writeSlotAsset (asset, sink);
            out.flush();
            ok = ok && out.getStatus().wasOk();
        }
    }
    if (! ok || ! part.moveFileTo (file))
    {
        part.deleteFile();
        return false;
    }
    evict (file);
    return true;
}

void AnalysisCache::clear()
{
    for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*" + extension))
        f.deleteFile();
}

juce::int64 AnalysisCache::bytesUsed() const
{
    juce::int64 total = 0;
    for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*" + extension))
        total += f.getSize();
    return total;
}

void AnalysisCache::evict (const juce::File& keep)
{
    auto files = dir.findChildFiles (juce::File::findFiles, false, "*" + extension);
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) {
        return a.getLastModificationTime() < b.getLastModificationTime();  // the least recently used first
    });
    juce::int64 total = 0;
    for (const auto& f : files)
        total += f.getSize();
    for (const auto& f : files)
    {
        if (total <= limit)
            break;
        if (f == keep)
            continue;
        total -= f.getSize();
        f.deleteFile();
    }
}
