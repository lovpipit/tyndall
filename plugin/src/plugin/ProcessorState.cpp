// GssAudioProcessor: the project state, presets, the curves' points and the tracks' clips (split from PluginProcessor.cpp, 2026-11-09).

#include "plugin/PluginProcessor.h"
#include "plugin/ProcessorShared.h"
#include "plugin/SwitchParameter.h"
#include "plugin/ThreadPriority.h"
#include "core/Scale.h"
#include "core/asset/Parallel.h"  // AnalysisCancelled, parallelFor
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <thread>

using namespace gssproc;

static std::vector<juce::Point<float>> pointsOf (const juce::ValueTree& root, int curve)
{
    std::vector<juce::Point<float>> points;
    const auto node = root.getChildWithName (curvesId).getChildWithProperty ("index", curve);
    juce::StringArray pairs;
    pairs.addTokens (node.getProperty (pointsId).toString(), ";", "");
    for (const auto& pair : pairs)
    {
        const int comma = pair.indexOfChar (',');
        if (comma > 0)
            points.push_back ({ pair.substring (0, comma).getFloatValue(), pair.substring (comma + 1).getFloatValue() });
    }
    return points;
}

std::vector<juce::Point<float>> GssAudioProcessor::getCurvePoints (int curve) const
{
    return pointsOf (state.state, curve);
}

void GssAudioProcessor::setCurvePoints (int curve, std::vector<juce::Point<float>> points)
{
    if (curve < 0 || curve >= gss::PlayheadCurves::count)
        return;
    for (auto& p : points)
        p = { std::isfinite (p.x) ? std::clamp (p.x, 0.0f, 1.0f) : 0.0f, std::isfinite (p.y) ? std::clamp (p.y, -1.0f, 1.0f) : 0.0f };
    std::stable_sort (points.begin(), points.end(), [] (auto a, auto b) { return a.x < b.x; });
    if (points.size() > static_cast<std::size_t> (gss::Curve::maxPoints))
        points.resize (static_cast<std::size_t> (gss::Curve::maxPoints));
    juce::String text;
    for (const auto& p : points)
        text << (text.isEmpty() ? "" : ";") << juce::String (p.x, 4) << "," << juce::String (p.y, 4);
    auto curves = state.state.getOrCreateChildWithName (curvesId, nullptr);
    auto node = curves.getChildWithProperty ("index", curve);
    if (! node.isValid())
    {
        node = juce::ValueTree (curveId);
        node.setProperty ("index", curve, nullptr);
        curves.appendChild (node, nullptr);
    }
    node.setProperty (pointsId, text, nullptr);
    publishCurvePoints();
    markEdited();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

gss::Clip GssAudioProcessor::getClip (int slot) const
{
    gss::Clip c;
    const auto node = state.state.getChildWithName (clipsId).getChildWithProperty ("slot", std::clamp (slot, 0, numSlots - 1));
    if (! node.isValid())
        return c;
    c.start = static_cast<double> (node.getProperty ("start", 0.0));
    c.length = static_cast<double> (node.getProperty ("length", -1.0));
    c.from = static_cast<double> (node.getProperty ("from", 0.0));
    c.to = static_cast<double> (node.getProperty ("to", -1.0));
    c.followA = slot == slotB && static_cast<bool> (node.getProperty ("followA", false));
    return c;
}

void GssAudioProcessor::setClip (int slot, const gss::Clip& clip)
{
    slot = std::clamp (slot, 0, numSlots - 1);
    const auto fit = [] (double v, double fallback) { return std::isfinite (v) ? v : fallback; };
    auto all = state.state.getOrCreateChildWithName (clipsId, nullptr);
    auto node = all.getChildWithProperty ("slot", slot);
    if (! node.isValid())
    {
        node = juce::ValueTree (clipId);
        node.setProperty ("slot", slot, nullptr);
        all.appendChild (node, nullptr);
    }
    node.setProperty ("start", std::max (0.0, fit (clip.start, 0.0)), nullptr);
    node.setProperty ("length", fit (clip.length, -1.0), nullptr);
    node.setProperty ("from", std::max (0.0, fit (clip.from, 0.0)), nullptr);
    node.setProperty ("to", fit (clip.to, -1.0), nullptr);
    node.setProperty ("followA", slot == slotB && clip.followA, nullptr);
    publishClips();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

void GssAudioProcessor::publishClips()
{
    const juce::ScopedLock lock (clipsWriter);
    std::array<gss::Clip, gss::numClipSlots> all {};
    for (int s = 0; s < numSlots; ++s)
        all[static_cast<std::size_t> (s)] = getClip (s);
    clips.write (all);
}

void GssAudioProcessor::publishCurvePoints()
{
    const juce::ScopedLock lock (curvePointsWriter);
    CurvePoints all {};
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
    {
        const auto points = getCurvePoints (i);
        gss::Curve& c = all[static_cast<std::size_t> (i)];
        c.numPoints = static_cast<int> (std::min<std::size_t> (points.size(), gss::Curve::maxPoints));
        for (int k = 0; k < c.numPoints; ++k)
        {
            c.x[static_cast<std::size_t> (k)] = std::clamp (points[static_cast<std::size_t> (k)].x, 0.0f, 1.0f);
            c.y[static_cast<std::size_t> (k)] = std::clamp (points[static_cast<std::size_t> (k)].y, -1.0f, 1.0f);
        }
    }
    curvePoints.write (all);
}

juce::ValueTree GssAudioProcessor::parametersOnly()
{
    auto copy = state.copyState();
    for (const auto& id : { samplePathId, sampleNameId, sampleScaleId, samplePathBId, sampleNameBId, sampleScaleBId, embedSampleId, editorScaleId, editorFoldsId, editorModeId, kindId,
                            juce::Identifier ("stateVersion"), juce::Identifier ("withSample") })
        copy.removeProperty (id, nullptr);
    // (every slot's sample: only those there now are written back, so one taken off stays off)
    for (int s = 2; s < numSlots; ++s)
        for (const auto& name : { "samplePath", "sampleName", "sampleScale" })
            copy.removeProperty (juce::Identifier (name + juce::String (s)), nullptr);
    return copy;
}

namespace
{
// (A's and B's first as before; a track's further samples "samplePath2" and on)
juce::Identifier pathIdOf (int slot)
{
    return slot == GssAudioProcessor::slotA ? samplePathId : slot == GssAudioProcessor::slotB ? samplePathBId : juce::Identifier ("samplePath" + juce::String (slot));
}
juce::Identifier nameIdOf (int slot)
{
    return slot == GssAudioProcessor::slotA ? sampleNameId : slot == GssAudioProcessor::slotB ? sampleNameBId : juce::Identifier ("sampleName" + juce::String (slot));
}
juce::Identifier scaleIdOf (int slot)
{
    return slot == GssAudioProcessor::slotA ? sampleScaleId : slot == GssAudioProcessor::slotB ? sampleScaleBId : juce::Identifier ("sampleScale" + juce::String (slot));
}
} // namespace

void GssAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto copy = parametersOnly();
    copy.setProperty ("stateVersion", stateVersion, nullptr);
    std::array<int, numSlots> generation {};
    std::array<std::shared_ptr<const juce::MemoryBlock>, numSlots> requested;  // (a restored sample not reached yet)
    std::array<float, numSlots> requestedScale {};
    {
        const juce::ScopedLock lock (requestLock);
        for (int s = 0; s < numSlots; ++s)
        {
            const Request& r = request[static_cast<std::size_t> (s)];
            if (s == slotA || r.hasSource())
            {
                copy.setProperty (pathIdOf (s), r.file.getFullPathName(), nullptr);
                copy.setProperty (nameIdOf (s), r.name, nullptr);
            }
            generation[static_cast<std::size_t> (s)] = r.generation;
            requested[static_cast<std::size_t> (s)] = r.flac;
            requestedScale[static_cast<std::size_t> (s)] = r.flacScale;
        }
    }
    copy.setProperty (embedSampleId, embedSample.load(), nullptr);
    if (presetChanged.load())
        copy.setProperty (presetEditedId, true, nullptr);
    else
        copy.removeProperty (presetEditedId, nullptr);
    if (const float scale = editorScale.load(); scale > 0.0f)
        copy.setProperty (editorScaleId, scale, nullptr);
    if (const int folds = editorFolds.load(); folds >= 0)
        copy.setProperty (editorFoldsId, folds, nullptr);
    if (const int mode = editorMode.load(); mode >= 0)
        copy.setProperty (editorModeId, mode, nullptr);
    std::array<std::shared_ptr<const juce::MemoryBlock>, numSlots> flac;
    if (embedSample.load())
    {
        const juce::ScopedLock lock (embedLock);
        for (std::size_t s = 0; s < numSlots; ++s)
            if (embedded[s].flac != nullptr && embedded[s].generation == generation[s])
            {
                flac[s] = embedded[s].flac;
                copy.setProperty (scaleIdOf (static_cast<int> (s)), embedded[s].scale, nullptr);
            }
            else if (requested[s] != nullptr)
            {
                flac[s] = requested[s];  // as it came (the analysis has not reached it yet)
                copy.setProperty (scaleIdOf (static_cast<int> (s)), requestedScale[s], nullptr);
            }
    }
    if (auto xml = copy.createXml())
        writeContainer (destData, *xml, rawSamples (flac));
}

namespace
{
// A state or preset from before stage 4: noise and attacks followed the key by two amounts; now
// by one, the larger of them (the old two parameters taken out of the tree).
// A project or preset from before Auto level (PRODUCT_SPEC §18.6) keeps its level: the switch off
// for it (new ones have it on). Into the tree itself: replaceState puts a parameter it lacks back
// to its default.
// From before the tracks (2026-11-07): B over A by percentage, as it was.
void keepOldClips (juce::ValueTree& tree)
{
    if (tree.getChildWithName (clipsId).isValid())
        return;
    juce::ValueTree all (clipsId), b (clipId);
    b.setProperty ("slot", GssAudioProcessor::slotB, nullptr);
    b.setProperty ("followA", true, nullptr);
    all.appendChild (b, nullptr);
    tree.appendChild (all, nullptr);
}

void keepOldLevel (juce::ValueTree& tree)
{
    if (! tree.getChildWithProperty ("id", ids::loudnessAlign.getParamID()).isValid())
        tree.appendChild (juce::ValueTree ("PARAM", { { "id", ids::loudnessAlign.getParamID() }, { "value", 0.0f } }), nullptr);
}

// From before the motions' clocks (2026-11-08): every cloud's movement started with each note
// then (Retrig), so a project or preset from before keeps it so (new ones: Auto).
void keepOldClocks (juce::ValueTree& tree)
{
    for (int k = 0; k <= GssAudioProcessor::layerControls; ++k)
    {
        const juce::String id = k < GssAudioProcessor::layerControls ? ids::layer (k, "Clock").getParamID() : juce::String ("wholeClock");
        if (! tree.getChildWithProperty ("id", id).isValid())
            tree.appendChild (juce::ValueTree ("PARAM", { { "id", id }, { "value", static_cast<float> (gss::MotionClock::retrig) } }), nullptr);
    }
}

// From before the well's modes (2026-11-09): its sink, as it sounded (new instances: the black hole).
void keepOldWellMode (juce::ValueTree& tree)
{
    if (! tree.getChildWithProperty ("id", "wellMode").isValid())
        tree.appendChild (juce::ValueTree ("PARAM", { { "id", "wellMode" }, { "value", 0.0f } }), nullptr);
}

// From before the switches (2026-11-09): an effect or object was on while its amount (or its
// choice) was not 0; a project or preset from before keeps each as it was.
void keepOldSwitches (juce::ValueTree& tree)
{
    const auto valueOf = [&tree] (const juce::String& id) {
        const auto node = tree.getChildWithProperty ("id", id);
        return node.isValid() ? static_cast<double> (node.getProperty ("value", 0.0)) : 0.0;
    };
    const auto keep = [&tree, &valueOf] (const juce::String& id, const juce::String& from) {
        if (! tree.getChildWithProperty ("id", id).isValid())
            tree.appendChild (juce::ValueTree ("PARAM", { { "id", id }, { "value", std::abs (valueOf (from)) > 1.0e-6 ? 1.0f : 0.0f } }), nullptr);
    };
    for (int k = 0; k <= GssAudioProcessor::layerControls; ++k)
    {
        const juce::String id = k < GssAudioProcessor::layerControls ? "layer" + juce::String (k + 1) : juce::String ("whole");
        for (int e = 0; e < 5; ++e)
        {
            const juce::String key = GssAudioProcessor::effectKeys()[e];
            keep (id + key + "On", id + key);  // (Strip and Prism: their choice, Off = 0)
        }
    }
    keep ("wellOn", "wellAmount");
    keep ("fogOn", "fogAmount");
    keep ("stringsOn", "stringsAmount");
    for (int i = 0; i < gss::Room::maxPanes; ++i)
        keep ("glass" + juce::String (i + 1) + "On", "glass" + juce::String (i + 1) + "Amount");
}

// (2026-11-23) "Jump every (beats)", 1 .. 16, now "Jump every" in steps (note values first).
void keepOldJumpBeats (juce::ValueTree& tree)
{
    const auto old = tree.getChildWithProperty ("id", ids::beatJumpBeats.getParamID());
    if (! old.isValid())
        return;
    if (! tree.getChildWithProperty ("id", ids::beatJumpEvery.getParamID()).isValid())
    {
        const double v = static_cast<double> (old.getProperty ("value", 4.0));
        const int beats = std::isfinite (v) ? std::clamp (static_cast<int> (std::lround (v)), 1, 16) : 4;
        tree.appendChild (juce::ValueTree ("PARAM", { { "id", ids::beatJumpEvery.getParamID() }, { "value", static_cast<float> (5 + beats) } }), nullptr);
    }
    tree.removeChild (old, nullptr);
}

// From before 2026-11-19: an LFO's synced note value was a choice ("lfoNNote", in an order of its
// own); now a step of gssmod::syncNames ("lfoNBeat"), which a macro can hold.
void keepOldSyncNotes (juce::ValueTree& tree)
{
    for (int k = 0; k < gssmod::numLfos; ++k)
    {
        const juce::String id = "lfo" + juce::String (k + 1);
        const auto old = tree.getChildWithProperty ("id", id + "Note");
        if (! old.isValid())
            continue;
        if (! tree.getChildWithProperty ("id", id + "Beat").isValid())
        {
            const double v = static_cast<double> (old.getProperty ("value", 4.0));
            const int choice = std::isfinite (v) ? std::clamp (static_cast<int> (std::lround (v)), 0, gssmod::oldSyncChoices - 1) : 4;
            tree.appendChild (juce::ValueTree ("PARAM", { { "id", id + "Beat" }, { "value", static_cast<float> (gssmod::syncStepOfOldChoice[choice]) } }),
                              nullptr);
        }
        tree.removeChild (old, nullptr);
    }
}

// (2026-11-30, the user: "Noise snap merged into Tune noise; Follow is not needed, it cannot be
// heard") A project or preset of before: Tune noise the larger of its own and a quarter of Noise
// snap (GssAudioProcessor::tuneSnapReach; one that had only Noise snap sounds as it did); the
// routes that moved Noise snap (the slot Tune noise has now) a quarter as far; Follow, and the two
// it replaced at stage 4, dropped (the noise and the attacks stay where they are, its default).
// The macros' links: MacroLinks::fromTree.
void keepOldNoiseSnap (juce::ValueTree& tree)
{
    const auto valueOf = [] (const juce::ValueTree& node, double fallback) {
        const double v = node.isValid() ? static_cast<double> (node.getProperty ("value", fallback)) : fallback;
        return std::isfinite (v) ? v : fallback;
    };
    if (const auto snap = tree.getChildWithProperty ("id", ids::oldNoiseSnap.getParamID()); snap.isValid())
    {
        const double was = std::clamp (valueOf (snap, 0.0), 0.0, 100.0) / static_cast<double> (GssAudioProcessor::tuneSnapReach);
        auto tune = tree.getChildWithProperty ("id", ids::noiseTune.getParamID());
        const double merged = std::max (std::clamp (valueOf (tune, 0.0), 0.0, 100.0), was);
        if (tune.isValid())
            tune.setProperty ("value", merged, nullptr);
        else
            tree.appendChild (juce::ValueTree ("PARAM", { { "id", ids::noiseTune.getParamID() }, { "value", merged } }), nullptr);
        for (int k = 0; k < gssmod::numSlots; ++k)
        {
            const juce::String id = "mod" + juce::String (k + 1);
            if (juce::roundToInt (valueOf (tree.getChildWithProperty ("id", id + "Target"), 0.0)) != gssmod::noiseTune)
                continue;
            for (const char* what : { "Depth", "Offset" })
                if (auto node = tree.getChildWithProperty ("id", id + what); node.isValid())
                    node.setProperty ("value", valueOf (node, 0.0) / static_cast<double> (GssAudioProcessor::tuneSnapReach), nullptr);
        }
        tree.removeChild (snap, nullptr);
    }
    for (const char* id : { "follow", "noiseFollow", "transientFollow" })
        if (const auto node = tree.getChildWithProperty ("id", id); node.isValid())
            tree.removeChild (node, nullptr);
}
} // namespace

void GssAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const Container container = readContainer (data, sizeInBytes);
    if (container.xml == nullptr || ! container.xml->hasTagName (state.state.getType()))
        return;
    auto tree = juce::ValueTree::fromXml (*container.xml);
    keepOldNoiseSnap (tree);
    keepOldLevel (tree);
    keepOldClocks (tree);
    keepOldSwitches (tree);
    keepOldWellMode (tree);
    keepOldSyncNotes (tree);
    keepOldJumpBeats (tree);
    keepOldClips (tree);
    // Parameters missing from the saved state go back to their defaults (the others are set by
    // replaceState, without passing through the defaults, so no analysis starts for a key in
    // between).
    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
            if (! tree.getChildWithProperty ("id", ranged->getParameterID()).isValid())
                ranged->setValueNotifyingHost (ranged->getDefaultValue());
    struct Saved
    {
        juce::File file;
        juce::String name;
        float scale = 1.0f;
    };
    std::array<Saved, numSlots> saved;
    for (int s = 0; s < numSlots; ++s)
    {
        const juce::String path = tree.getProperty (pathIdOf (s)).toString();
        saved[static_cast<std::size_t> (s)] = { path.isNotEmpty() ? juce::File (path) : juce::File(), tree.getProperty (nameIdOf (s)).toString(),
                                                static_cast<float> (static_cast<double> (tree.getProperty (scaleIdOf (s), 1.0))) };
    }
    embedSample.store (static_cast<bool> (tree.getProperty (embedSampleId, true)));
    if (tree.hasProperty (editorScaleId))
        setEditorScale (static_cast<float> (tree.getProperty (editorScaleId)));
    setEditorFolds (tree.hasProperty (editorFoldsId) ? static_cast<int> (tree.getProperty (editorFoldsId)) : -1);
    setEditorMode (tree.hasProperty (editorModeId) ? static_cast<int> (tree.getProperty (editorModeId)) : -1);
    state.replaceState (tree);
    stateLoaded.store (true);
    publishMacros();
    macroHomesFromState();
    routesOffFromTree (state.state);
    {
        const juce::ScopedLock lock (presetNameLock);
        presetName = state.state.getProperty (presetNameId).toString();
    }
    presetChanged.store (static_cast<bool> (state.state.getProperty (presetEditedId, false)));
    for (const Part part : { Part::space, Part::fx, Part::macros })
        setPartPicked (part, {});
    splitSeed.store (static_cast<int> (tree.getProperty (splitSeedId, 0)) & 0xffff);
    publishCurvePoints();
    publishClips();
    for (int s = 0; s < numSlots; ++s)
    {
        const auto i = static_cast<std::size_t> (s);
        restoreSample (s, container.sample[i], saved[i].file, saved[i].name, saved[i].scale, "saved with the project");
    }
}

namespace
{
juce::File& presetFolderForTests()
{
    static juce::File folder;
    return folder;
}
// The root whose files from before have been put in place (once a root; message thread).
juce::File& tidiedRoot()
{
    static juce::File root;
    return root;
}

// Whether `folder` has a file `name` with one of the extensions.
bool hasNamed (const juce::File& folder, const juce::String& name, std::initializer_list<const char*> extensions)
{
    for (const char* e : extensions)
        if (folder.getChildFile (name + e).existsAsFile())
            return true;
    return false;
}

// A name for a file from before in `folder` that no file there has (with either extension): its
// own, else "name (old)", "name (old 2)" ...
juce::String freeName (const juce::File& folder, const juce::String& name, const juce::File& self, std::initializer_list<const char*> extensions)
{
    const auto taken = [&] (const juce::String& n) {
        for (const char* e : extensions)
            if (const auto f = folder.getChildFile (n + e); f.existsAsFile() && f != self)
                return true;
        return false;
    };
    if (! taken (name))
        return name;
    for (int i = 1; i < 1000; ++i)
        if (const juce::String n = name + (i == 1 ? juce::String (" (old)") : " (old " + juce::String (i) + ")"); ! taken (n))
            return n;
    return {};
}

// (2026-11-19) Files from before into their places: the whole presets loose in the root into
// Whole, renamed; each part's ".tynpart" renamed to its kind's extension. Nothing overwritten: a
// name there already, the one from before is called "name (old)". (JUCE's moveFileTo deletes a
// target that exists: each target is free first.) A move that fails leaves the file where it is.
void tidyOldPresets (const juce::File& root)
{
    using Part = GssAudioProcessor::Part;
    jassert (juce::MessageManager::getInstanceWithoutCreating() == nullptr || juce::MessageManager::existsAndIsCurrentThread());
    if (! root.isDirectory())
        return;
    const auto whole = root.getChildFile ("Whole");
    for (const auto& f : root.findChildFiles (juce::File::findFiles, false, juce::String ("*") + GssAudioProcessor::oldPresetExtension))
        if (const auto name = freeName (whole, f.getFileNameWithoutExtension(), {}, { GssAudioProcessor::presetExtension, GssAudioProcessor::oldPresetExtension });
            name.isNotEmpty() && whole.createDirectory())
            f.moveFileTo (whole.getChildFile (name + GssAudioProcessor::presetExtension));
    for (const Part part : { Part::space, Part::fx, Part::macros })
    {
        const auto folder = GssAudioProcessor::partFolder (part);
        for (const auto& f : folder.findChildFiles (juce::File::findFiles, false, juce::String ("*") + GssAudioProcessor::oldPartExtension))
            if (const auto name = freeName (folder, f.getFileNameWithoutExtension(), f, { GssAudioProcessor::partExtension (part), GssAudioProcessor::oldPartExtension });
                name.isNotEmpty())
                f.moveFileTo (folder.getChildFile (name + GssAudioProcessor::partExtension (part)));
    }
}
} // namespace

void GssAudioProcessor::setPresetFolderForTests (const juce::File& folder)
{
    presetFolderForTests() = folder;
    tidiedRoot() = juce::File();  // (its files from before put in place when it is first asked for)
}

juce::String GssAudioProcessor::presetPattern()
{
    return juce::String ("*") + presetExtension + ";*" + oldPresetExtension;
}

juce::String GssAudioProcessor::presetNameNow() const
{
    const juce::ScopedLock lock (presetNameLock);
    return presetName;
}

void GssAudioProcessor::presetIs (const juce::String& name)
{
    {
        const juce::ScopedLock lock (presetNameLock);
        presetName = name;
    }
    if (name.isNotEmpty())
        state.state.setProperty (presetNameId, name, nullptr);  // (kept with the project)
    else
        state.state.removeProperty (presetNameId, nullptr);
    presetChanged.store (false);
}

void GssAudioProcessor::presetRenamed (const juce::String& from, const juce::String& to)
{
    const juce::ScopedLock lock (presetNameLock);
    if (presetName != from)
        return;
    presetName = to;
    state.state.setProperty (presetNameId, to, nullptr);
}

bool GssAudioProcessor::presetCarriesSamples (const juce::File& file)
{
    // (the container's head: its mark, its version, its settings' length; after them how many samples)
    juce::FileInputStream in (file);
    char mark[4] {};
    if (! in.openedOk() || in.read (mark, 4) != 4 || std::memcmp (mark, containerMagic, 4) != 0 || in.readInt() != 1)
        return false;
    const int length = in.readInt();
    return length >= 0 && in.setPosition (12 + static_cast<juce::int64> (length)) && in.readInt() > 0;
}

bool GssAudioProcessor::discardPreset (const juce::File& file)
{
    if (! file.existsAsFile())
        return false;
    return presetFolderForTests() != juce::File() ? file.deleteFile() : file.moveToTrash();
}

juce::File GssAudioProcessor::legacyPresetFolder()
{
    if (presetFolderForTests() != juce::File())
        return presetFolderForTests().getChildFile ("from the old name");
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Granular Spectral Synth").getChildFile ("Presets");
}

juce::Array<juce::File> GssAudioProcessor::presetFilesIn (const juce::File& folder)
{
    // (2026-11-19: its own extension and the old one; one file a name, the new extension's first)
    juce::Array<juce::File> found;
    if (! folder.isDirectory())
        return found;
    for (const char* e : { presetExtension, oldPresetExtension })
        for (const auto& file : folder.findChildFiles (juce::File::findFiles, false, juce::String ("*") + e))
        {
            bool have = false;
            for (int i = 0; i < found.size() && ! have; ++i)
                have = found[i].getFileNameWithoutExtension().equalsIgnoreCase (file.getFileNameWithoutExtension());
            if (! have)
                found.add (file);
        }
    found.sort();
    return found;
}

juce::File GssAudioProcessor::factoryPresetFolder()
{
    if (presetFolderForTests() != juce::File())
        return presetFolderForTests().getChildFile ("Factory (built in)");
    // The bundle the plug-in's code is in: Contents/x86_64-win/<file> (the engine's, beside the
    // shell), Contents/MacOS/<file>; its Resources/Presets.
    const auto code = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    for (auto f = code.getParentDirectory(); f != f.getParentDirectory(); f = f.getParentDirectory())
        if (f.getFileName() == "Contents")
            return f.getChildFile ("Resources").getChildFile ("Presets");
    return code.getSiblingFile ("Presets");  // (the application: beside it)
}

juce::File GssAudioProcessor::artistsPresetFolder()
{
    return defaultPresetFolder().getChildFile ("Artists");
}

const juce::StringArray& GssAudioProcessor::presetTypes()
{
    static const juce::StringArray types { "Pad", "Bass", "Keys", "Lead", "Pluck", "Texture", "Drone", "Rhythm", "FX" };
    return types;
}

const juce::StringArray& GssAudioProcessor::presetStyles()
{
    static const juce::StringArray styles { "Ambient", "Cinematic", "Electronic", "Color Bass", "Lo-fi", "Pop", "Experimental", "Calm" };
    return styles;
}

GssAudioProcessor::PresetInfo GssAudioProcessor::presetInfoNow() const
{
    const auto& tree = state.state;
    return { tree.getProperty (presetTypeId).toString(), tree.getProperty (presetStyleId).toString(), tree.getProperty (presetNotesId).toString() };
}

void GssAudioProcessor::setPresetInfo (const PresetInfo& info)
{
    // (none of the three: not there at all, as a preset from before has it)
    const auto put = [this] (const juce::Identifier& id, const juce::String& text) {
        if (text.trim().isEmpty())
            state.state.removeProperty (id, nullptr);
        else
            state.state.setProperty (id, text.trim(), nullptr);
    };
    put (presetTypeId, info.type);
    put (presetStyleId, info.style);
    put (presetNotesId, info.notes);
}

GssAudioProcessor::PresetInfo GssAudioProcessor::readPresetInfo (const juce::File& file)
{
    // (the container's head and its settings; the samples after them not read)
    juce::FileInputStream in (file);
    char mark[4] {};
    if (! in.openedOk() || in.read (mark, 4) != 4 || std::memcmp (mark, containerMagic, 4) != 0 || in.readInt() != 1)
        return {};
    const int length = in.readInt();
    if (length <= 0 || length > in.getNumBytesRemaining())
        return {};
    juce::MemoryBlock text;
    in.readIntoMemoryBlock (text, length);
    const auto xml = juce::parseXML (text.toString());
    if (xml == nullptr)
        return {};
    return { xml->getStringAttribute (presetTypeId), xml->getStringAttribute (presetStyleId), xml->getStringAttribute (presetNotesId) };
}

juce::Array<juce::File> GssAudioProcessor::presetsToOffer (const juce::File& folder, const juce::File& legacy, int& fromLegacy)
{
    auto found = presetFilesIn (folder);
    fromLegacy = 0;
    if (legacy != folder && legacy.isDirectory())
    {
        auto old = legacy.findChildFiles (juce::File::findFiles, false, juce::String ("*") + oldPresetExtension);
        old.sort();
        const int own = found.size();
        for (const auto& file : old)
        {
            bool have = false;
            for (int i = 0; i < own && ! have; ++i)
                have = found[i].getFileNameWithoutExtension().equalsIgnoreCase (file.getFileNameWithoutExtension());
            if (! have)
            {
                found.add (file);
                ++fromLegacy;
            }
        }
    }
    return found;
}

juce::File GssAudioProcessor::presetRoot()
{
    const auto root = presetFolderForTests() != juce::File()
                          ? presetFolderForTests()
                          : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Tyndall").getChildFile ("Presets");
    if (tidyOldPresetFiles && tidiedRoot() != root)
    {
        tidiedRoot() = root;  // (first: partFolder asks for the root again)
        tidyOldPresets (root);
    }
    return root;
}

juce::File GssAudioProcessor::defaultPresetFolder()
{
    return presetRoot().getChildFile ("Whole");
}

bool GssAudioProcessor::savePreset (const juce::File& file, bool withSample, juce::String& error)
{
    auto tree = parametersOnly();
    tree.setProperty (kindId, "preset", nullptr);
    tree.removeProperty (macroHomesId, nullptr);  // (a project's: a preset's macros are at home where it has them)
    tree.removeProperty (presetNameId, nullptr);  // (a project's too: a preset is named by its file)
    tree.removeProperty (presetEditedId, nullptr);
    tree.setProperty ("stateVersion", stateVersion, nullptr);
    std::array<std::shared_ptr<const juce::MemoryBlock>, numSlots> flac;
    if (withSample)
    {
        // A's sample (it must be loaded), and B's if one is.
        std::array<Request, numSlots> r;
        {
            const juce::ScopedLock lock (requestLock);
            r = request;
        }
        for (int s = 0; s < numSlots; ++s)
        {
            const auto i = static_cast<std::size_t> (s);
            if (! r[i].hasSource() && (s != slotA || std::any_of (r.begin() + 2, r.end(), [] (const Request& q) { return q.hasSource(); })))
                continue;  // (A's first may be empty while another of A's is there)
            {
                const juce::ScopedLock lock (embedLock);
                if (embedded[i].flac != nullptr && embedded[i].generation == r[i].generation && r[i].generation > 0)
                {
                    flac[i] = embedded[i].flac;
                    tree.setProperty (scaleIdOf (s), embedded[i].scale, nullptr);
                }
            }
            if (flac[i] == nullptr)
            {
                const juce::String which = s == slotA ? juce::String ("the sample") : "sample " + r[i].name;
                error = r[i].generation > 0 && r[i].hasSource() ? which + " is still loading" : juce::String ("no sample is loaded");
                return false;
            }
            tree.setProperty (nameIdOf (s), r[i].name, nullptr);
            tree.setProperty (pathIdOf (s), r[i].file.getFullPathName(), nullptr);
        }
    }
    tree.setProperty ("withSample", std::any_of (flac.begin(), flac.end(), [] (const auto& f) { return f != nullptr; }), nullptr);
    auto xml = tree.createXml();
    juce::MemoryBlock data;
    if (xml == nullptr)
    {
        error = "the settings could not be written";
        return false;
    }
    writeContainer (data, *xml, rawSamples (flac));
    if (! file.getParentDirectory().createDirectory() || ! file.replaceWithData (data.getData(), data.getSize()))
    {
        error = "could not write " + file.getFullPathName();
        return false;
    }
    macrosAreHome();  // (what is here is that preset now)
    presetIs (file.getFileNameWithoutExtension());
    return true;
}

void GssAudioProcessor::newSound()
{
    // (and the setup's, not the sound's: the output's level, the chord input, low latency, the bend)
    static const juce::StringArray kept { "sampleKey", "sampleKeyB", "align", "alignB", "mixB",       "matchLevels", "gainA",    "gainB",
                                          "keyRoot",   "keyMode",    "outputGain", "chordChannel", "lowLatency", "bendRange", "bendSteps" };
    {
        // (the links first: nothing held while the parameters go back)
        const juce::ScopedLock lock (macroLinksLock);
        macroLinks.fromTree ({});
        macrosToState();
    }
    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter); ranged != nullptr && ! kept.contains (ranged->getParameterID()))
            if (std::abs (ranged->getValue() - ranged->getDefaultValue()) > 1.0e-7f)
            {
                ranged->beginChangeGesture();
                ranged->setValueNotifyingHost (ranged->getDefaultValue());
                ranged->endChangeGesture();
            }
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
        setCurvePoints (i, {});
    routesOffFromTree (juce::ValueTree (state.state.getType()));
    if (splitSeed.load() != 0)  // (the layers' split as a new instance has it)
    {
        splitSeed.store (0);
        state.state.setProperty (splitSeedId, 0, nullptr);
        wakeAnalysis();
    }
    applyStarterMacros (true);
    macrosAreHome();
    setPresetInfo ({});
    presetIs ({});
    for (int p = 0; p < 3; ++p)
        setPartPicked (static_cast<Part> (p), {});
}

bool GssAudioProcessor::loadPreset (const juce::File& file, juce::String& error)
{
    juce::MemoryBlock data;
    if (! file.loadFileAsData (data))
    {
        error = "could not read " + file.getFullPathName();
        return false;
    }
    const Container container = readContainer (data.getData(), static_cast<int> (data.getSize()));
    if (container.xml == nullptr || ! container.xml->hasTagName (state.state.getType()))
    {
        error = file.getFileName() + " is not a preset of this plug-in";
        return false;
    }
    auto tree = juce::ValueTree::fromXml (*container.xml);
    keepOldNoiseSnap (tree);
    keepOldLevel (tree);
    keepOldClocks (tree);
    keepOldSwitches (tree);
    keepOldWellMode (tree);
    keepOldSyncNotes (tree);
    keepOldJumpBeats (tree);
    // As the user's own changes (the host told): each parameter, its default if the preset has none.
    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
        {
            const auto saved = tree.getChildWithProperty ("id", ranged->getParameterID());
            const float value = saved.isValid() ? ranged->convertTo0to1 (static_cast<float> (static_cast<double> (saved.getProperty ("value"))))
                                                : ranged->getDefaultValue();
            ranged->beginChangeGesture();
            ranged->setValueNotifyingHost (value);
            ranged->endChangeGesture();
        }
    // Its curves' breakpoints and its layers' split, as the parameters.
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
        setCurvePoints (i, pointsOf (tree, i));
    stateLoaded.store (true);
    // Its macros' names and links (none: those of before let go).
    {
        const juce::ScopedLock lock (macroLinksLock);
        macroLinks.fromTree (tree.getChildWithName (gss::MacroLinks::treeId));
        macrosToState();
    }
    macrosAreHome();
    routesOffFromTree (tree);  // (its routes that are off)
    setPresetInfo ({ tree.getProperty (presetTypeId).toString(), tree.getProperty (presetStyleId).toString(), tree.getProperty (presetNotesId).toString() });
    const int seed = static_cast<int> (tree.getProperty (splitSeedId, 0)) & 0xffff;
    if (seed != splitSeed.load())
    {
        splitSeed.store (seed);
        state.state.setProperty (splitSeedId, seed, nullptr);
        wakeAnalysis();
    }
    // Saved with its samples: those (B none if it has none), where it put them on the tracks
    // (B over A from before the tracks); without: the samples stay where they are.
    const bool withSamples = std::any_of (container.sample.begin(), container.sample.end(), [] (const auto& b) { return b != nullptr; });
    if (withSamples)
    {
        keepOldClips (tree);
        for (int s = 0; s < numSlots; ++s)
        {
            const auto node = tree.getChildWithName (clipsId).getChildWithProperty ("slot", s);
            gss::Clip c;
            if (node.isValid())
            {
                c.start = static_cast<double> (node.getProperty ("start", 0.0));
                c.length = static_cast<double> (node.getProperty ("length", -1.0));
                c.from = static_cast<double> (node.getProperty ("from", 0.0));
                c.to = static_cast<double> (node.getProperty ("to", -1.0));
                c.followA = static_cast<bool> (node.getProperty ("followA", false));
            }
            setClip (s, c);
        }
    }
    if (withSamples)
        for (int s = 0; s < numSlots; ++s)
        {
            const auto i = static_cast<std::size_t> (s);
            const juce::String path = tree.getProperty (pathIdOf (s)).toString();
            const juce::String name = tree.getProperty (nameIdOf (s)).toString();
            if (container.sample[i] == nullptr)
            {
                clearSample (s);  // (only B: A's is there)
                continue;
            }
            restoreSample (s, container.sample[i], path.isNotEmpty() ? juce::File (path) : juce::File(),
                           name.isNotEmpty() ? name : file.getFileNameWithoutExtension(),
                           static_cast<float> (static_cast<double> (tree.getProperty (scaleIdOf (s), 1.0))), "from the preset");
        }
    for (const Part part : { Part::space, Part::fx, Part::macros })
        setPartPicked (part, {});
    presetIs (file.getFileNameWithoutExtension());
    return true;
}
