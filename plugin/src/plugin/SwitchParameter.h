#pragma once

// An on/off parameter that holds exactly 0 or 1. JUCE's AudioParameterBool keeps the host's value
// as it came (0.3 counts as off but reads back 0.3), so after a state load a host can read back a
// different number for the same setting: pluginval's state restoration check fails on it
// (ARCHITECTURE §11.8). Same ID, range, default, steps and text as AudioParameterBool, so the
// saved states and the hosts' automation are unchanged.

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>

class SwitchParameter final : public juce::RangedAudioParameter
{
public:
    SwitchParameter (const juce::ParameterID& id, const juce::String& name, bool defaultOn)
        : RangedAudioParameter (id, name), on (defaultOn ? 1.0f : 0.0f), defaultValue (defaultOn ? 1.0f : 0.0f)
    {
    }

    bool get() const noexcept { return on.load() >= 0.5f; }

    const juce::NormalisableRange<float>& getNormalisableRange() const override { return range; }
    float getValue() const override { return on.load(); }
    void setValue (float newValue) override { on.store (newValue >= 0.5f ? 1.0f : 0.0f); }
    float getDefaultValue() const override { return defaultValue; }
    int getNumSteps() const override { return 2; }
    bool isDiscrete() const override { return true; }
    bool isBoolean() const override { return true; }

    juce::String getText (float value, int) const override { return value >= 0.5f ? TRANS ("On") : TRANS ("Off"); }

    float getValueForText (const juce::String& text) const override
    {
        // (as AudioParameterBool reads it)
        const auto lower = text.toLowerCase();
        for (const auto* word : { "on", "yes", "true" })
            if (lower == TRANS (word))
                return 1.0f;
        for (const auto* word : { "off", "no", "false" })
            if (lower == TRANS (word))
                return 0.0f;
        return text.getIntValue() != 0 ? 1.0f : 0.0f;
    }

private:
    const juce::NormalisableRange<float> range { 0.0f, 1.0f, 1.0f };
    std::atomic<float> on;
    const float defaultValue;
};
