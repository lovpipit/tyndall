#pragma once

// Load-time work spread over a few threads (architecture §6: the analysis pool runs at most
// four threads, at low priority, off the audio thread). Not real-time safe: it starts and
// joins threads on every call, which costs microseconds against stages of tens of milliseconds.

#include <algorithm>
#include <atomic>
#include <exception>
#include <thread>
#include <vector>

namespace gss
{

// Thrown by the load-time stages when the caller's cancel flag is set (they check it between
// steps, every few hundred milliseconds at most).
struct AnalysisCancelled : std::exception
{
    const char* what() const noexcept override { return "analysis cancelled"; }
};

inline void throwIfCancelled (const std::atomic<bool>* cancel)
{
    if (cancel != nullptr && cancel->load (std::memory_order_relaxed))
        throw AnalysisCancelled();
}

// Calls f (begin, end, worker) on `threads` contiguous parts of [0, count) at once and waits
// for them; worker is 0 .. threads - 1 (for per-thread scratch). The calling thread does part 0.
// If a part throws, the others still finish and the first exception (by part) is rethrown.
template <typename F>
void parallelFor (int count, int threads, F&& f)
{
    threads = std::clamp (threads, 1, std::max (1, count));
    if (threads == 1)
    {
        f (0, count, 0);
        return;
    }
    std::vector<std::exception_ptr> errors (static_cast<std::size_t> (threads));
    auto part = [count, threads] (int i) { return static_cast<int> (static_cast<long long> (count) * i / threads); };
    auto run = [&f, &part, &errors] (int t) {
        try { f (part (t), part (t + 1), t); }
        catch (...) { errors[static_cast<std::size_t> (t)] = std::current_exception(); }
    };
    {
        std::vector<std::thread> pool;
        pool.reserve (static_cast<std::size_t> (threads - 1));
        try
        {
            for (int t = 1; t < threads; ++t)
                pool.emplace_back (run, t);
        }
        catch (...)  // no thread for the rest: do them here
        {
            for (int t = static_cast<int> (pool.size()) + 1; t < threads; ++t)
                run (t);
        }
        run (0);
        for (auto& th : pool)
            th.join();
    }
    for (const auto& e : errors)
        if (e)
            std::rethrow_exception (e);
}

} // namespace gss
