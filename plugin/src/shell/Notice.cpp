// Tyndall - the plug-in the shell is where the engine cannot run (Notice.h).

#include "shell/Notice.h"

#include <BinaryData.h>

#include <atomic>

namespace gss::shell
{

namespace
{

std::atomic<Reason> nextReason { Reason::noAvx2 };
std::atomic<unsigned long> nextSystemError { 0 };

// The interface's own colours and font (plugin/Ui.h, ART_DIRECTION 5): the notice is the same
// plug-in to the eye, with nothing lit.
constexpr juce::uint32 backgroundColour = 0xff0b0b0d;
constexpr juce::uint32 problemColour = 0xffffd8b7;  // the warm white a problem is written in
constexpr juce::uint32 textColour = 0xffe9e6e1;
constexpr juce::uint32 dimColour = 0xff8e8a84;

juce::Font noticeFont (float height, bool semiBold)
{
    static const juce::Typeface::Ptr regular = juce::Typeface::createSystemTypefaceFor (GssFonts::InterRegular_ttf, GssFonts::InterRegular_ttfSize);
    static const juce::Typeface::Ptr strong = juce::Typeface::createSystemTypefaceFor (GssFonts::InterSemiBold_ttf, GssFonts::InterSemiBold_ttfSize);
    const auto& face = semiBold ? strong : regular;
    if (face == nullptr)
        return juce::Font (juce::FontOptions (height).withStyle (semiBold ? "Bold" : "Regular"));
    return juce::Font (juce::FontOptions (face).withHeight (height));
}

class NoticeEditor final : public juce::AudioProcessorEditor
{
public:
    explicit NoticeEditor (NoticeProcessor& owner)
        : juce::AudioProcessorEditor (owner), text (noticeText (owner.getReason(), owner.getSystemError()))
    {
        setOpaque (true);
        setResizable (false, false);
        setSize (640, 236);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (backgroundColour));
        const float left = 36.0f;
        const float width = static_cast<float> (getWidth()) - 2.0f * left;
        float y = 30.0f;
        g.setColour (juce::Colour (dimColour));
        g.setFont (noticeFont (11.0f, true).withExtraKerningFactor (0.13f));
        g.drawText (juce::String (JucePlugin_Name).toUpperCase(), juce::Rectangle<float> (left, y, width, 14.0f), juce::Justification::centredLeft, false);
        y += 38.0f;
        y = paragraph (g, text.headline, noticeFont (18.0f, true), juce::Colour (problemColour), left, y, width) + 12.0f;
        y = paragraph (g, text.detail, noticeFont (13.5f, false), juce::Colour (textColour), left, y, width) + 16.0f;
        paragraph (g, text.kept, noticeFont (13.5f, false), juce::Colour (dimColour), left, y, width);
    }

private:
    // One paragraph, wrapped to the width; where the next one may begin.
    static float paragraph (juce::Graphics& g, const juce::String& words, const juce::Font& font, juce::Colour colour, float x, float y, float width)
    {
        juce::AttributedString string;
        string.setJustification (juce::Justification::topLeft);
        string.setWordWrap (juce::AttributedString::byWord);
        string.setLineSpacing (3.0f);
        string.append (words, font, colour);
        juce::TextLayout layout;
        layout.createLayout (string, width);
        layout.draw (g, juce::Rectangle<float> (x, y, width, layout.getHeight()));
        return y + layout.getHeight();
    }

    const NoticeText text;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoticeEditor)
};

} // namespace

void setNoticeReason (Reason reason, unsigned long systemError) noexcept
{
    // (The number first: whoever reads the reason next finds its number already there.)
    nextSystemError.store (reason == Reason::engineNotLoaded ? systemError : 0);
    nextReason.store (reason);
}

Reason noticeReason() noexcept
{
    return nextReason.load();
}

unsigned long noticeSystemError() noexcept
{
    return nextSystemError.load();
}

NoticeText noticeText (Reason reason, unsigned long systemError)
{
    // What is promised is what the notice itself keeps: the settings. Not what the host keeps of
    // its own for the track (automation): that is tied to controls the notice does not have.
    const juce::String settings = "This track's settings stay in the project as they are";
    const juce::String automation = " Automation of its controls may be dropped if the project is saved ";
    if (reason == Reason::engineNotLoaded)
    {
        const juce::String kept = settings + "." + automation + "before this is put right.";
        const juce::String file (GSS_ENGINE_FILE);
        if (systemError == 0 || systemError == engineFileMissing)
            return { "Part of this plug-in is missing.",
                     file + " is not there. It belongs in the same folder as the plug-in's own file: installing the plug-in again puts it back.",
                     kept };
        return { "Part of this plug-in could not be loaded.",
                 file + " is there, but Windows would not load it (error " + juce::String (static_cast<juce::int64> (systemError))
                     + "). Installing the plug-in again replaces it.",
                 kept };
    }
    return { "This computer's processor is too old for this plug-in.",
             "It needs AVX2, which Intel processors have had since 2013 (4th-generation Core) and AMD's since 2015.",
             settings + ", and it plays again on a computer with a newer processor." + automation + "on this one." };
}

NoticeProcessor::NoticeProcessor (Reason why, unsigned long systemErrorNumber)
    : juce::AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      reason (why),
      systemError (why == Reason::engineNotLoaded ? systemErrorNumber : 0)
{
}

bool NoticeProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void NoticeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    buffer.clear();
    midi.clear();
}

juce::AudioProcessorEditor* NoticeProcessor::createEditor()
{
    return new NoticeEditor (*this);
}

void NoticeProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    const juce::ScopedLock lock (stateLock);
    destData = kept;
}

void NoticeProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const juce::ScopedLock lock (stateLock);
    if (data == nullptr || sizeInBytes <= 0)
        kept.reset();
    else
        kept.replaceAll (data, static_cast<size_t> (sizeInBytes));
}

} // namespace gss::shell
