// Tyndall - what the shell is where the engine cannot run: a plug-in that says why.
//
// Same name, same identity, same buses as the real one, so a project opens with every track in
// place. It makes no sound and has no controls; its window says what is wrong. The state the host
// gives it is the real plug-in's: it keeps the bytes and hands them back as they came, so saving
// the project on such a machine keeps every setting. (What a host keeps of its own for the track,
// its automation above all, is tied to controls the notice does not have: some hosts may drop it
// on saving. The window says so.)

#pragma once

#include "shell/Shell.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace gss::shell
{

struct NoticeText
{
    juce::String headline;  // what is wrong
    juce::String detail;    // what it would take
    juce::String kept;      // what happens to the project
};

NoticeText noticeText (Reason reason, unsigned long systemError = 0);

class NoticeProcessor final : public juce::AudioProcessor
{
public:
    explicit NoticeProcessor (Reason why, unsigned long systemErrorNumber = 0);

    Reason getReason() const noexcept { return reason; }
    unsigned long getSystemError() const noexcept { return systemError; }

    const juce::String getName() const override { return JucePlugin_Name; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

private:
    const Reason reason;
    const unsigned long systemError;  // (engineNotLoaded: Shell.h, engineFileMissing)
    juce::CriticalSection stateLock;
    juce::MemoryBlock kept;  // the project's state for the real plug-in, untouched

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoticeProcessor)
};

} // namespace gss::shell
