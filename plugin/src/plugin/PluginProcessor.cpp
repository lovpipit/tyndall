#include "plugin/PluginProcessor.h"
#include "plugin/PluginEditor.h"
#include "plugin/SwitchParameter.h"
#include "plugin/ProcessorShared.h"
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

// The rest of the processor is in ProcessorParameters.cpp, ProcessorState.cpp and ProcessorAnalysis.cpp.

GssAudioProcessor::GssAudioProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      state (*this, nullptr, "GSS", createLayout())
{
    macroLinks.prepare (state);  // (before the first read() below)
    addListener (this);          // (a control turned by hand: presetEdited)
    outputGainParam = read (ids::outputGain.getParamID());
    attackParam = read (ids::attack.getParamID());
    decayParam = read (ids::decay.getParamID());
    sustainParam = read (ids::sustain.getParamID());
    releaseParam = read (ids::release.getParamID());
    velocityDepthParam = read (ids::velocityDepth.getParamID());
    shapeParam = read (ids::shape.getParamID());
    positionParam = read (ids::position.getParamID());
    speedParam = read (ids::speed.getParamID());
    sprayParam = read (ids::spray.getParamID());
    densityParam = read (ids::density.getParamID());
    grainLengthParam = read (ids::grainLength.getParamID());
    snapParam = read (ids::snap.getParamID());
    protectParam = read (ids::protect.getParamID());
    keyRootParam = read (ids::keyRoot.getParamID());
    keyModeParam = read (ids::keyMode.getParamID());
    sampleKeyParam = read (ids::sampleKey.getParamID());
    alignParam = read (ids::align.getParamID());
    sampleKeyBParam = read (ids::sampleKeyB.getParamID());
    alignBParam = read (ids::alignB.getParamID());
    mixBParam = read (ids::mixB.getParamID());
    matchLevelsParam = read (ids::matchLevels.getParamID());
    gainAParam = read (ids::gainA.getParamID());
    gainBParam = read (ids::gainB.getParamID());
    layerModeParam = read (ids::layerMode.getParamID());
    randomAmountParam = read (ids::randomAmount.getParamID());
    fixedSeedParam = read (ids::fixedSeed.getParamID());
    onsetRandomParam = read (ids::onsetRandom.getParamID());
    widthParam = read (ids::width.getParamID());
    balanceParam = read (ids::balance.getParamID());
    freezeOnReleaseParam = read (ids::freezeOnRelease.getParamID());
    filterTypeParam = read (ids::filterType.getParamID());
    filterCutoffParam = read (ids::filterCutoff.getParamID());
    filterResonanceParam = read (ids::filterResonance.getParamID());
    filterKeyTrackParam = read (ids::filterKeyTrack.getParamID());
    filterVelocityParam = read (ids::filterVelocity.getParamID());
    snapSpeedParam = read (ids::snapSpeed.getParamID());
    qualityParam = read (ids::quality.getParamID());
    lowLatencyParam = read (ids::lowLatency.getParamID());
    speedSyncParam = read (ids::speedSync.getParamID());
    speedBarsParam = read (ids::speedBars.getParamID());
    densitySyncParam = read (ids::densitySync.getParamID());
    densityNoteParam = read (ids::densityNote.getParamID());
    beatJumpParam = read (ids::beatJump.getParamID());
    beatJumpEveryParam = read (ids::beatJumpEvery.getParamID());
    positionHitsParam = read (ids::positionHits.getParamID());
    snapToChordParam = read (ids::snapToChord.getParamID());
    pitchRandomParam = read (ids::pitchRandom.getParamID());
    for (int k = 0; k < gssmod::numLfos; ++k)
    {
        const juce::String id = "lfo" + juce::String (k + 1);
        auto& p = lfoParams[static_cast<std::size_t> (k)];
        p.shape = read (id + "Shape");
        p.rate = read (id + "Rate");
        p.sync = read (id + "Sync");
        p.beat = read (id + "Beat");
        p.retrigger = read (id + "Retrigger");
        p.drunk = read (id + "Drunk");
    }
    for (int k = 0; k < gssmod::numEnvelopes; ++k)
    {
        const juce::String id = "env" + juce::String (k + 1);
        auto& p = envelopeParams[static_cast<std::size_t> (k)];
        p.attack = read (id + "Attack");
        p.decay = read (id + "Decay");
        p.sustain = read (id + "Sustain");
        p.release = read (id + "Release");
    }
    for (int k = 0; k < gssmod::numMacros; ++k)
        macroParams[static_cast<std::size_t> (k)] = read ("macro" + juce::String (k + 1));
    for (int k = 0; k < gssmod::numSlots; ++k)
    {
        const juce::String id = "mod" + juce::String (k + 1);
        auto& p = slotParams[static_cast<std::size_t> (k)];
        p.source = read (id + "Source");
        p.target = read (id + "Target");
        p.depth = read (id + "Depth");
        p.offset = read (id + "Offset");
    }
    bendRangeParam = read ("bendRange");
    bendStepsParam = read ("bendSteps");
    for (int k = 0; k < gssmod::numLfos; ++k)
        lfos[static_cast<std::size_t> (k)].seed (k);  // (each its own random sequence)
    for (int t = 0; t < gssmod::numTargets; ++t)
    {
        modTargets[static_cast<std::size_t> (t)] = state.getParameter (gssmod::targetId (t));
        modTargetRaw[static_cast<std::size_t> (t)] = read (gssmod::targetId (t));
        jassert (modTargets[static_cast<std::size_t> (t)] != nullptr);
    }
    layersParam = read (ids::layers.getParamID());
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
    {
        curveTiltParams[static_cast<std::size_t> (i)] = read (ids::curve (i, "Tilt").getParamID());
        curveBendParams[static_cast<std::size_t> (i)] = read (ids::curve (i, "Bend").getParamID());
    }
    limiterParam = read (ids::limiter.getParamID());
    loudnessAlignParam = read (ids::loudnessAlign.getParamID());
    playheadModeParam = read (ids::playheadMode.getParamID());
    runFreeParam = read (ids::runFree.getParamID());
    loopParam = read (ids::loop.getParamID());
    layerRandomOffsetParam = read (ids::layerRandomOffset.getParamID());
    layerRandomSpeedParam = read (ids::layerRandomSpeed.getParamID());
    layerRandomSprayParam = read (ids::layerRandomSpray.getParamID());
    grainEnvelopeParam = read (ids::grainEnvelope.getParamID());
    grainSkewParam = read (ids::grainSkew.getParamID());
    grainSkewRandomParam = read (ids::grainSkewRandom.getParamID());
    lengthJitterParam = read (ids::lengthJitter.getParamID());
    volumeRandomParam = read (ids::volumeRandom.getParamID());
    panRandomParam = read (ids::panRandom.getParamID());
    reverseChanceParam = read (ids::reverseChance.getParamID());
    octaveChanceParam = read (ids::octaveChance.getParamID());
    for (int k = 0; k < spaceLayers; ++k)
    {
        auto& p = layerParams[static_cast<std::size_t> (k)];
        // (the playheads' own only for the first eight layers: past them the curves have them)
        if (k < layerControls)
        {
            p.offset = read (ids::layer (k, "Offset").getParamID());
            p.speed = read (ids::layer (k, "Speed").getParamID());
            p.freeze = read (ids::layer (k, "Freeze").getParamID());
            p.spray = read (ids::layer (k, "Spray").getParamID());
            p.volume = read (ids::layer (k, "Volume").getParamID());
            p.mixB = read (ids::layer (k, "MixB").getParamID());
        }
        p.mute = read (ids::layer (k, "Mute").getParamID());
        p.solo = read (ids::layer (k, "Solo").getParamID());
        p.pan = read (ids::layer (k, "Pan").getParamID());
        p.distance = read (ids::layer (k, "Distance").getParamID());
        p.spread = read (ids::layer (k, "Spread").getParamID());
        p.motion = read (ids::layer (k, "Motion").getParamID());
        p.flow = read (ids::layer (k, "Flow").getParamID());
        p.motionAmount = read (ids::layer (k, "MotionAmount").getParamID());
        p.clock = read (ids::layer (k, "Clock").getParamID());
        p.stretch = read (ids::layer (k, "Stretch").getParamID());
        p.stretchMode = read (ids::layer (k, "StretchMode").getParamID());
        p.strip = read (ids::layer (k, "Strip").getParamID());
        p.stripAmount = read (ids::layer (k, "StripAmount").getParamID());
        p.excite = read (ids::layer (k, "Excite").getParamID());
        p.disperse = read (ids::layer (k, "Disperse").getParamID());
        p.disperseOrder = read (ids::layer (k, "DisperseOrder").getParamID());
        p.prism = read (ids::layer (k, "Prism").getParamID());
        p.prismWidth = read (ids::layer (k, "PrismWidth").getParamID());
        p.prismAmount = read (ids::layer (k, "PrismAmount").getParamID());
        p.doppler = read (ids::layer (k, "Doppler").getParamID());
        p.stretchOn = read (ids::layer (k, "StretchOn").getParamID());
        p.stripOn = read (ids::layer (k, "StripOn").getParamID());
        p.exciteOn = read (ids::layer (k, "ExciteOn").getParamID());
        p.disperseOn = read (ids::layer (k, "DisperseOn").getParamID());
        p.prismOn = read (ids::layer (k, "PrismOn").getParamID());
        for (int e = 0; e < numGlitches; ++e)
        {
            p.glitchOn[static_cast<std::size_t> (e)] = read (ids::layer (k, (juce::String (glitchKeys()[e]) + "On").toRawUTF8()).getParamID());
            p.glitch[static_cast<std::size_t> (e)] = read (ids::layer (k, glitchKeys()[e]).getParamID());
        }
        p.crushMode = read (ids::layer (k, "CrushMode").getParamID());
        p.zipMode = read (ids::layer (k, "ZipMode").getParamID());
        p.exciteMode = read (ids::layer (k, "ExciteMode").getParamID());
    }
    attackOwnPlaceParam = read (ids::attackOwnPlace.getParamID());
    attackPanParam = read (ids::attackPan.getParamID());
    attackDistanceParam = read (ids::attackDistance.getParamID());
    attackSpreadParam = read (ids::attackSpread.getParamID());
    wholePanParam = read (ids::wholePan.getParamID());
    wholeDistanceParam = read (ids::wholeDistance.getParamID());
    wholeSpreadParam = read (ids::wholeSpread.getParamID());
    wholeMotionParam = read ("wholeMotion");
    wholeFlowParam = read ("wholeFlow");
    wholeMotionAmountParam = read ("wholeMotionAmount");
    wholeClockParam = read ("wholeClock");
    wholeStretchParam = read ("wholeStretch");
    wholeStretchModeParam = read ("wholeStretchMode");
    wholeStripParam = read ("wholeStrip");
    wholeStripAmountParam = read ("wholeStripAmount");
    wholeExciteParam = read ("wholeExcite");
    wholeExciteModeParam = read ("wholeExciteMode");
    wholeDisperseParam = read ("wholeDisperse");
    wholeDisperseOrderParam = read ("wholeDisperseOrder");
    wholePrismParam = read ("wholePrism");
    wholePrismWidthParam = read ("wholePrismWidth");
    wholePrismAmountParam = read ("wholePrismAmount");
    wholeDopplerParam = read ("wholeDoppler");
    wholeStretchOnParam = read ("wholeStretchOn");
    wholeStripOnParam = read ("wholeStripOn");
    wholeExciteOnParam = read ("wholeExciteOn");
    wholeDisperseOnParam = read ("wholeDisperseOn");
    wholePrismOnParam = read ("wholePrismOn");
    spaceWidthParam = read ("spaceWidth");
    spaceDepthParam = read ("spaceDepth");
    spaceSpreadParam = read ("spaceSpread");
    layersLowOffParam = read ("layersLowOff");
    layersHighOffParam = read ("layersHighOff");
    motionMasterParam = read ("motionMaster");
    for (int e = 0; e < 5; ++e)
        fxMasterParams[static_cast<std::size_t> (e)] = read (juce::String ("fx") + effectKeys()[e] + "Master");
    for (int e = 0; e < numGlitches; ++e)
    {
        const juce::String key = glitchKeys()[e];
        glitchMasterParams[static_cast<std::size_t> (e)] = read ("fx" + key + "Master");
        wholeGlitchOnParams[static_cast<std::size_t> (e)] = read ("whole" + key + "On");
        wholeGlitchParams[static_cast<std::size_t> (e)] = read ("whole" + key);
    }
    glitchAttacksParam = read ("glitchAttacks");
    wholeCrushModeParam = read ("wholeCrushMode");
    wholeZipModeParam = read ("wholeZipMode");
    wellOnParam = read ("wellOn");
    fogOnParam = read ("fogOn");
    stringsOnParam = read ("stringsOn");
    wellAmountParam = read ("wellAmount");
    wellXParam = read ("wellX");
    wellZParam = read ("wellDistance");
    wellSizeParam = read ("wellSize");
    wellModeParam = read ("wellMode");
    fogAmountParam = read ("fogAmount");
    fogTailParam = read ("fogTail");
    fogInKeyParam = read ("fogInKey");
    fogTuningParam = read ("fogTuning");
    chordChannelParam = read ("chordChannel");
    stringsAmountParam = read ("stringsAmount");
    stringsDistanceParam = read ("stringsDistance");
    stringsTuningParam = read ("stringsTuning");
    stringsDecayParam = read ("stringsDecay");
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        const juce::String id = "glass" + juce::String (i + 1);
        auto& p = paneParams[static_cast<std::size_t> (i)];
        p.amount = read (id + "Amount");
        p.x = read (id + "X");
        p.distance = read (id + "Distance");
        p.size = read (id + "Size");
        p.colour = read (id + "Colour");
        p.type = read (id + "Type");
        p.tone = read (id + "Tone");
        p.shift = read (id + "Shift");
        p.shiftMode = read (id + "ShiftMode");
        p.tuning = read (id + "Tuning");
        p.on = read (id + "On");
    }
    motionStaggerParam = read ("motionStagger");
    // The tracks (2026-11-07): each sample from the start at its own length (a project or preset
    // from before them puts B over A when it is opened: keepOldClips).
    {
        auto all = state.state.getOrCreateChildWithName (clipsId, nullptr);
        for (int s = 0; s < numSlots; ++s)
            if (! all.getChildWithProperty ("slot", s).isValid())
            {
                juce::ValueTree node (clipId);
                node.setProperty ("slot", s, nullptr);
                all.appendChild (node, nullptr);
            }
        publishClips();
    }
    setLatencySamples (reportedLatency());  // hosts may read it before activating the plug-in
    analysisCache = std::make_unique<AnalysisCache> (cacheFolderForTests() != juce::File() ? cacheFolderForTests() : AnalysisCache::defaultFolder());
    status.text = "No sample loaded";
    startAnalysis();
    startTimerHz (10);
#if GSS_VALIDATION_BUILD
    // A build for pluginval only (tools/build_validation.bat, its own folder; never shipped): it
    // opens with the samples named by GSS_VALIDATION_SAMPLE_A / _B loaded and a note held, so the
    // host checks reach the analysis and the engine (the shipped plug-in opens empty and silent).
    for (int s = 0; s < numSlots; ++s)
        if (const auto path = juce::SystemStats::getEnvironmentVariable (s == slotA ? "GSS_VALIDATION_SAMPLE_A" : "GSS_VALIDATION_SAMPLE_B", {});
            path.isNotEmpty())
            loadSample (juce::File (path), s);
    auditionStart (60);
#endif
}

float GssAudioProcessor::getShownSnap() const noexcept
{
    const float shown = shownSnap.load (std::memory_order_relaxed);
    return std::clamp (shown >= 0.0f ? shown : snapParam->load() / 100.0f, 0.0f, 1.0f);
}

float GssAudioProcessor::modded (int target) const noexcept
{
    const auto t = static_cast<std::size_t> (target);
    const float raw = modTargetRaw[t]->load();
    const float offset = modOffset[t];
    if (offset == 0.0f || modTargets[t] == nullptr)
        return raw;
    const auto& range = modTargets[t]->getNormalisableRange();
    return range.convertFrom0to1 (std::clamp (range.convertTo0to1 (raw) + offset, 0.0f, 1.0f));
}

void GssAudioProcessor::updateModulation (const juce::MidiBuffer& midi, int count, bool playing, double ppq) noexcept
{
    // The block's MIDI, for the sources (at the block's start: modulation moves per block).
    const int chordChannel = chordChannelWas;  // (this block's, as read at its start)
    for (const auto meta : midi)
    {
        if (meta.numBytes < 1 || meta.numBytes > 3)
            continue;
        const auto* d = meta.data;
        // (2026-11-26: the chord input's notes are the chord, not notes played: no envelope, LFO or
        // key moved by them)
        if (chordChannel > 0 && (d[0] & 0x0f) + 1 == chordChannel && (d[0] & 0xf0) != 0xf0)
            continue;
        const int type = d[0] & 0xf0, a = meta.numBytes > 1 ? d[1] : 0, b = meta.numBytes > 2 ? d[2] : 0;
        const auto forget = [this] (int note) {
            int kept = 0;
            for (int i = 0; i < modHeldCount; ++i)
                if (modHeld[static_cast<std::size_t> (i)].first != note)
                    modHeld[static_cast<std::size_t> (kept++)] = modHeld[static_cast<std::size_t> (i)];
            modHeldCount = kept;
        };
        const auto startNote = [this] (int note, float velocity) {
            lastVelocity = velocity;
            lastNote = note;
            for (auto& e : modEnvelopes)
                e.noteOn();
            for (int k = 0; k < gssmod::numLfos; ++k)
                if (lfoParams[static_cast<std::size_t> (k)].retrigger->load() > 0.5f)
                    lfos[static_cast<std::size_t> (k)].restart();
        };
        if (type == 0x90 && b > 0)
        {
            forget (a);
            if (modHeldCount == static_cast<int> (modHeld.size()))
            {
                std::copy (modHeld.begin() + 1, modHeld.end(), modHeld.begin());
                --modHeldCount;
            }
            modHeld[static_cast<std::size_t> (modHeldCount++)] = { a, static_cast<float> (b) / 127.0f };
            startNote (a, static_cast<float> (b) / 127.0f);
        }
        else if (type == 0x80 || type == 0x90)
        {
            const bool newest = modHeldCount > 0 && modHeld[static_cast<std::size_t> (modHeldCount - 1)].first == a;
            forget (a);
            if (newest && modHeldCount > 0)
                startNote (modHeld[static_cast<std::size_t> (modHeldCount - 1)].first, modHeld[static_cast<std::size_t> (modHeldCount - 1)].second);  // back to it
            else if (a == lastNote)
                for (auto& e : modEnvelopes)
                    e.noteOff();
        }
        else if (type == 0xb0 && (a == 123 || a == 120))
        {
            modHeldCount = 0;
            for (auto& e : modEnvelopes)
                e.noteOff();
        }
        else if (type == 0xb0 && a == 1)
            modWheel = static_cast<float> (b) / 127.0f;
        else if (type == 0xd0)
            aftertouch = static_cast<float> (a) / 127.0f;
        else if (type == 0xe0)
            pitchBendValue = std::clamp ((static_cast<float> ((b << 7) | a) - 8192.0f) / 8191.0f, -1.0f, 1.0f);
    }
    // The clocks.
    const double seconds = count / std::max (1.0, getSampleRate()), beatsPerSecond = blockBpm / 60.0;
    for (int k = 0; k < gssmod::numLfos; ++k)
    {
        const auto& p = lfoParams[static_cast<std::size_t> (k)];
        gssmod::Lfo& lfo = lfos[static_cast<std::size_t> (k)];
        lfo.setShape (static_cast<gssmod::LfoShape> (std::clamp (juce::roundToInt (p.shape->load()), 0, gssmod::numLfoShapes - 1)));
        lfo.setDrunk (p.drunk->load() > 0.5f);
        if (p.sync->load() > 0.5f)
        {
            const double beats = gssmod::syncBeats[gssmod::syncStepOf (p.beat->load())];  // (a macro may hold it)
            if (playing && p.retrigger->load() <= 0.5f)
                lfo.setPhase (ppq / beats);  // on the song's grid
            else
                lfo.advance (seconds * beatsPerSecond / beats);
        }
        else
            lfo.advance (seconds * p.rate->load());
        sourceValues[static_cast<std::size_t> (static_cast<int> (gssmod::Source::lfo1) + k)] = lfo.value();
    }
    for (int k = 0; k < gssmod::numEnvelopes; ++k)
    {
        const auto& p = envelopeParams[static_cast<std::size_t> (k)];
        auto& e = modEnvelopes[static_cast<std::size_t> (k)];
        e.advance (seconds, p.attack->load(), p.decay->load(), p.sustain->load() / 100.0f, p.release->load());
        sourceValues[static_cast<std::size_t> (static_cast<int> (gssmod::Source::env1) + k)] = e.value();
    }
    sourceValues[static_cast<std::size_t> (gssmod::Source::velocity)] = lastVelocity;
    sourceValues[static_cast<std::size_t> (gssmod::Source::modWheel)] = modWheel;
    sourceValues[static_cast<std::size_t> (gssmod::Source::aftertouch)] = aftertouch;
    sourceValues[static_cast<std::size_t> (gssmod::Source::key)] = std::clamp ((lastNote - 60) / 48.0f, -1.0f, 1.0f);
    sourceValues[static_cast<std::size_t> (gssmod::Source::pitchBend)] = pitchBendValue;
    // The matrix, in two passes (2026-11-18: the macros are targets). First what moves the macros
    // (any source but a macro): a macro stands where it is turned to plus that, 0..1, and as a
    // source it is that. Then the other targets.
    struct Used
    {
        int source = 0, target = 0;
        float depth = 0.0f, offset = 0.0f;
    };
    std::array<Used, gssmod::numSlots> used {};
    const int off = routesOff.load (std::memory_order_relaxed);
    // (summed apart and handed over whole: the interface reads modOffset, and must not find it
    // emptied or half summed)
    std::array<float, gssmod::numTargets> sum {};
    // (2026-11-28) A route adds its offset + its depth x its source's value: an LFO's own for each
    // route when its shape is Random each.
    const auto adds = [this] (const Used& u, int k) {
        float value = sourceValues[static_cast<std::size_t> (u.source)];
        if (u.source >= static_cast<int> (gssmod::Source::lfo1) && u.source < static_cast<int> (gssmod::Source::lfo1) + gssmod::numLfos)
            value = lfos[static_cast<std::size_t> (u.source - static_cast<int> (gssmod::Source::lfo1))].valueFor (k);
        return u.offset + u.depth * value;
    };
    for (int k = 0; k < gssmod::numSlots; ++k)
    {
        const auto& slot = slotParams[static_cast<std::size_t> (k)];
        auto& u = used[static_cast<std::size_t> (k)];
        u.source = std::clamp (juce::roundToInt (slot.source->load()), 0, gssmod::numSources - 1);
        const bool on = ((off >> k) & 1) == 0;
        u.depth = on ? slot.depth->load() / 100.0f : 0.0f;
        u.offset = on ? slot.offset->load() / 100.0f : 0.0f;
        u.target = std::clamp (juce::roundToInt (slot.target->load()), 0, gssmod::numTargets - 1);
        float now = 0.0f;
        if (u.source != 0 && (u.depth != 0.0f || u.offset != 0.0f) && gssmod::isMacroTarget (u.target) && ! gssmod::isMacroSource (u.source))
            sum[static_cast<std::size_t> (u.target)] += now = adds (u, k);
        routeNow[static_cast<std::size_t> (k)].store (now, std::memory_order_relaxed);
    }
    for (int k = 0; k < gssmod::numMacros; ++k)
    {
        macroLinks.setAdded (k, sum[static_cast<std::size_t> (gssmod::macroTarget1 + k)]);
        sourceValues[static_cast<std::size_t> (static_cast<int> (gssmod::Source::macro1) + k)] = macroLinks.macroValue (k);
    }
    for (int k = 0; k < gssmod::numSlots; ++k)
    {
        const auto& u = used[static_cast<std::size_t> (k)];
        if (u.source != 0 && (u.depth != 0.0f || u.offset != 0.0f) && ! gssmod::isMacroTarget (u.target))
        {
            const float now = adds (u, k);
            sum[static_cast<std::size_t> (u.target)] += now;
            routeNow[static_cast<std::size_t> (k)].store (now, std::memory_order_relaxed);
        }
    }
    modOffset = sum;
}

// ---- The routes: the matrix's slots as the interface makes them (docs/art/mod_assign.html).
bool GssAudioProcessor::canRoute (int source, int target) noexcept
{
    return source > 0 && source < gssmod::numSources && target >= 0 && target < gssmod::numTargets
           && ! (gssmod::isMacroSource (source) && gssmod::isMacroTarget (target));
}

std::vector<GssAudioProcessor::Route> GssAudioProcessor::routes() const
{
    std::vector<Route> found;
    for (int k = 0; k < gssmod::numSlots; ++k)
    {
        const auto& slot = slotParams[static_cast<std::size_t> (k)];
        if (const int source = juce::roundToInt (slot.source->load()); source > 0 && source < gssmod::numSources)
            found.push_back ({ k, source, std::clamp (juce::roundToInt (slot.target->load()), 0, gssmod::numTargets - 1), slot.depth->load() / 100.0f, routeOn (k),
                               slot.offset->load() / 100.0f });
    }
    return found;
}

int GssAudioProcessor::routeFor (int source, int target) const
{
    for (const auto& r : routes())
        if (r.source == source && r.target == target)
            return r.slot;
    return -1;
}

namespace
{
void setByHand (juce::RangedAudioParameter* parameter, float value)
{
    if (parameter == nullptr)
        return;
    const float place = parameter->convertTo0to1 (value);
    if (std::abs (parameter->getValue() - place) < 1.0e-7f)
        return;
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost (place);
    parameter->endChangeGesture();
}
} // namespace

int GssAudioProcessor::addRoute (int source, int target, float depth)
{
    if (! canRoute (source, target))
        return -1;
    int slot = routeFor (source, target);
    if (slot < 0)
    {
        for (int k = 0; k < gssmod::numSlots && slot < 0; ++k)
            if (juce::roundToInt (slotParams[static_cast<std::size_t> (k)].source->load()) <= 0)
                slot = k;
        if (slot < 0)
            return -1;
        const juce::String id = "mod" + juce::String (slot + 1);
        setRouteOn (slot, true);
        // (its target and depth before its source: nothing is heard of it until it is whole)
        setByHand (state.getParameter (id + "Target"), static_cast<float> (target));
        setByHand (state.getParameter (id + "Depth"), std::clamp (depth, -1.0f, 1.0f) * 100.0f);
        setByHand (state.getParameter (id + "Offset"), 0.0f);
        setByHand (state.getParameter (id + "Source"), static_cast<float> (source));
        return slot;
    }
    setRouteDepth (slot, depth);
    return slot;
}

void GssAudioProcessor::setRouteDepth (int slot, float depth)
{
    if (slot >= 0 && slot < gssmod::numSlots)
        setByHand (state.getParameter ("mod" + juce::String (slot + 1) + "Depth"), std::clamp (depth, -1.0f, 1.0f) * 100.0f);
}

void GssAudioProcessor::setRouteRange (int slot, float offset, float depth)
{
    if (slot < 0 || slot >= gssmod::numSlots)
        return;
    const juce::String id = "mod" + juce::String (slot + 1);
    setByHand (state.getParameter (id + "Offset"), std::clamp (offset, -1.0f, 1.0f) * 100.0f);
    setByHand (state.getParameter (id + "Depth"), std::clamp (depth, -1.0f, 1.0f) * 100.0f);
}

void GssAudioProcessor::removeRoute (int slot)
{
    if (slot < 0 || slot >= gssmod::numSlots)
        return;
    const juce::String id = "mod" + juce::String (slot + 1);
    setByHand (state.getParameter (id + "Source"), 0.0f);
    setByHand (state.getParameter (id + "Depth"), 0.0f);
    setByHand (state.getParameter (id + "Offset"), 0.0f);
    setRouteOn (slot, true);
}

void GssAudioProcessor::setRouteOn (int slot, bool on)
{
    if (slot < 0 || slot >= gssmod::numSlots)
        return;
    const int before = routesOff.load(), now = on ? before & ~(1 << slot) : before | (1 << slot);
    if (now == before)
        return;
    routesOff.store (now);
    markEdited();
    if (now != 0)
        state.state.setProperty (routesOffId, now, nullptr);  // (kept with the project and in presets)
    else
        state.state.removeProperty (routesOffId, nullptr);
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

void GssAudioProcessor::routesOffFromTree (const juce::ValueTree& tree)
{
    const int off = static_cast<int> (tree.getProperty (routesOffId, 0)) & ((1 << gssmod::numSlots) - 1);
    routesOff.store (off);
    if (state.state != tree)
    {
        if (off != 0)
            state.state.setProperty (routesOffId, off, nullptr);
        else
            state.state.removeProperty (routesOffId, nullptr);
    }
}

int GssAudioProcessor::limiterLength (bool lowLatency, double sampleRate) noexcept
{
    const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    return 1 + static_cast<int> (std::lround ((lowLatency ? 0.0005 : 0.0015) * rate));
}

int GssAudioProcessor::reportedLatency() const noexcept
{
    const bool low = lowLatencyParam != nullptr && lowLatencyParam->load() > 0.5f;
    return (low ? lowLatencySamples : latencySamples) + (low ? limiterLengthLow : limiterLengthNormal) - 1;
}

float GssAudioProcessor::levelAlignGain (double soundingRmsDb) noexcept
{
    if (! (soundingRmsDb > -150.0))
        return 1.0f;
    return juce::Decibels::decibelsToGain (static_cast<float> (std::clamp (levelTargetDb - soundingRmsDb, -36.0, 12.0)));
}

void GssAudioProcessor::timerCallback()
{
    const int wanted = reportedLatency();
    if (getLatencySamples() != wanted)
        setLatencySamples (wanted);  // (hosts are told; some apply it at their next restart)
    if (++logTicks % 5 == 0)  // (twice a second)
        pollTestLog();
}

// Test logs (TestRecorder.h, ARCHITECTURE 13.16).
namespace
{
juce::File& testLogFolderForTests()
{
    static juce::File folder;
    return folder;
}
}

juce::File GssAudioProcessor::testLogBaseFolder()
{
    if (testLogFolderForTests() != juce::File())
        return testLogFolderForTests();
    // (the home folder, not the documents: those are often synced to a cloud drive, which would
    // be sent a file that grows all the while and the user's test logs with it)
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Tyndall").getChildFile ("Test logs");
}

void GssAudioProcessor::setTestLogFolderForTests (const juce::File& folder)
{
    testLogFolderForTests() = folder;
}

namespace
{
double& testLogLongestForTests()
{
    static double seconds = 0.0;
    return seconds;
}
}

void GssAudioProcessor::setTestLogLongestSecondsForTests (double seconds)
{
    testLogLongestForTests() = seconds;
}

bool GssAudioProcessor::startTestLog (const juce::String& notes)
{
    const juce::ScopedLock lock (logLock);
    if (testLog.on())
        return false;
    const auto zh = [] (const char* utf8) { return juce::String (juce::CharPointer_UTF8 (utf8)); };
    const Status status = getStatus();
    juce::String info;
    info << JucePlugin_Name << " " << JucePlugin_VersionString << " (" << getWrapperTypeDescription (wrapperType) << ")\n";
    info << zh ("宿主：") << juce::PluginHostType().getHostDescription() << "  " << juce::PluginHostType::getHostPath() << "\n";
    info << zh ("采样率：") << juce::String (getSampleRate(), 0) << zh ("，宿主报的块长：") << getBlockSize() << zh (" 个采样，插件报的延迟：")
         << getLatencySamples() << zh (" 个采样") << (isNonRealtime() ? zh ("，离线渲染") : juce::String()) << "\n";
    info << zh ("系统：") << juce::SystemStats::getOperatingSystemName() << "\n";
    info << zh ("处理器：") << juce::SystemStats::getCpuModel() << zh ("，") << juce::SystemStats::getNumPhysicalCpus() << zh (" 核 / ")
         << juce::SystemStats::getNumCpus() << zh (" 线程，内存 ") << juce::SystemStats::getMemorySizeInMegabytes() << " MB\n";
    info << zh ("辅助线程：") << helperCount() << "\n";
    info << zh ("A 轨：") << status.text << "\n";
    if (status.textB.isNotEmpty())
        info << zh ("B 轨：") << status.textB << "\n";
    const std::unique_ptr<juce::XmlElement> xml (parametersOnly().createXml());
    return testLog.start (testLogBaseFolder(), info, notes, xml.get(), getParameters(), getSampleRate());
}

void GssAudioProcessor::stopTestLog (const juce::String& notes)
{
    const juce::ScopedLock lock (logLock);
    testLog.stop (notes);
}

void GssAudioProcessor::logBaseline() noexcept
{
    logSlot = active != nullptr && ! active->empty ? active : nullptr;
    logLast = logSlot != nullptr ? active->instrument.stats() : gss::Instrument::Stats {};
}

void GssAudioProcessor::pollTestLog()
{
    const juce::ScopedLock lock (logLock);
    // A file whose name begins with "record" in the base folder (the first by name): there, a
    // run; gone, its end.
    const juce::File base = testLogBaseFolder();
    juce::File marker;
    if (base.isDirectory())
        for (const juce::File& file : base.findChildFiles (juce::File::findFiles, false))
            if (file.getFileName().startsWithIgnoreCase ("record") && (marker == juce::File() || file.getFileName().compareIgnoreCase (marker.getFileName()) < 0))
                marker = file;
    const bool wanted = marker != juce::File();
    const auto notesOf = [] (const juce::File& file) { return file.getSize() < 65536 ? file.loadFileAsString() : juce::String(); };
    // Blocks processed since the last look: the audio runs (a host only looking the plug-in over
    // starts no run, and makes no folder).
    const std::uint32_t seen = blocksSeen.load (std::memory_order_relaxed);
    const bool audio = seen != logBlocksSeen;
    logBlocksSeen = seen;
    // A run at its longest (however it was started): ended; the file still there starts no other.
    const double longest = testLogLongestForTests() > 0.0 ? testLogLongestForTests() : testLogLongestSeconds;
    if (testLog.on() && (testLog.seconds() > longest || testLog.wallSeconds() > longest + 600.0 || testLog.bytes() > testLogMostBytes))
    {
        const juce::String limit (juce::CharPointer_UTF8 ("（录到了上限，自动停了：20 分钟的声音，或 300 MB。要再录：先拿走 record 文件，再放回来。）"));
        stopTestLog ((wanted ? notesOf (marker) : logMarkerNotes) + "\n" + limit);
        logByMarker = false;
    }
    if (wanted && ! logMarkerSeen)
    {
        if (audio)
        {
            logMarkerSeen = true;
            logMarkerNotes = notesOf (marker);
            logByMarker = startTestLog (logMarkerNotes);
        }
    }
    else if (wanted && logByMarker)
        logMarkerNotes = notesOf (marker);  // (written on while it runs: the summary has the last)
    else if (! wanted && logMarkerSeen)
    {
        logMarkerSeen = false;
        if (logByMarker)
            stopTestLog (logMarkerNotes);
        logByMarker = false;
        logMarkerNotes = {};
    }
}

// The block just processed, into the test log (the audio thread; testLog.begin() said yes).
void GssAudioProcessor::noteLogBlock (const juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, bool bypassed) noexcept
{
    testLog.markEnd();  // (the block's own work ends here)
    TestRecorder::Block& b = testLog.block();
    b.offline = isNonRealtime();
    b.bypassed = bypassed;
    for (const auto meta : midi)
    {
        if (meta.numBytes != 3 || bypassed)  // (bypassed: the notes go by unheard)
            continue;
        const int type = meta.data[0] & 0xf0, note = meta.data[1], value = meta.data[2];
        if (type == 0x90 && value > 0)
        {
            ++b.notesOn;
            testLog.event (TestRecorder::Kind::noteOn, note, static_cast<float> (value) / 127.0f, meta.samplePosition);
        }
        else if (type == 0x80 || type == 0x90)
        {
            ++b.notesOff;
            testLog.event (TestRecorder::Kind::noteOff, note, 0.0f, meta.samplePosition);
        }
    }
    const GssSlot* slot = active != nullptr && ! active->empty ? active : nullptr;
    if (slot != logSlot)  // another instrument (built for a new sample, key, layer count ...): its counters from zero
    {
        if (slot != nullptr)
        {
            b.built = true;
            testLog.event (TestRecorder::Kind::built, 0, 0.0f);
        }
        logSlot = slot;
        logLast = {};
    }
    if (slot != nullptr && ! bypassed)
    {
        // This block's part of the engine's counters (one that started over counts from zero).
        const gss::Instrument::Stats now = slot->instrument.stats();
        const bool fresh = now.restarts < logLast.restarts || now.notes < logLast.notes || now.fills < logLast.fills || now.renderMs < logLast.renderMs;
        const gss::Instrument::Stats was = fresh ? gss::Instrument::Stats {} : logLast;
        logLast = now;
        b.restarts = now.restarts - was.restarts;
        b.lateNotes = now.lateNotes - was.lateNotes;
        b.fills = now.fills - was.fills;
        b.fillsHere = now.fillsHere - was.fillsHere;
        b.slowWaits = now.slowWaits - was.slowWaits;
        b.changes = now.changes - was.changes;
        b.framesAtOnce = static_cast<std::int32_t> (now.fillFrames - was.fillFrames);
        b.framesAheadHere = static_cast<std::int32_t> (now.aheadFrames - was.aheadFrames);
        b.framesAgain = static_cast<std::int32_t> (now.againFrames - was.againFrames);
        b.grainsHeld = std::max (0, now.heldGrains - was.heldGrains);
        b.grainsMoved = std::max (0, now.displacedGrains - was.displacedGrains);
        b.tileWorkHere = static_cast<float> (now.tileWorkHere - was.tileWorkHere);
        b.takenBack = now.aheadHereNow;
        b.renderMs = static_cast<float> (now.renderMs - was.renderMs);
        b.voicesMs = static_cast<float> (now.voicesMs - was.voicesMs);
        b.fadingMs = static_cast<float> (now.fadingMs - was.fadingMs);
        b.liveMs = static_cast<float> (now.liveMs - was.liveMs);
        b.changeMs = static_cast<float> (now.changeMs - was.changeMs);
        b.restartMs = static_cast<float> (now.restartMs - was.restartMs);
        b.fillMs = static_cast<float> (now.fillMs - was.fillMs);
        b.aheadMs = static_cast<float> (now.aheadMs - was.aheadMs);
        b.waitMs = static_cast<float> (now.waitMs - was.waitMs);
        b.grainMs = static_cast<float> (now.grainMs - was.grainMs);
        b.grains = now.grainsNow;
        b.grainSamples = static_cast<std::int32_t> (now.grainSamples - was.grainSamples);
        b.crushedSamples = static_cast<std::int32_t> (now.crushedSamples - was.crushedSamples);
        b.matrixSamples = static_cast<std::int32_t> (now.matrixSamples - was.matrixSamples);
        b.steppedSamples = static_cast<std::int32_t> (now.steppedSamples - was.steppedSamples);
        b.bentSamples = static_cast<std::int32_t> (now.bentSamples - was.bentSamples);
        b.grainsLeftOut = static_cast<std::int32_t> ((now.thinnedGrains - was.thinnedGrains) + (now.gatedGrains - was.gatedGrains));
        b.grainsAtLimit = static_cast<std::int32_t> (now.gatedGrains - was.gatedGrains);
        b.grainKeep = static_cast<float> (now.grainKeep);
        b.tilePlanMs = static_cast<float> (now.tilePlanMs - was.tilePlanMs);
        b.tileNowMs = static_cast<float> (now.tileNowMs - was.tileNowMs);
        b.roomMs = static_cast<float> (now.roomMs - was.roomMs);
        b.voices = slot->instrument.soundingVoices();
        // The controls as the engine got them (with the modulation).
        b.shape = modded (gssmod::shape);
        b.position = modded (gssmod::position);
        b.speed = modded (gssmod::speed);
        b.spray = modded (gssmod::spray);
        b.snap = modded (gssmod::snap);
    }
    b.peak = buffer.getNumChannels() > 0 ? buffer.getMagnitude (0, buffer.getNumSamples()) : 0.0f;
    testLog.end();
}

GssAudioProcessor::~GssAudioProcessor()
{
    removeListener (this);
    stopTimer();
    stopTestLog();
    stopAnalysis();
#if GSS_VALIDATION_BUILD
    if (const auto log = juce::SystemStats::getEnvironmentVariable ("GSS_VALIDATION_LOG", {}); log.isNotEmpty())
    {
        const auto s = getStatus();
        juce::File (log).appendText (juce::String (validationBlocks.load()) + " blocks, " + juce::String (validationAudible.load()) + " sounding, "
                                     + juce::String (validationNonFinite.load()) + " not finite, peak "
                                     + juce::String (juce::Decibels::gainToDecibels (validationPeak.load(), -120.0f), 1) + " dB RMS; A '" + s.text
                                     + "'; B '" + s.textB + "'\n");
    }
#endif
    dropSlots();
    workers.stop();
}

bool GssAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

// The release, and after it the room's ring (the fog's up to 28 s, the strings', the frosted and
// shattered glass's): a host that stops rendering at the tail's end would cut them off.
double GssAudioProcessor::getTailLengthSeconds() const
{
    if (releaseParam == nullptr)
        return 0.5;
    return static_cast<double> (releaseParam->load()) + gss::room::tailSeconds (roomSettings());
}

// The room's objects as the parameters have them (each only while switched on, 2026-11-09).
gss::Room GssAudioProcessor::roomSettings() const noexcept
{
    const auto on = [] (const gss::ParamRead& p) { return p->load() > 0.5f; };
    gss::Room room;
    room.fog = { on (fogOnParam) ? fogAmountParam->load() / 100.0f : 0.0f, fogTailParam->load() / 100.0f, fogInKeyParam->load() / 100.0f,
                 juce::roundToInt (fogTuningParam->load()) == 1 };
    room.strings = { on (stringsOnParam) ? stringsAmountParam->load() / 100.0f : 0.0f, stringsDistanceParam->load() / 100.0f,
                     juce::roundToInt (stringsTuningParam->load()) == 1 ? gss::StringTuning::chord : gss::StringTuning::key, stringsDecayParam->load() / 100.0f };
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        const auto& p = paneParams[static_cast<std::size_t> (i)];
        room.panes[static_cast<std::size_t> (i)] = { on (p.on) ? p.amount->load() / 100.0f : 0.0f,
                                                    p.x->load() / 100.0f,
                                                    p.distance->load() / 100.0f,
                                                    p.size->load() / 100.0f,
                                                    static_cast<gss::GlassColour> (std::clamp (juce::roundToInt (p.colour->load()), 0, 5)),
                                                    static_cast<gss::GlassType> (std::clamp (juce::roundToInt (p.type->load()), 0, 4)),
                                                    p.tone->load() / 100.0f,
                                                    p.shift->load(),
                                                    juce::roundToInt (p.shiftMode->load()) == 1,
                                                    juce::roundToInt (p.tuning->load()) == 1 };
    }
    return room.used();
}

gss::Key GssAudioProcessor::currentKey() const noexcept
{
    gss::Key key;
    key.rootPc = std::clamp (juce::roundToInt (keyRootParam->load()), 0, 11);
    key.mode = static_cast<gss::Mode> (std::clamp (juce::roundToInt (keyModeParam->load()), 0, 5));
    return key;
}

int GssAudioProcessor::currentAlignCode (int slot) const noexcept
{
    // (a track's further samples: their key detected, aligned as the track's first is)
    const bool b = trackOf (slot) == slotB;
    const int chosen = slot < 2 ? std::clamp (juce::roundToInt ((b ? sampleKeyBParam : sampleKeyParam)->load()), 0, 24) : 0;
    const int mode = std::clamp (juce::roundToInt ((b ? alignBParam : alignParam)->load()), 0, 2);
    return chosen * 3 + mode;
}

int GssAudioProcessor::wantedAlignCode (int slot) const noexcept
{
    return requestHasSource[static_cast<std::size_t> (slot)].load() ? currentAlignCode (slot) : -1;
}

int GssAudioProcessor::currentSplitCode() const noexcept
{
    // (the snap speed in 10 ms steps) x 32 + layers, then the split seed in the low 16 bits
    const int retune = std::clamp (juce::roundToInt (snapSpeedParam->load() / 10.0f), 0, 100);
    return (retune * 32 + std::clamp (juce::roundToInt (layersParam->load()), 2, 16)) * 65536 + (splitSeed.load() & 0xffff);
}

bool GssAudioProcessor::wantsClassic() const noexcept
{
    return layerModeParam->load() > 0.5f;
}

int GssAudioProcessor::wantedRandomSteps() const noexcept
{
    return std::clamp (juce::roundToInt (pitchRandomParam->load()), 0, 3);
}

gss::PrismCopies GssAudioProcessor::wantedPrismCopies() const noexcept
{
    // (the layers the split makes: a chord on a layer that does not exist needs no copies)
    gss::PrismCopies copies {};
    if (wantsClassic())
        return copies;
    const int layers = std::min (spaceLayers, layersParam != nullptr ? std::clamp (juce::roundToInt (layersParam->load()), 2, 16) : layerControls);
    // (2026-11-09: only while its prism is switched on; then a stored Off, from before the switch,
    // as the first chord, as the settings have it)
    for (int k = 0; k < layers; ++k)
        if (const auto& p = layerParams[static_cast<std::size_t> (k)]; p.prism != nullptr && p.prismOn != nullptr && p.prismOn->load() > 0.5f)
            copies[static_cast<std::size_t> (k)] = static_cast<std::uint8_t> (
                gss::particle::prismVoices (static_cast<gss::PrismChord> (std::clamp (juce::roundToInt (p.prism->load()), 1, static_cast<int> (gss::PrismChord::chord)))));
    return copies;
}

gss::GrainPlace GssAudioProcessor::underMaster (const gss::GrainPlace& own, float widthPct, float depthPct, float spreadPct) noexcept
{
    // (at 100 / 0 / 100 the place as it is, to the bit: x * 1, z + 0, s * 1)
    gss::GrainPlace g;
    g.x = std::clamp (own.x * (widthPct / 100.0f), -1.0f, 1.0f);
    g.z = std::clamp (own.z + depthPct / 100.0f, 0.0f, 1.0f);
    g.spread = std::clamp (own.spread * (spreadPct / 100.0f), 0.0f, 1.0f);
    return g;
}

gss::GrainPlace GssAudioProcessor::ownUnderMaster (const gss::GrainPlace& shown, float widthPct, float depthPct, float spreadPct) noexcept
{
    gss::GrainPlace g;
    g.x = std::clamp (shown.x / std::max (0.05f, widthPct / 100.0f), -1.0f, 1.0f);
    g.z = std::clamp (shown.z - depthPct / 100.0f, 0.0f, 1.0f);
    g.spread = std::clamp (shown.spread / std::max (0.05f, spreadPct / 100.0f), 0.0f, 1.0f);
    return g;
}

void GssAudioProcessor::splitAgain()
{
    const int seed = (splitSeed.load() + 1) & 0xffff;
    splitSeed.store (seed);
    state.state.setProperty (splitSeedId, seed, nullptr);
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    wakeAnalysis();
}

gss::InstrumentSettings GssAudioProcessor::settingsFor (const GssSlot& slot) const noexcept
{
    gss::InstrumentSettings s;
    s.clips = clips.read();
    s.grains.shape = modded (gssmod::shape);
    // Position over the tracks' timeline (A's length while A is where it loads).
    const double timeline = slot.instrument.timelineSeconds (s) > 0.0 ? slot.instrument.timelineSeconds (s) : slot.lengthSeconds;
    s.grains.startSec = modded (gssmod::position) / 100.0 * timeline;
    s.grains.speed = modded (gssmod::speed);
    s.grains.spraySec = modded (gssmod::spray);
    s.grains.overlap = modded (gssmod::density);
    s.grains.lengthScale = modded (gssmod::grainLength);
    s.snapStrength = modded (gssmod::snap) / 100.0f;
    s.transientProtect = modded (gssmod::protect) / 100.0f;
    s.attackSec = attackParam->load();
    s.decaySec = decayParam->load();
    s.sustain = sustainParam->load() / 100.0f;
    s.releaseSec = releaseParam->load();
    s.playheadMode = playheadModeOf (playheadModeParam->load());
    s.runFree = runFreeParam->load() > 0.5f;
    s.loop = loopParam->load() > 0.5f;
    s.positionOnHits = positionHitsParam->load() > 0.5f;
    s.snapToChord = snapToChordParam->load() > 0.5f;
    s.layerRandom.offsetSec = modded (gssmod::layerRandomOffset);
    s.layerRandom.speedOctaves = layerRandomSpeedParam->load();
    s.layerRandom.sprayOctaves = layerRandomSprayParam->load();
    s.grains.envelope = static_cast<gss::GrainEnvelope> (std::clamp (juce::roundToInt (grainEnvelopeParam->load()), 0, envelopeNames.size() - 1));
    s.grains.skew = grainSkewParam->load() / 100.0f;
    s.grains.skewRandom = grainSkewRandomParam->load() / 100.0f;
    s.grains.lengthJitter = lengthJitterParam->load() / 100.0f;
    s.grains.volumeRandomDb = modded (gssmod::volumeRandom);
    s.grains.balanceRandom = modded (gssmod::panRandom) / 100.0f;
    s.grains.reverseProbability = reverseChanceParam->load() / 100.0f;
    s.grains.octaveProbability = octaveChanceParam->load() / 100.0f;
    s.mixB = modded (gssmod::mixB) / 100.0f;
    s.matchLevels = matchLevelsParam->load() > 0.5f;
    s.gainA = juce::Decibels::decibelsToGain (gainAParam->load(), -60.0f);
    s.gainB = juce::Decibels::decibelsToGain (gainBParam->load(), -60.0f);
    s.layerMode = wantsClassic() ? gss::LayerMode::classic : gss::LayerMode::modern;
    // S3-6: the voice.
    s.fixedSeed = fixedSeedParam->load() > 0.5f;
    s.width = modded (gssmod::width) / 100.0f;
    const float balance = modded (gssmod::balance) / 100.0f;  // + more tonal, - more noise
    s.pitchedGain = balance < 0.0f ? 1.0f + balance : 1.0f;
    s.noiseGain = balance > 0.0f ? 1.0f - balance : 1.0f;
    s.freezeOnRelease = freezeOnReleaseParam->load() > 0.5f;
    s.filter = static_cast<gss::InstrumentSettings::Filter> (std::clamp (juce::roundToInt (filterTypeParam->load()), 0, 4));
    s.filterHz = modded (gssmod::filterCutoff);
    s.filterResonance = modded (gssmod::filterResonance) / 100.0f;
    s.filterKeyTrack = filterKeyTrackParam->load() / 100.0f;
    s.filterVelocity = filterVelocityParam->load() / 100.0f;
    s.velocityDepth = velocityDepthParam->load();  // (the level's; the filter takes the velocity as played)
    // (2026-11-30, the user: "Noise snap merged; Follow not needed, it cannot be heard") One knob,
    // Tune noise: Noise snap's light pull of the noise's peaks onto the key comes in over its first
    // quarter (all of it from there on), the comb over all of it. The noise and the attacks stay
    // where they are as the key moves (Follow 0, as its default was).
    const float tune = std::clamp (modded (gssmod::noiseTune) / 100.0f, 0.0f, 1.0f);
    s.noiseFollow = s.transientFollow = 0.0f;
    s.noiseSnap = std::min (1.0f, tuneSnapReach * tune);
    s.noiseTune = tune;
    s.quality = static_cast<gss::InstrumentSettings::Quality> (std::clamp (juce::roundToInt (qualityParam->load()), 0, 2));
    s.randomSteps = std::min (wantedRandomSteps(), slot.randomStepsPrepared);
    // Total randomness: every random amount scaled; the onsets' randomness.
    const float r = modded (gssmod::randomAmount) / 100.0f;
    s.grains.onsetJitter = std::clamp (onsetRandomParam->load() / 100.0f * r, 0.0f, 1.0f);
    if (r != 1.0f)
    {
        s.grains.spraySec = std::min (static_cast<double> (gss::Instrument::maxSpraySec), s.grains.spraySec * r);
        s.grains.lengthJitter = std::min (0.9f, s.grains.lengthJitter * r);
        s.grains.volumeRandomDb *= r;
        s.grains.balanceRandom = std::min (1.0f, s.grains.balanceRandom * r);
        s.grains.skewRandom = std::min (2.0f, s.grains.skewRandom * r);
        s.grains.reverseProbability = std::min (1.0f, s.grains.reverseProbability * r);
        s.grains.octaveProbability = std::min (1.0f, s.grains.octaveProbability * r);
        s.layerRandom.offsetSec *= r;
        s.layerRandom.speedOctaves *= r;
        s.layerRandom.sprayOctaves *= r;
    }
    // Tempo sync: the whole sample in so many bars; grains every note value (their randomness
    // the timing random's).
    const double beat = 60.0 / std::max (1.0, blockBpm);
    if (speedSyncParam->load() > 0.5f && timeline > 0.0)
        s.grains.speed = std::min (gss::Instrument::maxSpeed,
                                   timeline / (std::clamp (juce::roundToInt (speedBarsParam->load()), 1, 64) * blockBeatsPerBar * beat));
    if (densitySyncParam->load() > 0.5f)
    {
        float durationMs = 0.0f, semitones = 0.0f;
        gss::shapeDims (s.grains.shape, durationMs, semitones);
        const double grain = durationMs / 1000.0 * s.grains.lengthScale;
        const double every = noteValueBeats[std::clamp (juce::roundToInt (densityNoteParam->load()), 0, 5)] * beat;
        s.grains.overlap = static_cast<float> (std::clamp (grain / every, 0.1, 16.0));
    }
    const CurvePoints& points = curvePoints.read();
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
    {
        gss::Curve& c = s.curves[i];
        c = points[static_cast<std::size_t> (i)];
        static constexpr int tiltTarget[] { gssmod::curveOffsetTilt, gssmod::curveSpeedTilt, -1, -1, gssmod::curveVolumeTilt, gssmod::curveABTilt };
        c.tilt = (tiltTarget[i] >= 0 ? modded (tiltTarget[i]) : curveTiltParams[static_cast<std::size_t> (i)]->load()) / 100.0f;
        c.bend = curveBendParams[static_cast<std::size_t> (i)]->load() / 100.0f;
    }
    // Solo: any soloed layer (of the ones this sample has) silences the others; mute always.
    const int numLayers = slot.asset != nullptr ? slot.asset->numLayers : 0;
    // (2026-11-10: every layer has its own mute, solo and place, up to sixteen; the playheads' own
    // controls only while there are at most eight layers: past that the curves have the playheads
    // and the volumes, and a layer's gain here is only whether it sounds.)
    const int layers = std::min (numLayers, spaceLayers);
    const bool ownPlayheads = numLayers <= layerControls;
    bool anySolo = false;
    for (int k = 0; k < layers; ++k)
        anySolo = anySolo || layerParams[static_cast<std::size_t> (k)].solo->load() > 0.5f;
    // (2026-11-25) The layers off from the bottom and the top: layer k sounds as far as its share
    // (k .. k + 1 of numLayers) is left between the two, faded across it.
    const float lowOff = std::clamp (layersLowOffParam->load() / 100.0f, 0.0f, 1.0f) * static_cast<float> (numLayers);
    const float highOn = (1.0f - std::clamp (layersHighOffParam->load() / 100.0f, 0.0f, 1.0f)) * static_cast<float> (numLayers);
    const auto window = [lowOff, highOn] (int k) {
        return std::clamp (static_cast<float> (k + 1) - lowOff, 0.0f, 1.0f) * std::clamp (highOn - static_cast<float> (k), 0.0f, 1.0f);
    };
    for (int k = 0; k < layers; ++k)
    {
        const auto& p = layerParams[static_cast<std::size_t> (k)];
        gss::LayerPlayhead& layer = s.layers[static_cast<std::size_t> (k)];
        const bool silent = p.mute->load() > 0.5f || (anySolo && p.solo->load() <= 0.5f);
        if (ownPlayheads)
        {
            layer.offsetSec = p.offset->load();
            layer.speedScale = p.speed->load();
            layer.frozen = p.freeze->load() > 0.5f;
            layer.sprayScale = p.spray->load();
            layer.gain = silent ? 0.0f : juce::Decibels::decibelsToGain (modded (gssmod::layerVolume1 + k), -60.0f) * window (k);
            layer.mixB = modded (gssmod::layerMixB1 + k) / 100.0f;
        }
        else
            layer.gain = silent ? 0.0f : window (k);
        s.places[static_cast<std::size_t> (k)] = underMaster ({ p.pan->load() / 100.0f, p.distance->load() / 100.0f, p.spread->load() / 100.0f },
                                                             spaceWidthParam->load(), spaceDepthParam->load(), spaceSpreadParam->load());
    }
    s.attackOwnPlace = attackOwnPlaceParam->load() > 0.5f;
    s.attackPlace = { attackPanParam->load() / 100.0f, attackDistanceParam->load() / 100.0f, attackSpreadParam->load() / 100.0f };
    s.wholePlace = { wholePanParam->load() / 100.0f, wholeDistanceParam->load() / 100.0f, wholeSpreadParam->load() / 100.0f };
    // How they move (stage 5b): breathing once a bar at the host's tempo; the layers' clouds
    // staggered along their paths by Motion stagger (the whole sound's one cloud not).
    {
        const double bar = blockBeatsPerBar * 60.0 / std::max (20.0, blockBpm);
        shownBarSec.store (static_cast<float> (bar), std::memory_order_relaxed);
        for (int k = 0; k < spaceLayers; ++k)
            s.motions[static_cast<std::size_t> (k)] = motionAt (k, bar);
        s.wholeMotion = motionAt (-1, bar);
    }
    // Their material (stage 5c): stretch, strip, excite. Each
    // only while switched on (2026-11-09); a layer's amounts under ALL LAYERS' masters (x 1 at 100 %).
    // (the masters are targets of the matrix since 2026-11-13: with what it adds)
    const auto master = [this] (int e) { return modded (gssmod::fxMaster1 + e) / 100.0f; };
    const auto on = [] (const gss::ParamRead& p) { return p->load() > 0.5f; };
    {
        const auto materialOf = [] (bool stretchOn, float stretch, float mode, bool stripOn, float strip, float amount, bool exciteOn, float excite, float exciteMode) {
            gss::LayerMaterial m;
            m.stretch = stretchOn ? std::clamp (stretch / 100.0f, -1.0f, 1.0f) : 0.0f;
            m.stretchInKey = juce::roundToInt (mode) == 0;
            // (on: Skeleton or Shadow; a stored Off, from before the switch, as Skeleton)
            m.strip = stripOn ? static_cast<gss::Strip> (std::clamp (juce::roundToInt (strip), 1, static_cast<int> (gss::Strip::shadow))) : gss::Strip::none;
            m.stripAmount = std::clamp (amount / 100.0f, 0.0f, 1.0f);
            m.excite = exciteOn ? std::clamp (excite / 100.0f, 0.0f, 1.0f) : 0.0f;
            m.exciteInChord = juce::roundToInt (exciteMode) == 1;
            return m.used();
        };
        for (int k = 0; k < spaceLayers; ++k)
        {
            const auto& p = layerParams[static_cast<std::size_t> (k)];
            s.materials[static_cast<std::size_t> (k)] = materialOf (on (p.stretchOn), p.stretch->load() * master (0), p.stretchMode->load(), on (p.stripOn),
                                                                    p.strip->load(), p.stripAmount->load() * master (1), on (p.exciteOn),
                                                                    p.excite->load() * master (2), p.exciteMode->load());
        }
        s.wholeMaterial = materialOf (on (wholeStretchOnParam), wholeStretchParam->load(), wholeStretchModeParam->load(), on (wholeStripOnParam),
                                      wholeStripParam->load(), wholeStripAmountParam->load(), on (wholeExciteOnParam), wholeExciteParam->load(),
                                      wholeExciteModeParam->load());
    }
    // Their particle stage (stage 5d): dispersion, prism.
    {
        const auto particleOf = [] (bool disperseOn, float disperseMs, float order, bool prismOn, float prism, float width, float amount) {
            gss::LayerParticle q;
            q.disperseSec = disperseOn ? std::clamp (disperseMs, 0.0f, 300.0f) / 1000.0f : 0.0f;
            q.order = static_cast<gss::DisperseOrder> (std::clamp (juce::roundToInt (order), 0, static_cast<int> (gss::DisperseOrder::highFirst)));
            // (on: a chord; a stored Off, from before the switch, as the first)
            q.prism = prismOn ? static_cast<gss::PrismChord> (std::clamp (juce::roundToInt (prism), 1, static_cast<int> (gss::PrismChord::chord)))
                              : gss::PrismChord::off;
            q.prismWidth = width / 100.0f;
            q.prismAmount = std::clamp (amount / 100.0f, 0.0f, 1.0f);
            return q.used();
        };
        for (int k = 0; k < spaceLayers; ++k)
        {
            const auto& p = layerParams[static_cast<std::size_t> (k)];
            s.particles[static_cast<std::size_t> (k)] = particleOf (on (p.disperseOn), p.disperse->load() * master (3), p.disperseOrder->load(), on (p.prismOn),
                                                                    p.prism->load(), p.prismWidth->load(), p.prismAmount->load() * master (4));
        }
        s.wholeParticle = particleOf (on (wholeDisperseOnParam), wholeDisperseParam->load(), wholeDisperseOrderParam->load(), on (wholePrismOnParam),
                                      wholePrismParam->load(), wholePrismWidthParam->load(), wholePrismAmountParam->load());
    }
    // Their glitches (2026-11-09): each a chance while switched on, a layer's under ALL LAYERS'
    // masters; on the attacks too; the ratchet counts in the host's beat.
    {
        // (the masters with what the matrix adds: targets fxMaster1 + 5 on, in the glitches' order)
        std::array<float, numGlitches> glitchMasters {};
        for (int e = 0; e < numGlitches; ++e)
            glitchMasters[static_cast<std::size_t> (e)] = modded (gssmod::fxMaster1 + 5 + e) / 100.0f;
        const auto glitchOf = [&on] (const std::array<gss::ParamRead, numGlitches>& ons, const std::array<gss::ParamRead, numGlitches>& chances,
                                     const std::array<float, numGlitches>* masters, const gss::ParamRead& crushMode,
                                     const gss::ParamRead& zipMode) {
            float c[numGlitches] {};
            for (std::size_t e = 0; e < static_cast<std::size_t> (numGlitches); ++e)
                c[e] = on (ons[e]) ? chances[e]->load() / 100.0f * (masters != nullptr ? (*masters)[e] : 1.0f) : 0.0f;
            gss::GrainGlitch g;
            g.ratchet = c[0];
            g.crush = c[1];
            g.zip = c[2];
            g.jump = c[3];
            g.crushInKey = crushMode != nullptr && crushMode->load() > 0.5f;
            g.zipInKey = zipMode != nullptr && zipMode->load() > 0.5f;
            g.crushInChord = crushMode != nullptr && crushMode->load() > 1.5f;  // (2026-11-23)
            g.zipInChord = zipMode != nullptr && zipMode->load() > 1.5f;
            return g.used();
        };
        for (int k = 0; k < spaceLayers; ++k)
        {
            const auto& p = layerParams[static_cast<std::size_t> (k)];
            s.glitches[static_cast<std::size_t> (k)] = glitchOf (p.glitchOn, p.glitch, &glitchMasters, p.crushMode, p.zipMode);
        }
        s.wholeGlitch = glitchOf (wholeGlitchOnParams, wholeGlitchParams, nullptr, wholeCrushModeParam, wholeZipModeParam);
        s.glitchAttacks = on (glitchAttacksParam);
        s.beatSec = 60.0 / std::max (20.0, blockBpm);
    }
    // The room's objects (stage 5e): the gravity well.
    // (each only while switched on, 2026-11-09)
    s.well = gss::GravityWell { on (wellOnParam) ? wellAmountParam->load() / 100.0f : 0.0f, wellXParam->load() / 100.0f, wellZParam->load() / 100.0f,
                                wellSizeParam->load() / 100.0f,
                                static_cast<gss::WellMode> (std::clamp (juce::roundToInt (wellModeParam->load()), 0, 2)) }
                 .used();
    s.room = roomSettings();
    return s;
}

void GssAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    {
        // A test log at another rate: ended (its times are the old rate's); the file that started
        // it, still there, starts another with the next blocks.
        const juce::ScopedLock lock (logLock);
        if (testLog.on() && testLog.sampleRate() != sampleRate)
        {
            testLog.stop (logMarkerNotes);
            logMarkerSeen = logByMarker = false;
        }
    }
    // The audio thread is stopped: slots for another rate can go at once.
    if (sampleRate != hostRate.load())
        dropSlots();
    // Each helper with its place in the host's audio workgroup (macOS, HelperWorkgroup.h): it
    // looks before every job whether the host has said something new.
    const double blockSeconds = static_cast<double> (std::max (1, samplesPerBlock)) / std::max (1.0, sampleRate);
    workers.start (
        helperCount(),
        [] {
            gssRaiseCurrentThreadPriority();
            juce::FloatVectorOperations::disableDenormalisedNumberSupport();  // per thread, as the audio thread's
        },
        [this, blockSeconds] {
            auto member = std::make_shared<HelperWorkgroup::Member> (helperGroup, blockSeconds);
            return gss::RealtimeWorkers::BeforeJob ([member] { member->follow(); });
        });
    hostRate.store (sampleRate);
    wakeAnalysis();
    if (active != nullptr)
        active->instrument.reset();
    outputGain.reset (sampleRate, 0.02);
    outputGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (outputGainParam->load(), -60.0f));
    levelAlign.reset (sampleRate, 0.05);
    levelAlign.setCurrentAndTargetValue (active != nullptr && ! active->empty && loudnessAlignParam->load() > 0.5f ? active->alignGain : 1.0f);
    limiterLengthNormal = limiterLength (false, sampleRate);
    limiterLengthLow = limiterLength (true, sampleRate);
    limiter.prepare (limiterLengthNormal);  // (the longer of the two look-aheads)
    limiter.setLength (lowLatencyParam->load() > 0.5f ? limiterLengthLow : limiterLengthNormal);
    levelAlignJump = true;
    limiter.setCeiling (juce::Decibels::decibelsToGain (limiterCeilingDb));
    limiter.setRelease (0.08, sampleRate);
    limiter.reset();
    setLatencySamples (reportedLatency());
    fadeLength = std::max (1, juce::roundToInt (fadeSeconds * sampleRate));
    fadeBuffer.setSize (2, std::max (512, samplesPerBlock));
    prepared = true;
}

void GssAudioProcessor::audioWorkgroupContextChanged (const juce::AudioWorkgroup& workgroup)
{
    if (helperGroup.set (workgroup))
        workers.wakeAll();  // (so that they join now and not at the start of their next job)
}

void GssAudioProcessor::releaseResources()
{
    if (active != nullptr)
        active->instrument.reset();
    playheadsCleared.store (true);  // nothing plays now: the editor shows no note
    auditionCleared.store (true);
    soundLevel.store (0.0f);
    shownSnap.store (-1.0f);
    workers.stop();
}

void GssAudioProcessor::reset()
{
    if (active != nullptr)
        active->instrument.reset();
    playheadsCleared.store (true);
    limiter.reset();
    auditionCleared.store (true);  // (the instrument's notes are gone; the audio thread forgets its own)
    soundLevel.store (0.0f);
    shownSnap.store (-1.0f);
}

void GssAudioProcessor::takeAudition (gss::Instrument* instrument) noexcept
{
    if (instrument != auditionOn)  // another slot took over: start again on it
    {
        auditionPlaying = -1;
        auditionOn = instrument;
    }
    const int wanted = auditionWanted.load();
    if (instrument == nullptr || wanted == auditionPlaying)
        return;
    if (auditionPlaying >= 0 && ! hostHeld[static_cast<std::size_t> (auditionPlaying)])
        instrument->noteOff (auditionPlaying, 0);
    auditionPlaying = wanted;
    if (wanted >= 0 && ! hostHeld[static_cast<std::size_t> (wanted)])
    {
        instrument->noteOn (wanted, gss::midiToScaleSteps (wanted, active->rootMidi, active->key), 100.0f / 127.0f, 0);
    }
}

void GssAudioProcessor::dropSlots()
{
    delete incoming.exchange (nullptr, std::memory_order_acq_rel);
    delete outgoing.exchange (nullptr, std::memory_order_acq_rel);
    delete active;
    active = nullptr;
    delete fading;
    fading = nullptr;
    dropEpoch.fetch_add (1);
}

void GssAudioProcessor::takeIncoming() noexcept
{
    // One hand-over at a time: the replaced slot fades out, then goes back to be freed.
    if (fading != nullptr || outgoing.load (std::memory_order_acquire) != nullptr)
        return;
    GssSlot* next = incoming.exchange (nullptr, std::memory_order_acq_rel);
    if (next == nullptr)
        return;
    if (next->sampleRate != hostRate.load (std::memory_order_relaxed))
    {
        outgoing.store (next, std::memory_order_release);  // built for a rate no longer in use
        return;
    }
    GssSlot* old = active;
    active = next;
    levelAlignJump = true;
    if (old != nullptr && ! old->empty && old->instrument.soundingVoices() > 0)
    {
        fading = old;
        fadeLeft = fadeLength;
    }
    else
        outgoing.store (old, std::memory_order_release);
}

bool GssAudioProcessor::upToDate() const noexcept
{
    if (active == nullptr || active->sampleRate != hostRate.load())
        return false;
    for (std::size_t s = 0; s < numSlots; ++s)
        if (active->generation[s] != requestGeneration[s].load())
            return false;
    if (active->empty)
        return true;  // (nothing plays, whatever the keys)
    for (int s = 0; s < numSlots; ++s)
        if (active->alignCode[static_cast<std::size_t> (s)] != wantedAlignCode (s))
            return false;
    return sameKey (active->key, currentKey()) && active->split == currentSplitCode() && active->classic == wantsClassic()
        && active->randomSteps == wantedRandomSteps() && active->prismCopies == wantedPrismCopies();
}

void GssAudioProcessor::waitForSlot()
{
    if (std::all_of (requestGeneration.begin(), requestGeneration.end(), [] (const auto& g) { return g.load() == 0; }))
        return;  // nothing ever requested
    // (A failed load hands over an instrument too, built for what is wanted: an empty one.)
    for (int tries = 0; tries < 1200; ++tries)  // two minutes at most
    {
        if (upToDate())
            return;
        if (incoming.load (std::memory_order_acquire) != nullptr)
        {
            if (fading != nullptr && outgoing.load (std::memory_order_acquire) == nullptr)
            {
                outgoing.store (fading, std::memory_order_release);  // no fade to wait for offline
                fading = nullptr;
            }
            takeIncoming();
            if (upToDate())
                return;
        }
        published.wait (100);
    }
}

std::uint16_t GssAudioProcessor::chordPcs() const noexcept
{
    std::uint16_t pcs = 0;
    for (std::size_t n = 0; n < chordKeys.size(); ++n)
        if (chordKeys.test (n))
            pcs = static_cast<std::uint16_t> (pcs | (1u << (n % 12)));
    return pcs;
}

void GssAudioProcessor::handleMidi (const juce::MidiMessageMetadata& meta, int count) noexcept
{
    // Channel messages only (three bytes at most): longer ones (SysEx) would allocate.
    if (meta.numBytes < 1 || meta.numBytes > 3 || active == nullptr || active->empty)
        return;
    const auto* data = meta.data;
    // (2026-11-23: the chord input's channel: its notes are the chord, taken before; no note here)
    if (const int channel = chordChannelWas; channel > 0 && (data[0] & 0x0f) + 1 == channel && (data[0] & 0xf0) != 0xf0)
        return;
    const int type = data[0] & 0xf0;
    const int note = meta.numBytes > 1 ? data[1] : 0, value = meta.numBytes > 2 ? data[2] : 0;
    const int at = std::clamp (meta.samplePosition, 0, std::max (0, count - 1));
    gss::Instrument& instrument = active->instrument;
    if (type == 0x90 && value > 0)
    {
        hostHeld.set (static_cast<std::size_t> (note & 0x7f));
        noteStartedThisBlock = true;
        const int steps = gss::midiToScaleSteps (note, active->rootMidi, active->key);
        instrument.noteOn (note, steps, static_cast<float> (value) / 127.0f, at);  // (as played: the level's depth is the instrument's)
    }
    else if (type == 0x80 || type == 0x90)
    {
        hostHeld.reset (static_cast<std::size_t> (note & 0x7f));
        instrument.noteOff (note, at);
    }
    else if (type == 0xb0 && note == 123)
    {
        hostHeld.reset();
        chordKeys.reset();  // (2026-11-23: the chord input's too)
        auditionPlaying = -1;
        instrument.allNotesOff (at);
    }
    else if (type == 0xb0 && note == 120)
    {
        hostHeld.reset();
        chordKeys.reset();  // (2026-11-23: the chord input's too)
        auditionPlaying = -1;
        instrument.reset();  // all sound off: at once
    }
}

void GssAudioProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    blocksSeen.fetch_add (1, std::memory_order_relaxed);
    const bool logging = testLog.begin (buffer.getNumSamples());
    if (logging && testLog.block().sample == 0)
        logBaseline();
    // The MIDI goes by unseen while bypassed: a key let go meanwhile would sound on once the
    // bypass is off, so the notes go at its start, as with an "all sound off" (the keys still
    // down sound again when played again). The view's light goes out.
    buffer.clear();
    if (! bypassing)
    {
        bypassing = true;
        for (GssSlot* slot : { active, fading })
            if (slot != nullptr)
                slot->instrument.reset();
        hostHeld.reset();
        chordKeys.reset();  // (2026-11-23: the chord input's too)
        auditionPlaying = -1;  // (an audition still wanted starts again after the bypass)
        playheadsCleared.store (true);
        limiter.reset();  // (what it held from before the bypass does not come out after it)
    }
    soundLevel.store (0.0f);
    shownSnap.store (-1.0f);
    if (logging)
        noteLogBlock (buffer, midi, true);
}

void GssAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int count = buffer.getNumSamples();
    buffer.clear();
    bypassing = false;
    particles.setNow (juce::Time::getMillisecondCounterHiRes() * 0.001);
    stripParticles.setNow (juce::Time::getMillisecondCounterHiRes() * 0.001);
    blocksSeen.fetch_add (1, std::memory_order_relaxed);
    if (! prepared || count <= 0 || buffer.getNumChannels() < 2)
        return;
#if GSS_VALIDATION_BUILD
    // (with GSS_VALIDATION_WAIT=1 the pluginval build waits as a bounce does: pluginval plays ten
    // blocks after each change of rate, too few for an analysis, so the engine would stay silent)
    static const bool validationWait = juce::SystemStats::getEnvironmentVariable ("GSS_VALIDATION_WAIT", {}) == "1";
    if (isNonRealtime() || validationWait)
#else
    if (isNonRealtime())
#endif
        waitForSlot();  // offline: the slot wanted now, built first
    takeIncoming();
    // The test log (TestRecorder.h): this block noted when it is done, however it ends. From
    // here: an offline render's wait for its slot (above) is not a block's work, and a run can
    // be ended while it waits.
    const bool logging = testLog.begin (count);
    struct LogEnd
    {
        GssAudioProcessor& p;
        const juce::AudioBuffer<float>& buffer;
        const juce::MidiBuffer& midi;
        bool on;
        ~LogEnd()
        {
            if (on)
                p.noteLogBlock (buffer, midi, false);
        }
    } logEnd { *this, buffer, midi, logging };
    if (logging && testLog.block().sample == 0)
        logBaseline();
    const bool alignOn = loudnessAlignParam->load() > 0.5f;
    limiter.setLength (lowLatencyParam->load() > 0.5f ? limiterLengthLow : limiterLengthNormal);  // (a change starts it afresh)
    {
        // (2026-11-23) The chord input: its channel's notes are the chord, all of them taken first
        // (a note in the same block starts with it); none of them sounds a note. (2026-11-26: read
        // whether a sample plays or not, so HARMONY shows the chord coming in either way; the
        // channel as read here is the one every filter of the block uses: chordChannelWas.)
        const int channel = juce::roundToInt (chordChannelParam->load());
        if (channel != chordChannelWas || auditionCleared.load())  // (reset(): before this block's MIDI)
        {
            chordKeys.reset();
            chordChannelWas = channel;
        }
        if (channel > 0)
            for (const auto meta : midi)
                if (meta.numBytes >= 2 && meta.numBytes <= 3 && (meta.data[0] & 0x0f) + 1 == channel)
                {
                    const int type = meta.data[0] & 0xf0, note = meta.data[1] & 0x7f, value = meta.numBytes > 2 ? meta.data[2] : 0;
                    if (type == 0x90 && value > 0)
                        chordKeys.set (static_cast<std::size_t> (note));
                    else if (type == 0x80 || type == 0x90)
                        chordKeys.reset (static_cast<std::size_t> (note));
                    else if (type == 0xb0 && (note == 123 || note == 120))
                        chordKeys.reset();
                }
        chordShownPcs.store (chordPcs(), std::memory_order_relaxed);
    }
    if (active != nullptr && ! active->empty)
    {
        gss::Instrument& instrument = active->instrument;
        instrument.setOffline (isNonRealtime());
        // The host's tempo (beat sync: 120 bpm, 4/4 without one).
        double ppq = 0.0, songSeconds = 0.0;
        bool playing = false, songKnown = false;
        blockBpm = 120.0;
        blockBeatsPerBar = 4.0;
        if (auto* head = getPlayHead())
            if (const auto position = head->getPosition(); position.hasValue())
            {
                if (const auto bpm = position->getBpm(); bpm.hasValue() && *bpm > 0.0)
                    blockBpm = *bpm;
                if (const auto sig = position->getTimeSignature(); sig.hasValue() && sig->denominator > 0)
                    blockBeatsPerBar = sig->numerator * 4.0 / sig->denominator;
                if (position->getIsPlaying())
                {
                    if (const auto q = position->getPpqPosition(); q.hasValue())
                    {
                        ppq = *q;
                        playing = true;
                    }
                    if (const auto seconds = position->getTimeInSeconds(); seconds.hasValue() && std::isfinite (*seconds))
                    {
                        songSeconds = *seconds;
                        songKnown = true;
                    }
                }
            }
        instrument.setLatency (lowLatencyParam->load() > 0.5f ? lowLatencySamples : latencySamples);
        updateModulation (midi, count, playing, ppq);
        shownSnap.store (modded (gssmod::snap) / 100.0f, std::memory_order_relaxed);
        {
            // Pitch bend: continuous (semitones), or whole scale steps (about 7 per 12 semitones).
            const float bend = pitchBendValue * bendRangeParam->load();
            if (bendStepsParam->load() > 0.5f)
                instrument.setPitchBend (juce::roundToInt (bend * 7.0f / 12.0f), 0.0f);
            else
                instrument.setPitchBend (0, bend);
        }
        instrument.setSettings (settingsFor (*active));
        // The free movements (MotionClock::free) follow the song while the host plays: a bounce,
        // or playing from a bar, moves the clouds the same way each time; breathing by its bars
        // (on them through tempo changes). A host giving only one of the two: the other from it
        // at the tempo now.
        if (playing || songKnown)
        {
            const double barSeconds = blockBeatsPerBar * 60.0 / std::max (20.0, blockBpm);
            instrument.setSongTime (songKnown ? songSeconds : ppq * 60.0 / std::max (20.0, blockBpm),
                                    playing ? ppq / blockBeatsPerBar : songSeconds / barSeconds);
        }
        // Global sync running free follows the song while the host plays: a bounce, or playing
        // from a bar, puts every note where it falls in the arrangement.
        if (playheadModeOf (playheadModeParam->load()) == gss::PlayheadMode::globalSync && runFreeParam->load() > 0.5f)
            if (auto* head = getPlayHead())
                if (const auto position = head->getPosition(); position.hasValue() && position->getIsPlaying())
                    if (const auto seconds = position->getTimeInSeconds(); seconds.hasValue())
                        instrument.setTimelineSeconds (*seconds);
        noteStartedThisBlock = false;
        if (auditionCleared.exchange (false))  // reset(): before this block's MIDI (its notes count)
        {
            auditionPlaying = -1;
            hostHeld.reset();  // (the chord input's keys: at the block's start, above)
        }
        {
            // (the chord input's notes, taken above: the highest eight, the prism takes the top of the chord)
            int notes[gss::maxChordNotes] {};
            int n = 0;
            for (int note = 127; note >= 0 && n < gss::maxChordNotes; --note)
                if (chordKeys.test (static_cast<std::size_t> (note)))
                    notes[n++] = note;
            instrument.setChordNotes (notes, n);
            noteShownPc.store (modHeldCount > 0 ? lastNote % 12 : -1, std::memory_order_relaxed);
        }
        for (const auto meta : midi)
            handleMidi (meta, count);
        takeAudition (&instrument);
        // Jump on the beat: back to the start every so many beats (of the song while it plays,
        // else counted from the note).
        const double beats = count * blockBpm / 60.0 / getSampleRate();
        if (beatJumpParam->load() > 0.5f)
        {
            const double every = gssmod::jumpBeats (gssmod::jumpStepOf (beatJumpEveryParam->load()));
            const double from = playing ? ppq : beatsSinceNote;
            if (std::floor ((from + beats) / every) > std::floor (from / every) && ! noteStartedThisBlock)
                instrument.jumpToStart();
        }
        beatsSinceNote = noteStartedThisBlock ? 0.0 : beatsSinceNote + beats;
        if (logging)
            testLog.markSet();
        instrument.render (buffer.getWritePointer (0), buffer.getWritePointer (1), count);
        showPlayheads (&instrument);
        // Load-time level alignment (PRODUCT_SPEC §18.6): a new slot at its own gain from its first
        // sample (the one it replaces fades at its own); eased only when Auto level is switched.
        const float alignTarget = alignOn ? active->alignGain : 1.0f;
        if (levelAlignJump)
            levelAlign.setCurrentAndTargetValue (alignTarget);
        else
            levelAlign.setTargetValue (alignTarget);
        levelAlignJump = false;
        if (levelAlign.isSmoothing())
            levelAlign.applyGain (buffer, count);
        else if (levelAlign.getTargetValue() != 1.0f)
            buffer.applyGain (levelAlign.getTargetValue());
    }
    else
    {
        showPlayheads (nullptr);
        shownSnap.store (-1.0f, std::memory_order_relaxed);  // (no modulation acts: the knob's)
    }
    // The replaced slot's voices, fading out (at its own alignment gain).
    if (fading != nullptr)
    {
        const float fadingAlign = alignOn && ! fading->empty ? fading->alignGain : 1.0f;
        fading->instrument.setOffline (isNonRealtime());
        for (int done = 0; done < count && fadeLeft > 0;)
        {
            const int n = std::min ({ count - done, fadeBuffer.getNumSamples(), fadeLeft });
            fading->instrument.render (fadeBuffer.getWritePointer (0), fadeBuffer.getWritePointer (1), n);
            for (int c = 0; c < 2; ++c)
            {
                const float* from = fadeBuffer.getReadPointer (c);
                float* to = buffer.getWritePointer (c) + done;
                for (int i = 0; i < n; ++i)
                    to[i] += from[i] * fadingAlign * static_cast<float> (fadeLeft - i) / static_cast<float> (fadeLength);
            }
            fadeLeft -= n;
            done += n;
        }
        if (fadeLeft <= 0 && outgoing.load (std::memory_order_acquire) == nullptr)
        {
            outgoing.store (fading, std::memory_order_release);
            fading = nullptr;
        }
    }

    {
        // The level the view's light follows (before the output gain: turning it down does not dim it).
        double sum = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            const float* d = buffer.getReadPointer (c);
            for (int i = 0; i < count; ++i)
                sum += static_cast<double> (d[i]) * d[i];
        }
        const auto rms = static_cast<float> (std::sqrt (sum / (2.0 * count)));
        const auto fall = static_cast<float> (std::exp (-static_cast<double> (count) / (0.3 * getSampleRate())));
        const float held = soundLevel.load (std::memory_order_relaxed) * fall;
        soundLevel.store (std::isfinite (rms) ? std::max (held, rms) : held, std::memory_order_relaxed);
#if GSS_VALIDATION_BUILD
        validationBlocks.fetch_add (1, std::memory_order_relaxed);
        if (! std::isfinite (rms))
            validationNonFinite.fetch_add (1, std::memory_order_relaxed);
        else if (rms > 1.0e-3f)  // (-60 dB)
            validationAudible.fetch_add (1, std::memory_order_relaxed);
        if (std::isfinite (rms) && rms > validationPeak.load (std::memory_order_relaxed))
            validationPeak.store (rms, std::memory_order_relaxed);
#endif
    }
    outputGain.setTargetValue (juce::Decibels::decibelsToGain (modded (gssmod::outputGain), -60.0f));
    if (outputGain.isSmoothing())
        outputGain.applyGain (buffer, count);
    else
        buffer.applyGain (outputGain.getTargetValue());
    // The limiter always runs (its delay is in the latency, on or off), acting only when on.
    limiter.process (buffer.getWritePointer (0), buffer.getWritePointer (1), count, limiterParam->load() > 0.5f);
}

void GssAudioProcessor::showPlayheads (const gss::Instrument* instrument) noexcept
{
    Playheads p;
    NoteMotions m;
    if (instrument != nullptr)
    {
        p.layers = std::clamp (instrument->displayPlayheads (p.main, p.at, p.spray, p.gain, Playheads::maxLayers), 0, Playheads::maxLayers);
        instrument->displayState (p.level, p.frozen, Playheads::maxLayers);
        instrument->displayEnvelope (p.envelopeSec, p.released);
        p.bands = p.layers > 0 ? std::clamp (instrument->displayBands (p.bandX, p.bandAt, p.bandSpray, Playheads::maxBands), 0, Playheads::maxBands) : 0;
        m.count = std::clamp (instrument->displayMotions (m.note.data(), static_cast<int> (m.note.size())), 0, static_cast<int> (m.note.size()));
    }
    p.stamp = juce::Time::getMillisecondCounterHiRes() * 0.001;
    m.stamp = p.stamp;
    shownPlayheads.write (p);
    stripPlayheads.write (p);
    shownMotions.write (m);
    playheadsCleared.store (false, std::memory_order_release);
}

GssAudioProcessor::NoteMotions GssAudioProcessor::getNoteMotions() const noexcept
{
    NoteMotions m = shownMotions.read();
    if (playheadsCleared.load (std::memory_order_acquire))
        m.count = 0;
    return m;
}

gss::GrainMotion GssAudioProcessor::motionAt (int layer, double barSec) const noexcept
{
    const auto of = [barSec] (float kind, float flow, float amount, float phase, float clock, float doppler) {
        gss::GrainMotion m;
        m.doppler = doppler > 0.5f;
        m.kind = static_cast<gss::Motion> (std::clamp (juce::roundToInt (kind), 0, static_cast<int> (gss::Motion::spectral)));
        m.flow = static_cast<gss::Flow> (std::clamp (juce::roundToInt (flow), 0, static_cast<int> (gss::Flow::rise)));
        m.amount = std::clamp (amount / 100.0f, 0.0f, 1.0f);
        m.barSec = static_cast<float> (barSec);
        m.phase = phase;
        m.clock = static_cast<gss::MotionClock> (std::clamp (juce::roundToInt (clock), 0, static_cast<int> (gss::MotionClock::free)));
        return m;
    };
    if (layer < 0 || layer >= spaceLayers)
        return of (wholeMotionParam->load(), wholeFlowParam->load(), wholeMotionAmountParam->load(), 0.0f, wholeClockParam->load(), wholeDopplerParam->load());
    const auto& p = layerParams[static_cast<std::size_t> (layer)];
    // (ALL LAYERS' motion: each layer's amount scaled, 2026-11-09; x 1 at 100 %)
    return of (p.motion->load(), p.flow->load(), p.motionAmount->load() * (motionMasterParam->load() / 100.0f),
               gss::layerPhase (layer, motionStaggerParam->load() / 100.0f), p.clock->load(), p.doppler->load());
}

gss::GrainMotion GssAudioProcessor::getShownMotion (int layer) const noexcept
{
    return motionAt (layer, static_cast<double> (shownBarSec.load (std::memory_order_relaxed)));
}

GssAudioProcessor::Playheads GssAudioProcessor::getPlayheads() const noexcept
{
    Playheads p = shownPlayheads.read();
    if (playheadsCleared.load (std::memory_order_acquire))
    {
        p.layers = 0;
        p.bands = 0;
        p.level = 0.0f;
    }
    return p;
}

GssAudioProcessor::Playheads GssAudioProcessor::getStripPlayheads() const noexcept
{
    Playheads p = stripPlayheads.read();
    if (playheadsCleared.load (std::memory_order_acquire))
    {
        p.layers = 0;
        p.bands = 0;
        p.level = 0.0f;
    }
    return p;
}

void GssAudioProcessor::randomizeLayers (std::uint32_t seed)
{
    juce::Random random (static_cast<juce::int64> (seed));
    const auto set = [this] (const juce::ParameterID& id, float value) {
        if (auto* p = state.getParameter (id.getParamID()))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (value));
            p->endChangeGesture();
        }
    };
    for (int k = 0; k < layerControls; ++k)
    {
        set (ids::layer (k, "Offset"), random.nextFloat() * 2.0f - 1.0f);
        set (ids::layer (k, "Speed"), std::exp2 (random.nextFloat() * 2.0f - 1.0f));
        set (ids::layer (k, "Spray"), std::exp2 (random.nextFloat() * 2.0f - 1.0f));
    }
}

void GssAudioProcessor::resetLayers()
{
    const auto toDefault = [] (juce::RangedAudioParameter* p) {
        if (p != nullptr)
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->getDefaultValue());
            p->endChangeGesture();
        }
    };
    for (int k = 0; k < layerControls; ++k)
        for (const char* what : { "Offset", "Speed", "Spray", "Freeze" })
            toDefault (state.getParameter (ids::layer (k, what).getParamID()));
    for (const auto* id : { &ids::layerRandomOffset, &ids::layerRandomSpeed, &ids::layerRandomSpray })
        toDefault (state.getParameter (id->getParamID()));
}

juce::AudioProcessorEditor* GssAudioProcessor::createEditor()
{
    return new GssAudioProcessorEditor (*this);
}

// ---- The macros' links (MacroLinks.h).

gss::ParamRead GssAudioProcessor::read (const juce::String& id)
{
    return { state.getRawParameterValue (id), macroLinks.cellOf (id) };
}

float GssAudioProcessor::valueHeard (const juce::String& id)
{
    return state.getRawParameterValue (id) != nullptr ? read (id).load() : 0.0f;
}

bool GssAudioProcessor::macroCanHold (const juce::String& id) const
{
    return macroLinks.cellOf (id) != nullptr;
}

bool GssAudioProcessor::linkMacro (int macro, const juce::String& id, float from, float to)
{
    const juce::ScopedLock lock (macroLinksLock);
    const bool made = macroLinks.link (macro, id, from, to);
    if (made)
        macrosToState();
    return made;
}

void GssAudioProcessor::unlinkMacro (const juce::String& id)
{
    const juce::ScopedLock lock (macroLinksLock);
    macroLinks.unlink (id);
    macrosToState();
}

void GssAudioProcessor::swapMacroLink (const juce::String& id)
{
    const juce::ScopedLock lock (macroLinksLock);
    macroLinks.swap (id);
    macrosToState();
}

void GssAudioProcessor::suspendMacroLink (const juce::String& id)
{
    const juce::ScopedLock lock (macroLinksLock);
    macroLinks.suspend (id);
}

int GssAudioProcessor::macroHolding (const juce::String& id) const
{
    const juce::ScopedLock lock (macroLinksLock);
    return macroLinks.macroOf (id);
}

std::vector<gss::MacroLinks::Link> GssAudioProcessor::macroLinksOf (int macro) const
{
    const juce::ScopedLock lock (macroLinksLock);
    return macroLinks.linksOf (macro);
}

juce::String GssAudioProcessor::macroName (int macro) const
{
    const juce::ScopedLock lock (macroLinksLock);
    return macroLinks.name (macro);
}

void GssAudioProcessor::setMacroName (int macro, const juce::String& name)
{
    const juce::ScopedLock lock (macroLinksLock);
    macroLinks.setName (macro, name);
    macrosToState();
}

void GssAudioProcessor::clearMacros()
{
    const juce::ScopedLock lock (macroLinksLock);
    macroLinks.fromTree ({});
    macrosToState();
}

bool GssAudioProcessor::applyStarterMacros (bool again)
{
    return applyMacroSet (false, again);
}

bool GssAudioProcessor::applyMacroSet (bool layersInAndOut, bool again)
{
    static const std::pair<const char*, const char*> starterSet[gss::MacroLinks::numMacros] { { "Position", "position" }, { "Shape", "shape" },   { "Density", "density" },
                                                                                               { "Spray", "spray" },       { "Snap", "snap" },     { "Speed", "speed" },
                                                                                               { "Length", "grainLength" }, { "Release", "release" } };
    static const std::pair<const char*, const char*> layersSet[gss::MacroLinks::numMacros] { { "High layers off", "layersHighOff" }, { "Low layers off", "layersLowOff" },
                                                                                              { "Position", "position" }, { "Shape", "shape" },
                                                                                              { "Density", "density" },   { "Snap", "snap" },
                                                                                              { "Speed", "speed" },       { "Release", "release" } };
    const auto* starter = layersInAndOut ? layersSet : starterSet;
    // (controls of MAIN alone: a SPACE or FX preset picked in the simple mode is heard whole)
    {
        const juce::ScopedLock lock (macroLinksLock);
        if (! again && (stateLoaded.load() || static_cast<bool> (state.state.getProperty (macrosStartedId, false))))
            return false;
        for (int m = 0; m < gss::MacroLinks::numMacros && ! again; ++m)
            if (! macroLinks.linksOf (m).empty())
                return false;
    }
    // (each macro where its control is heard now, before the links change: what is heard stays)
    std::array<float, gss::MacroLinks::numMacros> places {};
    for (int m = 0; m < gss::MacroLinks::numMacros; ++m)
        if (auto* held = state.getParameter (starter[m].second))
            places[static_cast<std::size_t> (m)] = held->convertTo0to1 (valueHeard (starter[m].second));
    {
        const juce::ScopedLock lock (macroLinksLock);
        macroLinks.fromTree ({});
    }
    for (int m = 0; m < gss::MacroLinks::numMacros; ++m)
        if (auto* macro = state.getParameter ("macro" + juce::String (m + 1)); macro != nullptr && std::abs (macro->getValue() - places[static_cast<std::size_t> (m)]) > 1.0e-6f)
        {
            macro->beginChangeGesture();
            macro->setValueNotifyingHost (places[static_cast<std::size_t> (m)]);
            macro->endChangeGesture();
        }
    const juce::ScopedLock lock (macroLinksLock);
    for (int m = 0; m < gss::MacroLinks::numMacros; ++m)
    {
        macroLinks.setName (m, starter[m].first);
        macroLinks.link (m, starter[m].second, 0.0f, 1.0f);
    }
    macrosToState();
    state.state.setProperty (macrosStartedId, true, nullptr);
    macrosAreHome();
    return true;
}

void GssAudioProcessor::macrosToState()
{
    markEdited();
    // (the state's tree is what is saved with the project and in presets)
    auto old = state.state.getChildWithName (gss::MacroLinks::treeId);
    if (old.isValid())
        state.state.removeChild (old, nullptr);
    const auto now = macroLinks.toTree();
    if (now.getNumChildren() > 0)
        state.state.appendChild (now, nullptr);
}

void GssAudioProcessor::publishMacros()
{
    const juce::ScopedLock lock (macroLinksLock);
    macroLinks.fromTree (state.state.getChildWithName (gss::MacroLinks::treeId));
}

// ---- The macros' homes: where the last preset left each (its knobs double-clicked go there).
void GssAudioProcessor::macrosAreHome()
{
    juce::String text;
    for (int m = 0; m < gssmod::numMacros; ++m)
    {
        const auto* macro = state.getParameter ("macro" + juce::String (m + 1));
        const float place = macro != nullptr ? macro->getValue() : 0.0f;
        macroHomes[static_cast<std::size_t> (m)].store (place);
        text << (m > 0 ? ";" : "") << juce::String (place, 5);
    }
    state.state.setProperty (macroHomesId, text, nullptr);  // (kept with the project)
    ++macroHomesChanges;
}

void GssAudioProcessor::macroHomesFromState()
{
    juce::StringArray places;
    places.addTokens (state.state.getProperty (macroHomesId).toString(), ";", "");
    for (int m = 0; m < gssmod::numMacros; ++m)
    {
        const auto* macro = state.getParameter ("macro" + juce::String (m + 1));
        float place = macro != nullptr ? macro->getDefaultValue() : 0.0f;  // (a project from before: as it was)
        if (m < places.size() && places[m].containsAnyOf ("0123456789"))
            if (const float kept = places[m].getFloatValue(); std::isfinite (kept))
                place = std::clamp (kept, 0.0f, 1.0f);
        macroHomes[static_cast<std::size_t> (m)].store (place);
    }
    ++macroHomesChanges;
}
