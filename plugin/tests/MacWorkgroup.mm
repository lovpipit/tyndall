// macOS only: a real audio workgroup for testHelpersWorkgroup (PluginTests.cpp), made the way an
// application makes one for real-time threads of its own (AudioWorkIntervalCreate). A host's is
// its audio device's, which the test machine may not have; to the threads that join, the two are
// the same kind of thing.
// Objective-C++ because JUCE's own modules are: os_workgroup_t is another type to plain C++, and
// juce::makeRealAudioWorkgroup, which takes one, another function.

#include <juce_audio_basics/juce_audio_basics.h>

#include <AudioToolbox/AudioToolbox.h>
#include <AudioToolbox/AudioWorkInterval.h>
#include <os/workgroup.h>

#include <thread>

namespace juce
{
AudioWorkgroup makeRealAudioWorkgroup (os_workgroup_t handle);  // juce_audio_basics/native/juce_AudioWorkgroup_mac.h
}

juce::AudioWorkgroup gssTestWorkgroup()
{
    if (@available (macOS 11.0, *))
    {
        os_workgroup_interval_t made = AudioWorkIntervalCreate ("Tyndall tests", OS_CLOCK_MACH_ABSOLUTE_TIME, nullptr);
        if (made == nullptr)
            return {};
        juce::AudioWorkgroup workgroup = juce::makeRealAudioWorkgroup (made);  // (keeps it for itself)
       #if ! __has_feature (objc_arc)
        os_release (made);
       #endif
        return workgroup;
    }
    return {};
}

// What a thread as the system starts it (not real-time) is told when it joins a workgroup: 0 if
// it was let in (it leaves again), the error otherwise; -1 where there are no workgroups.
int gssTestJoinPlain()
{
    int result = -1;
    if (@available (macOS 11.0, *))
    {
        os_workgroup_interval_t made = AudioWorkIntervalCreate ("Tyndall tests (plain)", OS_CLOCK_MACH_ABSOLUTE_TIME, nullptr);
        if (made == nullptr)
            return -1;
        std::thread plain ([&result, made] {
            if (@available (macOS 11.0, *))
            {
                os_workgroup_join_token_s token {};
                result = os_workgroup_join (made, &token);
                if (result == 0)
                    os_workgroup_leave (made, &token);
            }
        });
        plain.join();
       #if ! __has_feature (objc_arc)
        os_release (made);
       #endif
    }
    return result;
}
