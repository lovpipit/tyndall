#pragma once

// Diagnostics for the editor's frame rate (2026-11-06: the picture dropping frames, the sound
// fine). With GSS_FRAME_LOG naming a file, the GL thread and the message thread each add a line
// to it every 2 s: how often their work came (intervals), how long it took, and (GL) how many
// frames were drawn holding the message lock (JUCE takes it when components are repainted).
// Off (the variable unset), nothing is measured.

#include <juce_core/juce_core.h>

#include <algorithm>
#include <mutex>
#include <vector>

namespace gssvis
{

class FrameLog
{
public:
    static FrameLog& get()
    {
        static FrameLog log;
        return log;
    }
    bool enabled() const noexcept { return path.isNotEmpty(); }
    void write (const juce::String& line)
    {
        const std::lock_guard<std::mutex> hold (lock);
        juce::File (path).appendText (line + "\n");
    }

private:
    FrameLog() : path (juce::SystemStats::getEnvironmentVariable ("GSS_FRAME_LOG", {})) {}
    juce::String path;
    std::mutex lock;
};

// One thread's recurring work: begin() and end() round each piece, report() every 2 s.
class FrameSeries
{
public:
    explicit FrameSeries (const char* what) : name (what) {}
    static double nowMs() noexcept { return juce::Time::getMillisecondCounterHiRes(); }
    void begin() noexcept
    {
        const double now = nowMs();
        if (last > 0.0)
            intervals.push_back (static_cast<float> (now - last));
        last = started = now;
        if (windowStart <= 0.0)
            windowStart = now;
    }
    void end (bool flagged = false, int width = 0, int height = 0, int level = -1) noexcept
    {
        const double now = nowMs();
        durations.push_back (static_cast<float> (now - started));
        flags += flagged ? 1 : 0;
        w = width;
        h = height;
        quality = level;
        if (now - windowStart >= 2000.0)
            report (now);
    }

    // A value of its own (the GPU's time a frame, ms) as the piece's duration.
    void add (float ms) noexcept
    {
        const double now = nowMs();
        if (windowStart <= 0.0)
            windowStart = now;
        durations.push_back (ms);
        if (now - windowStart >= 2000.0)
            report (now);
    }

private:
    static float at (std::vector<float>& v, double q)
    {
        if (v.empty())
            return 0.0f;
        std::sort (v.begin(), v.end());
        return v[static_cast<std::size_t> (std::min (static_cast<double> (v.size() - 1), q * static_cast<double> (v.size() - 1)))];
    }
    void report (double now)
    {
        const double seconds = (now - windowStart) / 1000.0;
        const int over25 = static_cast<int> (std::count_if (intervals.begin(), intervals.end(), [] (float x) { return x > 25.0f; }));
        const int over50 = static_cast<int> (std::count_if (intervals.begin(), intervals.end(), [] (float x) { return x > 50.0f; }));
        const auto n = static_cast<int> (durations.size());
        juce::String line;
        line << "[" << name << "] " << juce::String (static_cast<double> (n) / seconds, 1) << "/s"
             << "  interval p50 " << juce::String (at (intervals, 0.5), 1) << " p95 " << juce::String (at (intervals, 0.95), 1)
             << " max " << juce::String (at (intervals, 1.0), 1) << " ms, >25 ms " << over25 << ", >50 ms " << over50
             << "  work p50 " << juce::String (at (durations, 0.5), 2) << " p95 " << juce::String (at (durations, 0.95), 2)
             << " max " << juce::String (at (durations, 1.0), 2) << " ms";
        if (w > 0)
            line << "  locked " << flags << "/" << n << "  " << w << "x" << h;
        if (quality >= 0)
            line << "  quality " << quality;
        FrameLog::get().write (line);
        intervals.clear();
        durations.clear();
        flags = 0;
        windowStart = now;
    }

    const char* name;
    std::vector<float> intervals, durations;
    double last = 0.0, started = 0.0, windowStart = 0.0;
    int flags = 0, w = 0, h = 0, quality = -1;
};

} // namespace gssvis
