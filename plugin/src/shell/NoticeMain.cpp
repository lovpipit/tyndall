// Tyndall - the shell's own plug-in, for JUCE's wrapper in it: the notice.
// (The real one's is in plugin/ProcessorAnalysis.cpp, inside the engine.)

#include "shell/Notice.h"

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new gss::shell::NoticeProcessor (gss::shell::noticeReason(), gss::shell::noticeSystemError());
}
