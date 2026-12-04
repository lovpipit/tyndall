// GssAudioProcessor: the parameter layout and the choices' names (split from PluginProcessor.cpp, 2026-11-09).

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

juce::AudioProcessorValueTreeState::ParameterLayout GssAudioProcessor::createLayout()
{
    using Range = juce::NormalisableRange<float>;
    using Float = juce::AudioParameterFloat;
    auto label = [] (const char* text) { return juce::AudioParameterFloatAttributes().withLabel (text); };
    // Settings of the instrument itself: a change analyses the samples again (seconds of work, a
    // gap in what is heard), so the host is told not to automate them (2026-11-10). They are still
    // saved, and still set from the editor.
    const auto fixedChoice = juce::AudioParameterChoiceAttributes().withAutomatable (false);
    const auto fixedInt = juce::AudioParameterIntAttributes().withAutomatable (false);
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::keyRoot, "Key", rootNames, 0, fixedChoice));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::keyMode, "Mode", modeNames, 0, fixedChoice));
    // The sample's own key and how it is moved into the target key before snapping (S3-2).
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::sampleKey, "Sample key", sampleKeyNames(), 0, fixedChoice));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::align, "Align", alignNames, 0, fixedChoice));
    // A / B (S3-4): the second sample's key settings, how much of it plays, and the levels.
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::sampleKeyB, "Sample B key", sampleKeyNames(), 0, fixedChoice));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::alignB, "Align B", alignNames, 0, fixedChoice));
    layout.add (std::make_unique<Float> (ids::mixB, "A/B mix", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("% B")));
    layout.add (std::make_unique<SwitchParameter> (ids::matchLevels, "Match B to A", true));
    layout.add (std::make_unique<Float> (ids::gainA, "Gain A", Range (-60.0f, 12.0f, 0.1f), 0.0f, label ("dB")));
    layout.add (std::make_unique<Float> (ids::gainB, "Gain B", Range (-60.0f, 12.0f, 0.1f), 0.0f, label ("dB")));
    // Layers (S3-5): Modern (timbre layers, 2..16: a change analyses again) or Classic (bands);
    // the six curves' tilt and bend.
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layerMode, "Layer mode", juce::StringArray { "Modern", "Classic" }, 0, fixedChoice));
    layout.add (std::make_unique<juce::AudioParameterInt> (ids::layers, "Layers", 2, 16, 6, fixedInt));
    // (2026-11-25, the user: a macro that mutes the layers from the top down, another from the
    // bottom up) How much of the layers, from the darkest up and from the brightest down, is off
    // (Modern): each layer goes as its share is passed, faded across it.
    layout.add (std::make_unique<Float> (juce::ParameterID { "layersLowOff", 1 }, "Low layers off", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "layersHighOff", 1 }, "High layers off", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    // The rest of the grains and the voice (S3-6).
    layout.add (std::make_unique<Float> (ids::randomAmount, "Total randomness", Range (0.0f, 200.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<SwitchParameter> (ids::fixedSeed, "Fixed random seed", false));
    layout.add (std::make_unique<Float> (ids::onsetRandom, "Timing random", Range (0.0f, 100.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::width, "Stereo width", Range (0.0f, 200.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::balance, "Tonal / noise", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<SwitchParameter> (ids::freezeOnRelease, "Freeze on release", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::filterType, "Filter", filterNames, 0));
    {
        Range cutoff (20.0f, 20000.0f, 1.0f);
        cutoff.setSkewForCentre (1000.0f);
        layout.add (std::make_unique<Float> (ids::filterCutoff, "Filter cutoff", cutoff, 20000.0f, label ("Hz")));
    }
    layout.add (std::make_unique<Float> (ids::filterResonance, "Filter resonance", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::filterKeyTrack, "Filter key track", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::filterVelocity, "Filter velocity", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::noiseTune, "Tune noise", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::snapSpeed, "Snap speed", Range (0.0f, 1000.0f, 10.0f, 0.5f), 0.0f, label ("ms").withAutomatable (false)));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::quality, "Quality", qualityNames, 1));
    layout.add (std::make_unique<SwitchParameter> (ids::lowLatency, "Low latency", false));
    layout.add (std::make_unique<SwitchParameter> (ids::speedSync, "Speed sync", false));
    layout.add (std::make_unique<juce::AudioParameterInt> (ids::speedBars, "Sample = bars", 1, 64, 4));
    layout.add (std::make_unique<SwitchParameter> (ids::densitySync, "Density sync", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::densityNote, "Grain every", noteValueNames, 3));
    layout.add (std::make_unique<SwitchParameter> (ids::beatJump, "Jump on the beat", false));
    layout.add (std::make_unique<Float> (ids::beatJumpEvery, "Jump every", Range (0.0f, static_cast<float> (gssmod::numJumpSteps - 1), 1.0f),
                                         static_cast<float> (gssmod::defaultJumpStep),
                                         juce::AudioParameterFloatAttributes()
                                             .withStringFromValueFunction ([] (float v, int) { return juce::String (gssmod::jumpNames[gssmod::jumpStepOf (v)]); })
                                             .withValueFromStringFunction ([] (const juce::String& text) {
                                                 for (int i = 0; i < gssmod::numJumpSteps; ++i)
                                                     if (text.trim().equalsIgnoreCase (gssmod::jumpNames[i]))
                                                         return static_cast<float> (i);
                                                 return static_cast<float> (gssmod::jumpStepOf (text.getFloatValue()));
                                             })));
    layout.add (std::make_unique<juce::AudioParameterInt> (ids::pitchRandom, "Pitch random (steps)", 0, 3, 0, fixedInt));
    // Modulation (S3-7).
    {
        juce::StringArray shapes, sources, targets;
        for (const char* n : gssmod::lfoShapeNames)
            shapes.add (n);
        const auto beatText = juce::AudioParameterFloatAttributes()
                                  .withStringFromValueFunction ([] (float v, int) { return juce::String (gssmod::syncNames[gssmod::syncStepOf (v)]); })
                                  .withValueFromStringFunction ([] (const juce::String& text) {
                                      for (int i = 0; i < gssmod::numSyncSteps; ++i)
                                          if (text.trim().equalsIgnoreCase (gssmod::syncNames[i]))
                                              return static_cast<float> (i);
                                      return static_cast<float> (gssmod::syncStepOf (text.getFloatValue()));
                                  });
        for (const char* n : gssmod::sourceNames)
            sources.add (n);
        for (int t = 0; t < gssmod::numTargets; ++t)
            targets.add (gssmod::targetName (t));
        Range rate (0.01f, 20.0f, 0.001f);
        rate.setSkewForCentre (1.0f);
        for (int k = 0; k < gssmod::numLfos; ++k)
        {
            const juce::String id = "lfo" + juce::String (k + 1), name = "LFO " + juce::String (k + 1) + " ";
            layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "Shape", 1 }, name + "shape", shapes, 0));
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Rate", 1 }, name + "rate", rate, 1.0f, label ("Hz")));
            layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { id + "Sync", 1 }, name + "sync", false));
            // (2026-11-19) The note value when synced: a step of gssmod::syncNames, a float so that a
            // macro can hold it (it turns through the steps); was a choice "lfoNNote" (see
            // ProcessorState's keepOldSyncNotes).
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Beat", 1 }, name + "note value",
                                                 Range (0.0f, static_cast<float> (gssmod::numSyncSteps - 1), 1.0f),
                                                 static_cast<float> (gssmod::defaultSyncStep), beatText));
            layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { id + "Retrigger", 1 }, name + "retrigger", true));
            // (2026-11-28) On a random shape: each step near the one before (Modulation.h's drunkStep).
            layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { id + "Drunk", 1 }, name + "drunk", false));
        }
        for (int k = 0; k < gssmod::numEnvelopes; ++k)
        {
            const juce::String id = "env" + juce::String (k + 1), name = "Env " + juce::String (k + 1) + " ";
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Attack", 1 }, name + "attack", Range (0.0f, 5.0f, 0.001f, 0.3f), 0.01f, label ("s")));
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Decay", 1 }, name + "decay", Range (0.0f, 5.0f, 0.001f, 0.3f), 0.3f, label ("s")));
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Sustain", 1 }, name + "sustain", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Release", 1 }, name + "release", Range (0.0f, 10.0f, 0.001f, 0.3f), 0.5f, label ("s")));
        }
        for (int k = 0; k < gssmod::numMacros; ++k)
            layout.add (std::make_unique<Float> (juce::ParameterID { "macro" + juce::String (k + 1), 1 }, "Macro " + juce::String (k + 1),
                                                 Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
        for (int k = 0; k < gssmod::numSlots; ++k)
        {
            const juce::String id = "mod" + juce::String (k + 1), name = "Mod " + juce::String (k + 1) + " ";
            layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "Source", 1 }, name + "source", sources, 0));
            layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "Target", 1 }, name + "target", targets, 0));
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Depth", 1 }, name + "depth", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
            // (2026-11-28) Where the route's range sits from the control: its two ends dragged
            // (gssmod::routeFromEnds); 0 before, so a project from before hears what it did.
            layout.add (std::make_unique<Float> (juce::ParameterID { id + "Offset", 1 }, name + "offset", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
        }
        layout.add (std::make_unique<Float> (juce::ParameterID { "bendRange", 1 }, "Bend range", Range (0.0f, 24.0f, 0.1f), 2.0f, label ("st")));
        // (2026-11-23, the user: a MIDI track of chords sent to it, as in Ableton) The channel whose
        // notes are the chord (they sound no note; "Chord" in the effects is theirs); off by default.
        {
            juce::StringArray channels { "Off" };
            for (int c = 1; c <= 16; ++c)
                channels.add ("Ch " + juce::String (c));
            layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "chordChannel", 1 }, "Chord input", channels, 0));
        }
        layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "bendSteps", 1 }, "Bend in scale steps", false));
    }
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
    {
        const juce::String name = "Curve " + curveNames()[i] + " ";
        layout.add (std::make_unique<Float> (ids::curve (i, "Tilt"), name + "tilt", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
        layout.add (std::make_unique<Float> (ids::curve (i, "Bend"), name + "bend", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    }
    layout.add (std::make_unique<Float> (ids::shape, "Grain shape", Range (0.0f, 1.0f, 0.001f), 0.3f));
    layout.add (std::make_unique<Float> (ids::position, "Position", Range (0.0f, 100.0f, 0.01f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::speed, "Speed", Range (0.0f, 4.0f, 0.001f, 0.5f), 1.0f, label ("x")));
    layout.add (std::make_unique<Float> (ids::spray, "Spray", Range (0.0f, static_cast<float> (gss::Instrument::maxSpraySec), 0.001f, 0.5f), 0.15f,
                                         label ("s")));
    layout.add (std::make_unique<Float> (ids::density, "Density", Range (0.25f, 8.0f, 0.01f, 0.5f), 2.0f, label ("grains")));
    layout.add (std::make_unique<Float> (ids::grainLength, "Grain length", Range (0.25f, 4.0f, 0.01f, 0.5f), 1.0f, label ("x")));
    layout.add (std::make_unique<Float> (ids::snap, "Snap strength", Range (0.0f, 100.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::protect, "Transient protection", Range (0.0f, 100.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::attack, "Attack", Range (0.0f, 5.0f, 0.001f, 0.3f), 0.02f, label ("s")));
    layout.add (std::make_unique<Float> (ids::decay, "Decay", Range (0.0f, 5.0f, 0.001f, 0.3f), 0.0f, label ("s")));
    layout.add (std::make_unique<Float> (ids::sustain, "Sustain", Range (0.0f, 100.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::release, "Release", Range (0.0f, 10.0f, 0.001f, 0.3f), 0.5f, label ("s")));
    layout.add (std::make_unique<Float> (ids::velocityDepth, "Velocity depth", Range (0.0f, 1.0f, 0.01f), 0.5f));
    layout.add (std::make_unique<Float> (ids::outputGain, "Output gain", Range (-60.0f, 12.0f, 0.1f), 0.0f, label ("dB")));
    layout.add (std::make_unique<SwitchParameter> (ids::limiter, "Limiter", true));
    layout.add (std::make_unique<SwitchParameter> (ids::loudnessAlign, "Auto level", true));
    // Playheads (PRODUCT_SPEC §5): the mode, then each layer's own, relative to the main one.
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::playheadMode, "Playhead mode", playheadModeNames, 0));
    layout.add (std::make_unique<SwitchParameter> (ids::runFree, "Run between notes", false));
    // (2026-11-21; on where a project or a preset from before does not say: a held note no longer ends with the timeline)
    layout.add (std::make_unique<SwitchParameter> (ids::loop, "Loop", true));
    layout.add (std::make_unique<SwitchParameter> (ids::positionHits, "Position on hits", false));
    layout.add (std::make_unique<SwitchParameter> (ids::snapToChord, "Snap to chord", false));
    // Each note draws its layers' playheads apart by up to these (Instrument LayerRandom).
    layout.add (std::make_unique<Float> (ids::layerRandomOffset, "Layer random offset", Range (0.0f, 2.0f, 0.001f, 0.5f), 0.0f, label ("s")));
    layout.add (std::make_unique<Float> (ids::layerRandomSpeed, "Layer random speed", Range (0.0f, 1.0f, 0.001f), 0.0f, label ("oct")));
    layout.add (std::make_unique<Float> (ids::layerRandomSpray, "Layer random spray", Range (0.0f, 2.0f, 0.001f), 0.0f, label ("oct")));
    // The grains' envelope and per-grain randoms (PRODUCT_SPEC §6; GrainSettings' defaults).
    layout.add (std::make_unique<juce::AudioParameterChoice> (ids::grainEnvelope, "Grain envelope", envelopeNames, 0));
    layout.add (std::make_unique<Float> (ids::grainSkew, "Envelope skew", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::grainSkewRandom, "Skew random", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::lengthJitter, "Length random", Range (0.0f, 90.0f, 0.1f), 20.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::volumeRandom, "Volume random", Range (0.0f, 24.0f, 0.1f), 0.0f, label ("dB")));
    layout.add (std::make_unique<Float> (ids::panRandom, "Pan random", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::reverseChance, "Reverse chance", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::octaveChance, "Octave chance", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    Range scale (0.25f, 4.0f, 0.001f);
    scale.setSkewForCentre (1.0f);
    // A layer's switches, place, motion and effects: every one of the sixteen layers has its own
    // (2026-11-10; the playheads' six below only the first eight: past them the curves have them).
    // The first eight's stay where they always were among the parameters; the others' come last.
    const auto layerName = [] (int k) { return "Layer " + juce::String (k + 1) + " "; };
    const auto addMuteSolo = [&layout, &layerName] (int k) {
        const juce::String name = layerName (k);
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "Mute"), name + "mute", false));
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "Solo"), name + "solo", false));
    };
    const auto addSpaceFx = [&] (int k) {
        const juce::String name = layerName (k);
        // Where its grains sit (stage 5a): left .. right, near .. far, how far they scatter.
        layout.add (std::make_unique<Float> (ids::layer (k, "Pan"), name + "pan", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
        layout.add (std::make_unique<Float> (ids::layer (k, "Distance"), name + "distance", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
        layout.add (std::make_unique<Float> (ids::layer (k, "Spread"), name + "spread", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
        // How its grains move while they sound (stage 5b).
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "Motion"), name + "motion", motionNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "Flow"), name + "flow", flowNames(), 0));
        layout.add (std::make_unique<Float> (ids::layer (k, "MotionAmount"), name + "motion amount", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
        // When its cloud's movement runs (2026-11-08): by the motion, with each note, or on.
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "Clock"), name + "motion clock", clockNames(), 0));
        // Its material (stage 5c): partials pressed together .. pulled apart, stripped to their
        // skeleton or shadow, in-key harmonics added.
        layout.add (std::make_unique<Float> (ids::layer (k, "Stretch"), name + "stretch", Range (-100.0f, 100.0f, 0.1f), 40.0f, label ("%")));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "StretchMode"), name + "stretch mode", stretchModeNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "Strip"), name + "strip", stripNames(), 1));
        layout.add (std::make_unique<Float> (ids::layer (k, "StripAmount"), name + "strip amount", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
        layout.add (std::make_unique<Float> (ids::layer (k, "Excite"), name + "excite", Range (0.0f, 100.0f, 0.1f), 40.0f, label ("%")));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "ExciteMode"), name + "excite mode", juce::StringArray { "In key", "In chord" }, 0));
        // Its particle stage (stage 5d): its bands late one after another (from each note), copies a
        // chord's steps away beside it (the chord from each note; width and amount live), and its
        // motion heard in its pitch (Doppler).
        layout.add (std::make_unique<Float> (ids::layer (k, "Disperse"), name + "disperse", Range (0.0f, 300.0f, 1.0f), 120.0f, label ("ms")));  // (whole ms: the value fits its bar)
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "DisperseOrder"), name + "disperse order", disperseOrderNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, "Prism"), name + "prism", prismNames(), 1));
        layout.add (std::make_unique<Float> (ids::layer (k, "PrismWidth"), name + "prism width", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
        layout.add (std::make_unique<Float> (ids::layer (k, "PrismAmount"), name + "prism amount", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "Doppler"), name + "Doppler", false));
        // Each effect on or off (2026-11-09, the FX page: a switch, its amount kept).
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "StretchOn"), name + "stretch on", false));
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "StripOn"), name + "strip on", false));
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "ExciteOn"), name + "excite on", false));
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "DisperseOn"), name + "disperse on", false));
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "PrismOn"), name + "prism on", false));
        // Its glitches (2026-11-09, Glitch.h): each grain ratcheted, crushed, zipped by chance.
        for (int e = 0; e < numGlitches; ++e)
        {
            const juce::String key = glitchKeys()[e];
            layout.add (std::make_unique<SwitchParameter> (ids::layer (k, (key + "On").toRawUTF8()), name + key.toLowerCase() + " on", false));
            layout.add (std::make_unique<Float> (ids::layer (k, key.toRawUTF8()), name + key.toLowerCase(), Range (0.0f, 100.0f, 0.1f), glitchDefaults()[e], label ("%")));
        }
        // (2026-11-09) the crush and the zip in key or free (2026-11-23: or in chord)
        for (const char* key : { "CrushMode", "ZipMode" })
            layout.add (std::make_unique<juce::AudioParameterChoice> (ids::layer (k, key), name + juce::String (key).toLowerCase(),
                                                                      juce::StringArray { "Free", "In key", "In chord" }, 0));
    };
    for (int k = 0; k < layerControls; ++k)
    {
        const juce::String name = layerName (k);
        layout.add (std::make_unique<Float> (ids::layer (k, "Offset"), name + "offset", Range (-2.0f, 2.0f, 0.001f), 0.0f, label ("s")));
        layout.add (std::make_unique<Float> (ids::layer (k, "Speed"), name + "speed", scale, 1.0f, label ("x")));
        layout.add (std::make_unique<SwitchParameter> (ids::layer (k, "Freeze"), name + "freeze", false));
        layout.add (std::make_unique<Float> (ids::layer (k, "Spray"), name + "spray", scale, 1.0f, label ("x")));
        layout.add (std::make_unique<Float> (ids::layer (k, "Volume"), name + "volume", Range (-60.0f, 12.0f, 0.1f), 0.0f, label ("dB")));
        addMuteSolo (k);
        layout.add (std::make_unique<Float> (ids::layer (k, "MixB"), name + "A/B", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
        addSpaceFx (k);
    }
    // The attacks' cloud (following the layers unless they have their own) and Classic's whole
    // sample's.
    layout.add (std::make_unique<SwitchParameter> (ids::attackOwnPlace, "Attacks own place", false));
    layout.add (std::make_unique<Float> (ids::attackPan, "Attacks pan", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::attackDistance, "Attacks distance", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::attackSpread, "Attacks spread", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::wholePan, "Whole pan", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::wholeDistance, "Whole distance", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (ids::wholeSpread, "Whole spread", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholeMotion", 1 }, "Whole motion", motionNames(), 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholeFlow", 1 }, "Whole flow", flowNames(), 0));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wholeMotionAmount", 1 }, "Whole motion amount", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholeClock", 1 }, "Whole motion clock", clockNames(), 0));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wholeStretch", 1 }, "Whole stretch", Range (-100.0f, 100.0f, 0.1f), 40.0f, label ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholeStretchMode", 1 }, "Whole stretch mode", stretchModeNames(), 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholeStrip", 1 }, "Whole strip", stripNames(), 1));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wholeStripAmount", 1 }, "Whole strip amount", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wholeExcite", 1 }, "Whole excite", Range (0.0f, 100.0f, 0.1f), 40.0f, label ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholeExciteMode", 1 }, "Whole excite mode", juce::StringArray { "In key", "In chord" }, 0));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wholeDisperse", 1 }, "Whole disperse", Range (0.0f, 300.0f, 1.0f), 120.0f, label ("ms")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholeDisperseOrder", 1 }, "Whole disperse order", disperseOrderNames(), 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wholePrism", 1 }, "Whole prism", prismNames(), 1));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wholePrismWidth", 1 }, "Whole prism width", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wholePrismAmount", 1 }, "Whole prism amount", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "wholeDoppler", 1 }, "Whole Doppler", false));
    for (int e = 0; e < 5; ++e)
    {
        const juce::String key = effectKeys()[e];
        layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "whole" + key + "On", 1 }, "Whole " + key.toLowerCase() + " on", false));
    }
    for (int e = 0; e < numGlitches; ++e)
    {
        const juce::String key = glitchKeys()[e];
        layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "whole" + key + "On", 1 }, "Whole " + key.toLowerCase() + " on", false));
        layout.add (std::make_unique<Float> (juce::ParameterID { "whole" + key, 1 }, "Whole " + key.toLowerCase(), Range (0.0f, 100.0f, 0.1f),
                                             glitchDefaults()[e], label ("%")));
    }
    for (const char* key : { "CrushMode", "ZipMode" })
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { juce::String ("whole") + key, 1 }, juce::String ("Whole ") + juce::String (key).toLowerCase(),
                                                                  juce::StringArray { "Free", "In key", "In chord" }, 0));
    layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "glitchAttacks", 1 }, "Glitches on the attacks", false));
    // The room's objects (stage 5e): the gravity well (0: none), where it is, how far it reaches.
    layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "wellOn", 1 }, "Gravity well on", false));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wellAmount", 1 }, "Gravity well", Range (0.0f, 100.0f, 0.1f), 80.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wellX", 1 }, "Gravity well pan", Range (-100.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wellDistance", 1 }, "Gravity well distance", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "wellSize", 1 }, "Gravity well size", Range (5.0f, 100.0f, 0.1f), 40.0f, label ("%")));
    // Its mode (2026-11-09): new instances the black hole; projects from before keep the sink (keepOldWellMode).
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "wellMode", 1 }, "Gravity well mode",
                                                              juce::StringArray { "Sink", "Black hole", "Fall in key" }, 1));
    // The fog (0: none): how fast it thickens with depth, how long it rings, how far into the key.
    layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "fogOn", 1 }, "Fog on", false));
    layout.add (std::make_unique<Float> (juce::ParameterID { "fogAmount", 1 }, "Fog", Range (0.0f, 100.0f, 0.1f), 55.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "fogTail", 1 }, "Fog tail", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "fogInKey", 1 }, "Fog in key", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "fogTuning", 1 }, "Fog tuning", juce::StringArray { "Key", "Chord" }, 0));
    // The sympathetic strings (0: none): at what depth, tuned to the key or the chord, how long they ring.
    layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { "stringsOn", 1 }, "Strings on", false));
    layout.add (std::make_unique<Float> (juce::ParameterID { "stringsAmount", 1 }, "Strings", Range (0.0f, 100.0f, 0.1f), 70.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "stringsDistance", 1 }, "Strings distance", Range (0.0f, 100.0f, 0.1f), 70.0f, label ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "stringsTuning", 1 }, "Strings tuning", stringTuningNames(), 0));
    layout.add (std::make_unique<Float> (juce::ParameterID { "stringsDecay", 1 }, "Strings decay", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
    // Three panes of coloured glass (each 0: none): where, how big, their colour.
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        const juce::String id = "glass" + juce::String (i + 1), name = "Glass " + juce::String (i + 1);
        const float defaultX[] { -50.0f, 0.0f, 50.0f };
        layout.add (std::make_unique<SwitchParameter> (juce::ParameterID { id + "On", 1 }, name + " on", false));
        layout.add (std::make_unique<Float> (juce::ParameterID { id + "Amount", 1 }, name, Range (0.0f, 100.0f, 0.1f), 80.0f, label ("%")));
        layout.add (std::make_unique<Float> (juce::ParameterID { id + "X", 1 }, name + " pan", Range (-100.0f, 100.0f, 0.1f), defaultX[i], label ("%")));
        layout.add (std::make_unique<Float> (juce::ParameterID { id + "Distance", 1 }, name + " distance", Range (0.0f, 100.0f, 0.1f), 40.0f, label ("%")));
        layout.add (std::make_unique<Float> (juce::ParameterID { id + "Size", 1 }, name + " size", Range (5.0f, 100.0f, 0.1f), 30.0f, label ("%")));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "Colour", 1 }, name + " colour", glassColourNames(), i % 5));
        // Its kind (2026-11-09, GlassTypes.h): coloured as before by default.
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "Type", 1 }, name + " kind",
                                                                  juce::StringArray { "Colour", "Talk", "Frost", "Shatter", "Shift" }, 0));
        layout.add (std::make_unique<Float> (juce::ParameterID { id + "Tone", 1 }, name + " tone", Range (0.0f, 100.0f, 0.1f), 50.0f, label ("%")));
        layout.add (std::make_unique<Float> (juce::ParameterID { id + "Shift", 1 }, name + " shift", Range (-1000.0f, 1000.0f, 1.0f), 150.0f, label ("Hz")));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "ShiftMode", 1 }, name + " shift mode",
                                                                  juce::StringArray { "Fixed", "Random" }, 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "Tuning", 1 }, name + " tuning",
                                                                  juce::StringArray { "Free", "In key" }, 0));
    }
    // How far apart the layers' clouds move (2026-11-07): together at 0, each further along its
    // path up to 100 % (a wave across them, a vortex's tail).
    layout.add (std::make_unique<Float> (juce::ParameterID { "motionStagger", 1 }, "Motion stagger", Range (0.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    // ALL LAYERS (2026-11-09): the master over every layer's own (Modern; not the whole sound's,
    // not the attacks'): the room's width and spread scaled, every layer further back or nearer,
    // the motions' amounts scaled, each effect's amount scaled.
    layout.add (std::make_unique<Float> (juce::ParameterID { "spaceWidth", 1 }, "All layers width", Range (0.0f, 200.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "spaceDepth", 1 }, "All layers depth", Range (-100.0f, 100.0f, 0.1f), 0.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "spaceSpread", 1 }, "All layers spread", Range (0.0f, 200.0f, 0.1f), 100.0f, label ("%")));
    layout.add (std::make_unique<Float> (juce::ParameterID { "motionMaster", 1 }, "All layers motion", Range (0.0f, 200.0f, 0.1f), 100.0f, label ("%")));
    for (int e = 0; e < 5; ++e)
    {
        const juce::String key = effectKeys()[e];
        layout.add (std::make_unique<Float> (juce::ParameterID { "fx" + key + "Master", 1 }, "All layers " + key.toLowerCase(), Range (0.0f, 200.0f, 0.1f),
                                             100.0f, label ("%")));
    }
    for (int e = 0; e < numGlitches; ++e)
    {
        const juce::String key = glitchKeys()[e];
        layout.add (std::make_unique<Float> (juce::ParameterID { "fx" + key + "Master", 1 }, "All layers " + key.toLowerCase(), Range (0.0f, 200.0f, 0.1f),
                                             100.0f, label ("%")));
    }
    // Layers 9 to 16's own switches, places, motions and effects (2026-11-10): after everything
    // else, so that every parameter from before keeps its place in the list.
    for (int k = layerControls; k < spaceLayers; ++k)
    {
        addMuteSolo (k);
        addSpaceFx (k);
    }
    return layout;
}

const juce::StringArray& GssAudioProcessor::stringTuningNames()
{
    static const juce::StringArray names { "Key", "Chord" };
    return names;
}

const juce::StringArray& GssAudioProcessor::glassColourNames()
{
    static const juce::StringArray names { "A", "E", "I", "O", "U", "Chord" };
    return names;
}

const juce::StringArray& GssAudioProcessor::disperseOrderNames()
{
    static const juce::StringArray names { "Random", "Low first", "High first" };
    return names;
}

const char* const* GssAudioProcessor::effectKeys() noexcept
{
    static const char* const keys[] { "Stretch", "Strip", "Excite", "Disperse", "Prism" };
    return keys;
}

const char* const* GssAudioProcessor::glitchKeys() noexcept
{
    static const char* const keys[] { "Ratchet", "Crush", "Zip", "Jump" };
    return keys;
}

const float* GssAudioProcessor::glitchDefaults() noexcept
{
    static const float chances[] { 30.0f, 40.0f, 45.0f, 35.0f };  // (the listening demos', proto/run_wild_demo.py)
    return chances;
}

const juce::StringArray& GssAudioProcessor::prismNames()
{
    static const juce::StringArray names { "Off", "3rd + 5th", "5th + 8ve", "3rd + 8ve", "8ve down + 5th", "3rd + 5th + 8ve", "Chord" };
    return names;
}

const juce::StringArray& GssAudioProcessor::motionNames()
{
    static const juce::StringArray names { "None", "Orbit", "Swing", "Drift", "Breathe", "Bloom", "Recede", "Approach", "Swarm", "Spectral" };
    return names;
}

const juce::StringArray& GssAudioProcessor::flowNames()
{
    static const juce::StringArray names { "None", "Fall", "Rise" };
    return names;
}

const juce::StringArray& GssAudioProcessor::clockNames()
{
    static const juce::StringArray names { "Auto", "Retrig", "Free" };
    return names;
}

const juce::StringArray& GssAudioProcessor::stripNames()
{
    static const juce::StringArray names { "Off", "Skeleton", "Shadow" };
    return names;
}

const juce::StringArray& GssAudioProcessor::stretchModeNames()
{
    static const juce::StringArray names { "In key", "Free" };
    return names;
}

const juce::StringArray& GssAudioProcessor::curveNames()
{
    static const juce::StringArray names { "Offset", "Speed", "Freeze", "Spray", "Volume", "A/B" };
    return names;
}
