#pragma once

// Helper threads for work the audio thread hands off (architecture §6 "实时辅助池"):
// - the note-on fill of a voice's layer streams, one job per layer (normal: long jobs, a few
//   milliseconds each; a job runs any urgent ones between its frames);
// - the layer streams' and the tiles' frames rendered ahead between blocks (urgent,
//   ARCHITECTURE §11.13 / §11.14: short jobs, a frame or two each; the audio thread may have to
//   run them itself at the next block).
// The audio thread pushes jobs without allocating, locking or waiting; whichever helper is free
// takes the next one, urgent jobs first, and the audio thread can take queued jobs itself
// (runOne): from one queue at a time, so waiting for urgent jobs it never takes a long fill (it
// helps with those only as far as its time allows: Instrument, a frame at a time, queueing the
// rest again). Completion is the caller's business (e.g. an atomic count per voice that each job
// decrements).
//
// start() and stop() create and join the threads (not real-time safe); stop() runs any jobs
// still queued on the calling thread. `onThreadStart` runs first on each helper: the plug-in
// raises the priority there. `perThread` runs next on each helper and returns what that helper
// runs before every job it takes (and once more when it finds none): the plug-in keeps each
// helper in the host's audio workgroup that way (macOS, HelperWorkgroup.h), joining again where
// the host has changed it. What it returns belongs to that helper: destroyed on it, before the
// thread ends.

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <semaphore>
#include <thread>
#include <vector>

namespace gss
{

class RealtimeWorkers
{
public:
    using JobFunction = void (*) (void* context, int index) noexcept;
    static constexpr int capacity = 256;  // queued jobs at most, per queue
    enum class Priority : std::uint8_t
    {
        normal,
        urgent
    };

    RealtimeWorkers() = default;
    ~RealtimeWorkers();
    RealtimeWorkers (const RealtimeWorkers&) = delete;
    RealtimeWorkers& operator= (const RealtimeWorkers&) = delete;

    using BeforeJob = std::function<void()>;
    void start (int numThreads, std::function<void()> onThreadStart = {}, std::function<BeforeJob()> perThread = {});
    void stop();
    int numThreads() const noexcept { return static_cast<int> (threads.size()); }
    // Wakes the helpers though nothing is queued, so that each runs its BeforeJob soon (one
    // wake-up each: a helper may take two and another none, which then runs it before its next
    // job). Any thread; real-time safe.
    void wakeAll() noexcept;

    // Queues fn (context, first + i) for i in [0, count) and wakes helpers; false (nothing
    // queued) if the queue lacks room. One producer: the audio thread (a job it runs itself may
    // queue the rest of its work again). Real-time safe.
    bool push (JobFunction fn, void* context, int count, Priority priority = Priority::normal, int first = 0) noexcept;
    // Runs one job queued with this priority on the calling thread; false if none was queued.
    // Real-time safe.
    bool runOne (Priority priority = Priority::normal) noexcept;
    int queued (Priority priority = Priority::normal) const noexcept;

private:
    // Atomic fields: a helper may read a slot the producer is refilling (it then fails to claim
    // it and retries); relaxed is enough, the tail and head carry the ordering.
    struct Job
    {
        std::atomic<JobFunction> fn { nullptr };
        std::atomic<void*> context { nullptr };
        std::atomic<int> index { 0 };
    };
    struct Queue
    {
        std::array<Job, capacity> jobs;
        std::atomic<std::uint64_t> head { 0 }, tail { 0 };  // taken / pushed so far
    };
    void loop (const std::function<void()>& onThreadStart, const std::function<BeforeJob()>& perThread);
    Queue& queueOf (Priority priority) noexcept { return queues[priority == Priority::urgent ? 1 : 0]; }
    const Queue& queueOf (Priority priority) const noexcept { return queues[priority == Priority::urgent ? 1 : 0]; }

    std::array<Queue, 2> queues;
    std::counting_semaphore<> wake { 0 };
    std::vector<std::thread> threads;
    std::atomic<bool> quit { false };
    std::atomic<int> running { 0 };  // the helpers there are, for wakeAll() from any thread
};

} // namespace gss
