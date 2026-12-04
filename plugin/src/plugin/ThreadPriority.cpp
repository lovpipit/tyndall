// Raises the calling thread's priority for the instrument's helper threads (kept apart from the
// JUCE sources so <windows.h> stays out of them). macOS: the highest quality-of-service class a
// thread can ask for by itself (user-interactive: scheduled before everything but real-time
// threads, and on the performance cores of Apple Silicon first; a thread left at the default
// may be put on an efficiency core). Where the host gives its audio workgroup (an AU, the
// application), the helpers join it, as real-time threads: HelperWorkgroup.h, ARCHITECTURE 13.35.

#include "plugin/ThreadPriority.h"

#if defined(_WIN32)
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#elif defined(__APPLE__)
  #include <mach/mach.h>
  #include <mach/mach_time.h>
  #include <mach/thread_policy.h>
  #include <pthread.h>
  #include <pthread/qos.h>
#endif

#include <algorithm>
#include <cstdint>

void gssRaiseCurrentThreadPriority()
{
#if defined(_WIN32)
    SetThreadPriority (GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#elif defined(__APPLE__)
    pthread_set_qos_class_self_np (QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}

// The numbers as JUCE gives them to its own real-time threads for an audio block
// (Thread::RealtimeOptions::withApproximateAudioProcessingTime): no period of its own (the work
// comes when the audio thread hands it over), the block's length as the time it may compute and
// as the time it is due in.
bool gssMakeCurrentThreadRealtime ([[maybe_unused]] double blockSeconds)
{
#if defined(__APPLE__)
    mach_timebase_info_data_t base {};
    if (mach_timebase_info (&base) != KERN_SUCCESS || base.numer == 0)
        return false;
    const double seconds = std::clamp (blockSeconds, 0.0005, 0.05);  // (above 50 ms the system is known to refuse)
    const double ticks = seconds * 1.0e9 * static_cast<double> (base.denom) / static_cast<double> (base.numer);
    thread_time_constraint_policy_data_t policy {};
    policy.period = 0;
    policy.computation = static_cast<std::uint32_t> (ticks);
    policy.constraint = static_cast<std::uint32_t> (ticks);
    policy.preemptible = 1;
    return thread_policy_set (pthread_mach_thread_np (pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, reinterpret_cast<thread_policy_t> (&policy),
                              THREAD_TIME_CONSTRAINT_POLICY_COUNT)
           == KERN_SUCCESS;
#else
    return false;
#endif
}
