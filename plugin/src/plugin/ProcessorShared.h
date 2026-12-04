#pragma once
// The processor's own helpers shared by its source files (PluginProcessor.cpp, ProcessorParameters.cpp,
// ProcessorState.cpp, ProcessorAnalysis.cpp): the parameter IDs, the state's identifiers and container,
// the FLAC coding of embedded samples, the choices' names. Private to the processor; include after
// PluginProcessor.h.

#include "plugin/PluginProcessor.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <thread>

namespace gssproc
{
namespace ids
{
inline const juce::ParameterID outputGain { "outputGain", 1 };
inline const juce::ParameterID attack { "attack", 1 };
inline const juce::ParameterID decay { "decay", 1 };
inline const juce::ParameterID sustain { "sustain", 1 };
inline const juce::ParameterID release { "release", 1 };
inline const juce::ParameterID velocityDepth { "velocityDepth", 1 };
inline const juce::ParameterID shape { "shape", 1 };
inline const juce::ParameterID position { "position", 1 };
inline const juce::ParameterID speed { "speed", 1 };
inline const juce::ParameterID spray { "spray", 1 };
inline const juce::ParameterID density { "density", 1 };
inline const juce::ParameterID grainLength { "grainLength", 1 };
inline const juce::ParameterID snap { "snap", 1 };
inline const juce::ParameterID protect { "transientProtect", 1 };
inline const juce::ParameterID keyRoot { "keyRoot", 1 };
inline const juce::ParameterID keyMode { "keyMode", 1 };
inline const juce::ParameterID sampleKey { "sampleKey", 1 };
inline const juce::ParameterID align { "align", 1 };
inline const juce::ParameterID sampleKeyB { "sampleKeyB", 1 };
inline const juce::ParameterID alignB { "alignB", 1 };
inline const juce::ParameterID mixB { "mixB", 1 };
inline const juce::ParameterID matchLevels { "matchLevels", 1 };
inline const juce::ParameterID gainA { "gainA", 1 };
inline const juce::ParameterID gainB { "gainB", 1 };
inline const juce::ParameterID layerMode { "layerMode", 1 };
inline const juce::ParameterID layers { "layers", 1 };
inline const juce::ParameterID randomAmount { "randomAmount", 1 };
inline const juce::ParameterID fixedSeed { "fixedSeed", 1 };
inline const juce::ParameterID onsetRandom { "onsetRandom", 1 };
inline const juce::ParameterID width { "width", 1 };
inline const juce::ParameterID balance { "tonalBalance", 1 };
inline const juce::ParameterID freezeOnRelease { "freezeOnRelease", 1 };
inline const juce::ParameterID filterType { "filterType", 1 };
inline const juce::ParameterID filterCutoff { "filterCutoff", 1 };
inline const juce::ParameterID filterResonance { "filterResonance", 1 };
inline const juce::ParameterID filterKeyTrack { "filterKeyTrack", 1 };
inline const juce::ParameterID filterVelocity { "filterVelocity", 1 };
// (2026-11-30, the user) Follow key gone (it could not be heard), Noise snap merged into Tune noise:
// both only read from projects and presets of before (keepOldNoiseSnap).
inline const juce::ParameterID oldFollow { "follow", 1 };
inline const juce::ParameterID oldNoiseSnap { "noiseSnap", 1 };
inline const juce::ParameterID noiseTune { "noiseTune", 1 };  // (2026-11-26) the noise and the attacks rung on the chord's / key's notes; (2026-11-30) and Noise snap
inline const juce::ParameterID snapSpeed { "snapSpeed", 1 };
inline const juce::ParameterID quality { "quality", 1 };
inline const juce::ParameterID lowLatency { "lowLatency", 1 };
inline const juce::ParameterID speedSync { "speedSync", 1 };
inline const juce::ParameterID speedBars { "speedBars", 1 };
inline const juce::ParameterID densitySync { "densitySync", 1 };
inline const juce::ParameterID densityNote { "densityNote", 1 };
inline const juce::ParameterID beatJump { "beatJump", 1 };
inline const juce::ParameterID beatJumpBeats { "beatJumpBeats", 1 };  // (to 2026-11-23; beatJumpEvery now)
inline const juce::ParameterID beatJumpEvery { "beatJumpEvery", 1 };
inline const juce::ParameterID positionHits { "positionHits", 1 };
inline const juce::ParameterID snapToChord { "snapToChord", 1 };  // (2026-11-25) Snap to the chord input's notes  // (2026-11-23) Position on the hits
inline const juce::ParameterID pitchRandom { "pitchRandom", 1 };
// The curves' knobs: "curveOffsetTilt" ... "curveABBend".
inline juce::ParameterID curve (int i, const char* what)
{
    static const char* names[] { "Offset", "Speed", "Freeze", "Spray", "Volume", "AB" };
    return { juce::String ("curve") + names[i] + what, 1 };
}
inline const juce::ParameterID limiter { "limiter", 1 };
inline const juce::ParameterID loudnessAlign { "loudnessAlign", 1 };  // PRODUCT_SPEC §18.6
inline const juce::ParameterID playheadMode { "playheadMode", 1 };
inline const juce::ParameterID runFree { "runFree", 1 };
inline const juce::ParameterID loop { "loop", 1 };  // (2026-11-21) a playhead past the timeline's end starts again from its start
inline const juce::ParameterID layerRandomOffset { "layerRandomOffset", 1 };
inline const juce::ParameterID layerRandomSpeed { "layerRandomSpeed", 1 };
inline const juce::ParameterID layerRandomSpray { "layerRandomSpray", 1 };
inline const juce::ParameterID grainEnvelope { "grainEnvelope", 1 };
inline const juce::ParameterID grainSkew { "grainSkew", 1 };
inline const juce::ParameterID grainSkewRandom { "grainSkewRandom", 1 };
inline const juce::ParameterID lengthJitter { "lengthJitter", 1 };
inline const juce::ParameterID volumeRandom { "volumeRandom", 1 };
inline const juce::ParameterID panRandom { "panRandom", 1 };
inline const juce::ParameterID reverseChance { "reverseChance", 1 };
inline const juce::ParameterID octaveChance { "octaveChance", 1 };
// Placement (stage 5a, PRODUCT_SPEC §18.3): the attacks' own cloud and Classic's whole-sample one.
inline const juce::ParameterID attackOwnPlace { "attackOwnPlace", 1 };
inline const juce::ParameterID attackPan { "attackPan", 1 };
inline const juce::ParameterID attackDistance { "attackDistance", 1 };
inline const juce::ParameterID attackSpread { "attackSpread", 1 };
inline const juce::ParameterID wholePan { "wholePan", 1 };
inline const juce::ParameterID wholeDistance { "wholeDistance", 1 };
inline const juce::ParameterID wholeSpread { "wholeSpread", 1 };
// Per layer (1 .. GssAudioProcessor::layerControls): "layer3Offset" and so on.
inline juce::ParameterID layer (int k, const char* what)
{
    return { "layer" + juce::String (k + 1) + what, 1 };
}
} // namespace ids

inline constexpr int stateVersion = 3;
inline const juce::Identifier samplePathId { "samplePath" };
inline const juce::Identifier sampleNameId { "sampleName" };
inline const juce::Identifier sampleScaleId { "sampleScale" };
inline const juce::Identifier samplePathBId { "samplePathB" };
inline const juce::Identifier sampleNameBId { "sampleNameB" };
inline const juce::Identifier sampleScaleBId { "sampleScaleB" };
inline const juce::Identifier embedSampleId { "embedSample" };
inline const juce::Identifier editorScaleId { "editorScale" };
inline const juce::Identifier editorFoldsId { "editorFolds" };
inline const juce::Identifier editorModeId { "editorMode" };
inline const juce::Identifier macrosStartedId { "macrosStarted" };
inline const juce::Identifier macroHomesId { "macroHomes" };
inline const juce::Identifier routesOffId { "routesOff" };
inline const juce::Identifier presetNameId { "presetName" };
inline const juce::Identifier presetEditedId { "presetEdited" };
// (2026-11-23) a whole preset's kind, style and notes: in its file and with the project
inline const juce::Identifier presetTypeId { "presetType" }, presetStyleId { "presetStyle" }, presetNotesId { "presetNotes" };
inline const juce::Identifier kindId { "kind" };
inline const juce::Identifier splitSeedId { "splitSeed" };
inline const juce::Identifier curvesId { "CURVES" }, curveId { "CURVE" }, pointsId { "points" };
inline const juce::Identifier clipsId { "CLIPS" }, clipId { "CLIP" };
// Bumped whenever the analysis changes what it computes: cached results of another version are
// analysed again.
inline constexpr int analysisVersion = 1;

// The project state and presets (S3-3): "GSSP", a version, the parameters' XML, then the
// samples saved with it (slot index, FLAC bytes; since the tracks' step 2 any of the slots).
// Older states are JUCE's binary XML alone.
inline const char containerMagic[4] { 'G', 'S', 'S', 'P' };

inline void writeContainer (juce::MemoryBlock& out, const juce::XmlElement& xml, const std::array<const juce::MemoryBlock*, gss::numClipSlots>& samples)
{
    out.reset();
    juce::MemoryOutputStream stream (out, false);
    stream.write (containerMagic, 4);
    stream.writeInt (1);
    const juce::String text = xml.toString (juce::XmlElement::TextFormat().singleLine());
    const auto utf8 = text.toUTF8();
    const auto length = static_cast<int> (utf8.sizeInBytes() - 1);
    stream.writeInt (length);
    stream.write (utf8.getAddress(), static_cast<std::size_t> (length));
    stream.writeInt (static_cast<int> (std::count_if (samples.begin(), samples.end(), [] (const auto* s) { return s != nullptr; })));
    for (int slot = 0; slot < gss::numClipSlots; ++slot)
        if (const auto* sample = samples[static_cast<std::size_t> (slot)])
        {
            stream.writeInt (slot);
            stream.writeInt64 (static_cast<juce::int64> (sample->getSize()));
            stream.write (sample->getData(), sample->getSize());
        }
}

inline std::array<const juce::MemoryBlock*, gss::numClipSlots> rawSamples (const std::array<std::shared_ptr<const juce::MemoryBlock>, gss::numClipSlots>& all)
{
    std::array<const juce::MemoryBlock*, gss::numClipSlots> out {};
    for (std::size_t s = 0; s < all.size(); ++s)
        out[s] = all[s].get();
    return out;
}

struct Container
{
    std::unique_ptr<juce::XmlElement> xml;
    std::array<std::shared_ptr<const juce::MemoryBlock>, gss::numClipSlots> sample;  // each slot's (A's first 0, B's 1)
};

inline Container readContainer (const void* data, int size)
{
    Container c;
    if (data == nullptr || size < 4)
        return c;
    if (std::memcmp (data, containerMagic, 4) != 0)
    {
        c.xml = juce::AudioProcessor::getXmlFromBinary (data, size);  // a state from before S3-3
        return c;
    }
    juce::MemoryInputStream in (data, static_cast<std::size_t> (size), false);
    in.skipNextBytes (4);
    if (in.readInt() != 1)
        return c;
    const int length = in.readInt();
    if (length < 0 || length > in.getNumBytesRemaining())
        return c;
    juce::MemoryBlock text;
    in.readIntoMemoryBlock (text, length);
    c.xml = juce::parseXML (text.toString());
    const int count = in.readInt();
    for (int i = 0; i < count && i < gss::numClipSlots; ++i)
    {
        const int slot = in.readInt();
        const juce::int64 bytes = in.readInt64();
        if (bytes < 0 || bytes > in.getNumBytesRemaining())
            break;
        auto block = std::make_shared<juce::MemoryBlock>();
        in.readIntoMemoryBlock (*block, static_cast<std::ptrdiff_t> (bytes));  // (JUCE's ssize_t: its own on Windows, the system's elsewhere)
        if (slot >= 0 && slot < gss::numClipSlots)
            c.sample[static_cast<std::size_t> (slot)] = std::move (block);
    }
    return c;
}

// The sample lossless (FLAC, 24 bits, its own rate); `scale` is set to its peak if it goes past
// full scale (it is stored divided by it).
inline std::shared_ptr<const juce::MemoryBlock> encodeFlac (const juce::AudioBuffer<float>& audio, double rate, float& scale)
{
    scale = std::max (1.0f, audio.getMagnitude (0, audio.getNumSamples()));
    auto block = std::make_shared<juce::MemoryBlock>();
    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::AudioFormatWriter> writer (flac.createWriterFor (new juce::MemoryOutputStream (*block, false),
                                                                           static_cast<double> (juce::roundToInt (rate)), 2, 24, {}, 0));
    if (writer == nullptr)
        return nullptr;
    juce::AudioBuffer<float> scaled;
    const juce::AudioBuffer<float>* source = &audio;
    if (scale > 1.0f)
    {
        scaled.makeCopyOf (audio);
        scaled.applyGain (1.0f / scale);
        source = &scaled;
    }
    if (! writer->writeFromAudioSampleBuffer (*source, 0, source->getNumSamples()))
        return nullptr;
    writer.reset();  // flushed into the block
    return block;
}

inline bool decodeFlac (const juce::MemoryBlock& block, float scale, juce::AudioBuffer<float>& audio, double& rate)
{
    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::AudioFormatReader> reader (flac.createReaderFor (new juce::MemoryInputStream (block, false), true));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0 || reader->lengthInSamples > (juce::int64 { 1 } << 31))
        return false;
    const auto length = static_cast<int> (reader->lengthInSamples);
    audio.setSize (2, length);
    audio.clear();
    if (! reader->read (&audio, 0, length, 0, true, reader->numChannels > 1))
        return false;
    if (reader->numChannels == 1)
        audio.copyFrom (1, 0, audio, 0, 0, length);
    if (std::isfinite (scale) && scale > 1.0f)
        audio.applyGain (scale);
    rate = reader->sampleRate;
    return true;
}
inline const juce::StringArray rootNames { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
inline const juce::StringArray modeNames { "Major", "Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian" };
inline const juce::StringArray alignNames { "Relative", "Same tonic", "No shift" };  // gss::AlignMode's order

// "Auto (detect)", then the 24 major / minor keys, C major, C minor, C# major ...
inline juce::StringArray sampleKeyNames()
{
    juce::StringArray names { "Auto (detect)" };
    for (int root = 0; root < 12; ++root)
    {
        names.add (rootNames[root] + " major");
        names.add (rootNames[root] + " minor");
    }
    return names;
}

inline const juce::StringArray playheadModeNames { "Retrigger", "Global sync", "Hold" };  // PlayheadMode's order
inline const juce::StringArray filterNames { "Off", "Low pass", "High pass", "Band pass", "Notch" };  // InstrumentSettings::Filter's order
inline const juce::StringArray qualityNames { "Eco", "Standard", "High" };
inline const juce::StringArray noteValueNames { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
inline constexpr double noteValueBeats[] { 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
inline const juce::StringArray envelopeNames { "Smooth", "Gaussian", "Trapezoid", "Percussive", "Reversed" };  // GrainEnvelope's

inline gss::PlayheadMode playheadModeOf (float value) noexcept
{
    return static_cast<gss::PlayheadMode> (std::clamp (juce::roundToInt (value), 0, 2));
}

inline bool sameKey (const gss::Key& a, const gss::Key& b) noexcept
{
    return a.rootPc == b.rootPc && a.mode == b.mode;
}

inline int keyCode (const gss::Key& k) noexcept
{
    return k.rootPc * 16 + static_cast<int> (k.mode);
}

inline juce::String keyName (const gss::Key& k)
{
    return rootNames[k.rootPc] + " " + modeNames[static_cast<int> (k.mode)].toLowerCase();
}

// Helper threads for the instrument's note-on fills: four where the machine has the cores (K6:
// two are enough at most shapes, four leave room at 0.4..0.5), fewer on small machines.
inline int helperCount()
{
    const int cores = static_cast<int> (std::thread::hardware_concurrency());
    return std::clamp (cores - 2, 1, 4);
}

// A test's own analysis cache folder (none: the default one).
inline juce::File& cacheFolderForTests()
{
    static juce::File folder;
    return folder;
}
} // namespace gssproc
