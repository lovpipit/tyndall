#pragma once

// The host's audio workgroup and the helper threads' places in it (macOS; ARCHITECTURE 13.35).
//
// A workgroup tells the system which threads work to the same deadline: the host's audio thread
// is in its device's, and the system keeps the group's threads on fast cores at speed. The
// instrument's helpers (RealtimeWorkers) take work the audio thread waits for, so they belong
// in it; outside it the system knows nothing of their deadline (on Apple Silicon it may run
// them on efficiency cores, or wake them late).
//
// The host gives the workgroup to the processor (AudioProcessor::audioWorkgroupContextChanged:
// JUCE calls it in an AU, on whatever thread the host says it on, the audio thread included,
// and in the application; a VST3 host has no way to say it), may give another later, or none.
// Each helper holds a Member, made on that thread: it looks before every job it takes
// (RealtimeWorkers::BeforeJob: one atomic read when nothing has changed) and, where the host has
// said something new, leaves the old workgroup and joins the new. Only real-time threads may
// join one, so a helper becomes one first (ThreadPriority.h), and stays one.
// A member keeps the workgroup it is in (JUCE's token only points at it): the host may let go
// of the old one the moment it names another, and leaving happens later, on the helper.
// On other systems there are no workgroups: JUCE's is an empty object there, the members follow
// what the host says (the tests use that) and nobody joins.

#include "plugin/ThreadPriority.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <atomic>
#include <cstdint>
#include <utility>

class HelperWorkgroup
{
public:
    // What the host says; true if it is news (the same workgroup said again is not). Any thread;
    // nothing is allocated, the lock is held for a comparison and a swap.
    bool set (const juce::AudioWorkgroup& now)
    {
        juce::AudioWorkgroup next (now);  // (the one replaced is let go of after the lock, in here)
        const juce::SpinLock::ScopedLockType hold (lock);
        if (next == workgroup)
            return false;
        std::swap (workgroup, next);
        generation.fetch_add (1, std::memory_order_release);
        upToDateCount.store (0);
        return true;
    }

    int members() const noexcept { return memberCount.load(); }    // the helpers there are
    int upToDate() const noexcept { return upToDateCount.load(); } // of them: have seen what the host said last
    int joined() const noexcept { return joinedCount.load(); }     // of them: in a workgroup now
    int realtime() const noexcept { return realtimeCount.load(); } // of them: made real-time threads
    int moves() const noexcept { return moveCount.load(); }        // joins and leavings so far, all helpers'

    // One helper's place: made on the helper, used on it, destroyed on it (the token leaves the
    // workgroup there).
    class Member
    {
    public:
        Member (HelperWorkgroup& g, double blockSeconds) : group (g), seconds (blockSeconds)
        {
            group.memberCount.fetch_add (1);
            follow();
        }
        ~Member()
        {
            if (token)
                group.joinedCount.fetch_sub (1);
            if (realtime)
                group.realtimeCount.fetch_sub (1);
            token.reset();  // (leaves; `in` is let go of after it, with the member)
            const juce::SpinLock::ScopedLockType hold (group.lock);
            if (seen == group.generation.load (std::memory_order_acquire))
                group.upToDateCount.fetch_sub (1);
            group.memberCount.fetch_sub (1);
        }
        Member (const Member&) = delete;
        Member& operator= (const Member&) = delete;

        void follow()
        {
            if (seen == group.generation.load (std::memory_order_acquire))
                return;
            juce::AudioWorkgroup now;
            {
                const juce::SpinLock::ScopedLockType hold (group.lock);
                now = group.workgroup;
                seen = group.generation.load (std::memory_order_acquire);
                group.upToDateCount.fetch_add (1);
            }
            const bool was = static_cast<bool> (token);
            const bool other = now != in;
            if (now)
            {
                if (! realtime && gssMakeCurrentThreadRealtime (seconds))
                {
                    realtime = true;
                    group.realtimeCount.fetch_add (1);
                }
                now.join (token);  // (the same one: nothing; another: the old one is left first, `in` still holding it)
            }
            else
                token.reset();
            in = now;  // (after the leaving: this may be the last hold on the old one)
            const bool is = static_cast<bool> (token);
            if (is != was)
                group.joinedCount.fetch_add (is ? 1 : -1);
            if (other)
                group.moveCount.fetch_add (1);
        }

    private:
        HelperWorkgroup& group;
        const double seconds;
        juce::AudioWorkgroup in;     // the one the token is in (before the token: let go of after it)
        juce::WorkgroupToken token;
        std::uint32_t seen = 0;  // (the group starts at 1: a new member always looks once)
        bool realtime = false;
    };

private:
    juce::SpinLock lock;
    juce::AudioWorkgroup workgroup;              // under the lock
    std::atomic<std::uint32_t> generation { 1 }; // changed under the lock, read without
    std::atomic<int> memberCount { 0 }, upToDateCount { 0 }, joinedCount { 0 }, realtimeCount { 0 }, moveCount { 0 };
};
