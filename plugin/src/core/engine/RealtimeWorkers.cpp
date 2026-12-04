#include "core/engine/RealtimeWorkers.h"

#include <algorithm>

namespace gss
{

RealtimeWorkers::~RealtimeWorkers()
{
    stop();
}

void RealtimeWorkers::start (int numThreads, std::function<void()> onThreadStart, std::function<BeforeJob()> perThread)
{
    stop();
    quit.store (false);
    for (int i = 0; i < std::max (0, numThreads); ++i)
        threads.emplace_back ([this, onThreadStart, perThread] { loop (onThreadStart, perThread); });
    running.store (static_cast<int> (threads.size()));
}

void RealtimeWorkers::stop()
{
    if (threads.empty())
        return;
    running.store (0);
    quit.store (true);
    wake.release (static_cast<std::ptrdiff_t> (threads.size()));
    for (auto& t : threads)
        t.join();
    threads.clear();
    // Jobs nobody took run here, so whoever waits for them is not left waiting.
    while (runOne (Priority::urgent) || runOne (Priority::normal))
    {
    }
}

void RealtimeWorkers::wakeAll() noexcept
{
    // (A wake-up that finds its helper gone, the threads being stopped meanwhile, is left over:
    // the next helpers wake once for nothing.)
    if (const int n = running.load(); n > 0)
        wake.release (n);
}

void RealtimeWorkers::loop (const std::function<void()>& onThreadStart, const std::function<BeforeJob()>& perThread)
{
    if (onThreadStart)
        onThreadStart();
    // This helper's own (destroyed here, when the thread ends).
    const BeforeJob beforeJob = perThread ? perThread() : BeforeJob {};
    for (;;)
    {
        wake.acquire();
        if (quit.load())
            return;
        // Urgent jobs first, and again between long ones. Before each job, not only on waking:
        // a busy helper does not sleep between its jobs.
        for (;;)
        {
            if (beforeJob)
                beforeJob();
            if (! (runOne (Priority::urgent) || runOne (Priority::normal)))
                break;
        }
    }
}

bool RealtimeWorkers::push (JobFunction fn, void* context, int count, Priority priority, int first) noexcept
{
    if (count <= 0)
        return true;
    Queue& q = queueOf (priority);
    const std::uint64_t t = q.tail.load (std::memory_order_relaxed);
    if (t + static_cast<std::uint64_t> (count) - q.head.load (std::memory_order_acquire) > static_cast<std::uint64_t> (capacity))
        return false;
    for (int i = 0; i < count; ++i)
    {
        Job& job = q.jobs[static_cast<std::size_t> ((t + static_cast<std::uint64_t> (i)) % capacity)];
        job.fn.store (fn, std::memory_order_relaxed);
        job.context.store (context, std::memory_order_relaxed);
        job.index.store (first + i, std::memory_order_relaxed);
    }
    q.tail.store (t + static_cast<std::uint64_t> (count), std::memory_order_release);
    if (! threads.empty())
        wake.release (std::min<std::ptrdiff_t> (count, static_cast<std::ptrdiff_t> (threads.size())));
    return true;
}

bool RealtimeWorkers::runOne (Priority priority) noexcept
{
    Queue& q = queueOf (priority);
    std::uint64_t h = q.head.load (std::memory_order_acquire);
    for (;;)
    {
        if (h >= q.tail.load (std::memory_order_acquire))
            return false;
        // Copy the job before claiming it: once head moves past it, the producer may reuse the slot.
        const Job& slot = q.jobs[static_cast<std::size_t> (h % capacity)];
        const JobFunction fn = slot.fn.load (std::memory_order_relaxed);
        void* const context = slot.context.load (std::memory_order_relaxed);
        const int index = slot.index.load (std::memory_order_relaxed);
        if (q.head.compare_exchange_weak (h, h + 1, std::memory_order_acq_rel, std::memory_order_acquire))
        {
            fn (context, index);
            return true;
        }
    }
}

int RealtimeWorkers::queued (Priority priority) const noexcept
{
    const Queue& q = queueOf (priority);
    return static_cast<int> (q.tail.load (std::memory_order_acquire) - q.head.load (std::memory_order_acquire));
}

} // namespace gss
