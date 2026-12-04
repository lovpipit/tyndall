// The visualization on its own (S3-8): the GPU renderer fed a synthetic scene like the
// approved sample's (docs/art/resin_beads.html: the same melody and harmonics, three layers
// with their own playheads, grains by the grain shape, attacks at the notes' starts), so the
// look can be checked without a host. Saves PNG frames and quits:
//   gss_view_demo --out <folder> [--shape 0.22] [--classic] [--ab] [--mix 0.3] [--cursor 0.6] [--at 2.0,4.0] [--glint 0.3]

#include "plugin/ResinRenderer.h"

#include <juce_gui_extra/juce_gui_extra.h>

#include <cmath>
#include <random>

namespace
{
using O = GssAudioProcessor::Overview;
constexpr double sampleSeconds = 8.0;
struct Note
{
    int midi;
    double from, to, level;
};
const Note melody[] { { 45, 0.0, 8.0, 0.7 }, { 57, 0.0, 1.0, 1.0 }, { 61, 1.0, 2.0, 1.0 }, { 64, 2.0, 3.2, 1.0 }, { 69, 3.2, 4.4, 1.0 },
                      { 66, 4.4, 5.4, 1.0 }, { 68, 5.4, 6.4, 1.0 }, { 71, 6.4, 7.2, 1.0 }, { 69, 7.2, 8.0, 1.0 } };
const float regions[3][2] { { 36.0f, 57.0f }, { 52.0f, 76.0f }, { 70.0f, 96.0f } };

std::shared_ptr<O> sceneOverview()
{
    auto o = std::make_shared<O>();
    o->seconds = sampleSeconds;
    o->layers = 3;
    o->spectrum.assign (static_cast<std::size_t> (O::noteRows) * O::columns, 0.0f);
    for (const auto& n : melody)
        for (int h = 1; h <= 6; ++h)
        {
            const int row = static_cast<int> (std::lround (n.midi + 12.0 * std::log2 (h))) - O::noteLow;
            if (row < 0 || row >= O::noteRows)
                continue;
            for (int c = 0; c < O::columns; ++c)
            {
                const double t = (c + 0.5) / O::columns * sampleSeconds;
                if (t < n.from || t >= n.to)
                    continue;
                const double fade = n.to - n.from >= 8.0 ? 1.0 : 1.0 - 0.7 * (t - n.from) / (n.to - n.from);
                const double amp = n.level / std::sqrt (static_cast<double> (h)) * fade;
                const float level = static_cast<float> (std::clamp (1.0 + 20.0 * std::log10 (amp) / 60.0, 0.0, 1.0));
                auto& cell = o->spectrum[static_cast<std::size_t> (row) * O::columns + static_cast<std::size_t> (c)];
                cell = std::max (cell, level);
            }
        }
    for (const auto& r : regions)
    {
        o->layerLowNote.push_back (r[0]);
        o->layerHighNote.push_back (r[1]);
        o->layerCentreNote.push_back (0.5f * (r[0] + r[1]));
    }
    o->keyShown = gss::Key { 9, gss::Mode::major };
    return o;
}

class Demo final : public juce::Component, private juce::Timer
{
public:
    Demo (juce::File folder, float grainShape, bool classicMode, bool twoWindows, std::vector<double> snapAt, float glintAt)
        : out (std::move (folder)), shape (grainShape), classic (classicMode), ab (twoWindows), times (std::move (snapAt)), glintFixed (glintAt)
    {
        setSize (680, ab ? 470 : 250);
        overview = sceneOverview();
        renderer.setContext (&context);
        context.setRenderer (&renderer);
        context.setPreferredVersion ({ 3, 2 });
        context.setPreferredProfile (juce::OpenGLProfile::core);
        context.setComponentPaintingEnabled (false);
        context.setContinuousRepainting (true);
        context.attachTo (*this);
        started = juce::Time::getMillisecondCounterHiRes() * 0.001;
        startTimerHz (60);
    }
    ~Demo() override { context.detach(); }

private:
    juce::OpenGLContext context;
    gssvis::ResinRenderer renderer;
    juce::File out;
    float shape;
    bool classic, ab;
    std::vector<double> times;
    float glintFixed;
    std::shared_ptr<O> overview;
    std::shared_ptr<const std::vector<gssvis::Bead>> beads;
    juce::Rectangle<float> beadsFor;
    double started = 0.0, last = 0.0;
    double pos[3] { 0.0, 7.3, 0.6 };
    const double speed[3] { 1.0, 0.85, 1.15 };
    double accumulate[3] {};
    std::vector<gss::Particle> particles;
    gssvis::GlintBand glint;
    std::mt19937 random { 11 };
    std::size_t nextShot = 0;
    bool waiting = false;

public:
    float mix = 0.3f, cursor = -1.0f;  // B's share (with --ab); the cursor across window A (< 0: none)

private:

    double uniform (double lo, double hi) { return std::uniform_real_distribution<double> (lo, hi) (random); }

    void spawn (int k, double now)
    {
        const double spray = 0.34;
        const double at = pos[k] + (uniform (0.0, 1.0) + uniform (0.0, 1.0) - 1.0) * spray * 0.5;
        const double q = std::fmod (std::fmod (at, sampleSeconds) + sampleSeconds, sampleSeconds);
        std::vector<std::pair<float, double>> candidates;
        for (const auto& n : melody)
            if (q >= n.from && q < n.to)
                for (int h = 1; h <= 6; ++h)
                {
                    const float m = static_cast<float> (n.midi + 12.0 * std::log2 (h));
                    if (m >= regions[k][0] && m <= regions[k][1])
                        candidates.push_back ({ m, n.level / h });
                }
        gss::Particle p;
        p.layer = static_cast<std::int8_t> (classic ? -1 : k);
        p.slot = static_cast<std::uint8_t> (ab && uniform (0.0, 1.0) < mix ? 1 : 0);
        p.stamp = now;
        p.gain = 1.0f;
        const double s = shape;
        p.lengthSec = static_cast<float> (0.14 + s * 0.95 + uniform (0.0, 0.08));
        p.spanSec = static_cast<float> (0.02 + s * s * 1.0);
        p.sourceSec = static_cast<float> (q - p.spanSec * 0.5);
        p.kind = s >= 0.6 ? gss::Particle::Kind::tile : gss::Particle::Kind::grain;
        float m = regions[k][0] + static_cast<float> (uniform (0.0, 1.0)) * (regions[k][1] - regions[k][0]);
        if (! candidates.empty() && uniform (0.0, 1.0) < 0.85)
        {
            double total = 0.0;
            for (auto& c : candidates)
                total += c.second;
            double u = uniform (0.0, total);
            for (auto& c : candidates)
                if ((u -= c.second) <= 0.0)
                {
                    m = c.first;
                    break;
                }
            m += static_cast<float> (uniform (-0.45, 0.45));
        }
        // The band: wide when vertical (several semitones), narrow when horizontal.
        const float halfBand = static_cast<float> (0.5 + 10.0 * std::pow (1.0 - s, 1.6));
        const auto hz = [] (float midi) { return 440.0f * std::exp2 ((midi - 69.0f) / 12.0f); };
        p.loHz = hz (m - halfBand);
        p.hiHz = hz (m + halfBand);
        particles.push_back (p);
    }

    void timerCallback() override
    {
        const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
        const double dt = last > 0.0 ? std::min (0.05, now - last) : 1.0 / 60.0;
        last = now;
        const double t = now - started;
        double previous[3];
        for (int k = 0; k < 3; ++k)
        {
            previous[k] = pos[k];
            pos[k] = std::fmod (pos[k] + dt * 0.5 * speed[k], sampleSeconds);
        }
        const double rate = 36.0 * (1.0 - shape) + 7.0;
        for (int k = 0; k < 3; ++k)
            for (accumulate[k] += rate * dt; accumulate[k] >= 1.0; accumulate[k] -= 1.0)
                spawn (k, now);
        // Attacks at the notes' starts as the main playhead passes them.
        for (const auto& n : melody)
        {
            if (n.from <= 0.0)
                continue;
            const bool crossed = previous[0] <= pos[0] ? (n.from > previous[0] && n.from <= pos[0]) : (n.from > previous[0] || n.from <= pos[0]);
            if (crossed)
            {
                gss::Particle a;
                a.kind = gss::Particle::Kind::attack;
                a.sourceSec = static_cast<float> (n.from);
                a.stamp = now;
                a.gain = 1.0f;
                particles.push_back (a);
            }
        }
        particles.erase (std::remove_if (particles.begin(), particles.end(), [now] (const gss::Particle& p) { return now - p.stamp > 2.0; }),
                         particles.end());
        if (glintFixed >= 0.0f)
            glint = {}, glint.follow (10.0, true, 20.0f + glintFixed * 640.0f, 16.0f);

        gssvis::Scene scene;
        scene.windows = ab ? 2 : 1;
        scene.time = t;
        scene.background = juce::Colour (0xff09090b);
        for (int wi = 0; wi < scene.windows; ++wi)
        {
            auto& w = scene.window[static_cast<std::size_t> (wi)];
            w.slab = { 20.0f, 16.0f + wi * 220.0f, 640.0f, 214.0f };
            w.plot = { w.slab.getX() + 44.0f, w.slab.getY() + 12.0f, w.slab.getWidth() - 58.0f, w.slab.getHeight() - 24.0f };
            w.overview = overview;
            if (beads == nullptr || beadsFor != w.plot.withPosition (0.0f, 0.0f))
            {
                beads = std::make_shared<const std::vector<gssvis::Bead>> (gssvis::layBeads (*overview, w.plot.getWidth(), w.plot.getHeight(), 0.6f));
                beadsFor = w.plot.withPosition (0.0f, 0.0f);
            }
            // (one sample on each window, its clip the whole plot)
            w.pieces[0] = {};
            w.pieces[0].overview = overview;
            w.pieces[0].beads = beads;
            w.pieces[0].slot = wi;
            w.numPieces = 1;
            w.glintX = glint.across (w.slab.getX(), w.slab.getY(), w.slab.getWidth());
            w.look = gssvis::windowLight (wi, ab, wi == 0 ? 1.0f - mix : mix);
            if (cursor >= 0.0f && wi == 0)
            {
                w.cursorX = cursor * w.plot.getWidth();
                w.cursorActive = true;
            }
            const float pw = w.plot.getWidth(), ph = w.plot.getHeight();
            if (classic)
            {
                // The curtain: 48 stretches, an offset curve (highs later: read earlier).
                const int bands = 48;
                for (int b = 0; b < bands; ++b)
                {
                    const float x01 = (b + 0.5f) / bands;
                    const double at = pos[0] - 0.9 * (2.0 * x01 - 1.0) * 0.5;
                    gssvis::Scene::Beam beam;
                    beam.x = static_cast<float> (std::fmod (std::fmod (at, sampleSeconds) + sampleSeconds, sampleSeconds) / sampleSeconds) * pw;
                    beam.halfWidth = 0.34f / static_cast<float> (sampleSeconds) * pw * 0.5f;
                    const float note = 28.0f + x01 * (124.0f - 28.0f);
                    const float y = ph * (1.0f - gssvis::noteToY (note)), step = ph / (gssvis::noteTop - gssvis::noteBottom) * (96.0f / bands);
                    beam.top = y - step * 0.5f;
                    beam.bottom = y + step * 0.5f;
                    beam.light = std::clamp (gssvis::noteToY (note), 0.0f, 1.0f);
                    beam.fullHeight = false;
                    w.beams.push_back (beam);
                }
            }
            else
                for (int k = 0; k < 3; ++k)
                {
                    gssvis::Scene::Beam beam;
                    beam.x = static_cast<float> (pos[k] / sampleSeconds) * pw;
                    beam.halfWidth = 0.34f / static_cast<float> (sampleSeconds) * pw * 0.5f;
                    beam.top = ph * (1.0f - gssvis::noteToY (regions[k][1]));
                    beam.bottom = ph * (1.0f - gssvis::noteToY (regions[k][0]));
                    beam.light = gssvis::layerLight (k, 3);
                    w.beams.push_back (beam);
                }
            for (const auto& p : particles)
            {
                if (static_cast<int> (p.slot) != wi)
                    continue;
                gssvis::Footprint f;
                if (gssvis::footprintOf (p, now, *overview, pw, ph, 1.0f, f))
                    w.footprints.push_back (f);
            }
        }
        renderer.setScene (scene);
        if (renderer.failed())
        {
            std::printf ("renderer failed: %s\n", renderer.failureReason().toRawUTF8());
            juce::JUCEApplication::getInstance()->setApplicationReturnValue (1);
            juce::JUCEApplication::quit();
            return;
        }
        if (nextShot < times.size() && t >= times[nextShot] && ! waiting)
        {
            renderer.requestSnapshot();
            waiting = true;
        }
        juce::Image shot;
        if (waiting && renderer.takeSnapshot (shot))
        {
            const auto file = out.getChildFile ("view_" + juce::String (nextShot) + ".png");
            file.deleteFile();
            juce::FileOutputStream stream (file);
            juce::PNGImageFormat().writeImageToStream (shot, stream);
            std::printf ("saved %s (%d x %d, frame %d)\n", file.getFullPathName().toRawUTF8(), shot.getWidth(), shot.getHeight(), renderer.framesDrawn());
            waiting = false;
            if (++nextShot >= times.size())
                juce::JUCEApplication::quit();
        }
        if (t > 30.0)
            juce::JUCEApplication::quit();
    }
};

class DemoApp final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "gss_view_demo"; }
    const juce::String getApplicationVersion() override { return "0.1"; }
    void initialise (const juce::String& commandLine) override
    {
        auto args = juce::StringArray::fromTokens (commandLine, true);
        const auto value = [&] (const juce::String& name, const juce::String& fallback) {
            const int i = args.indexOf (name);
            return i >= 0 && i + 1 < args.size() ? args[i + 1].unquoted() : fallback;
        };
        juce::File folder (value ("--out", juce::File::getSpecialLocation (juce::File::tempDirectory).getFullPathName()));
        folder.createDirectory();
        std::vector<double> times;
        for (const auto& s : juce::StringArray::fromTokens (value ("--at", "2.0,4.0"), ",", ""))
            times.push_back (s.getDoubleValue());
        window = std::make_unique<juce::DocumentWindow> ("gss_view_demo", juce::Colours::black, juce::DocumentWindow::closeButton);
        window->setUsingNativeTitleBar (true);
        auto* demo = new Demo (folder, value ("--shape", "0.22").getFloatValue(), args.contains ("--classic"), args.contains ("--ab"), times,
                               value ("--glint", "-1").getFloatValue());
        demo->mix = value ("--mix", "0.3").getFloatValue();
        demo->cursor = value ("--cursor", "-1").getFloatValue();
        window->setContentOwned (demo,
                                 true);
        window->centreWithSize (window->getWidth(), window->getHeight());
        window->setVisible (true);
    }
    void shutdown() override { window = nullptr; }

private:
    std::unique_ptr<juce::DocumentWindow> window;
};
} // namespace

START_JUCE_APPLICATION (DemoApp)
