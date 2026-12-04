#pragma once

// The GPU view's moving part, worked out on the GL thread at each frame's own time (2026-11-06:
// the user saw the picture drop frames, the sound fine; ARCHITECTURE §11.12).
// Before, the message thread's 60 Hz timer made every scene: on a display refreshing 150 times a
// second each was shown for 2 or 3 frames in turn (the motion in uneven steps), and late whenever
// the message thread was (in a host it is the host's own, busy with its own drawing).
// Now each frame takes the particles and the playheads from the processor itself (a ring with one
// reader, a snapshot any thread may read) and works out at its own time what moves: the beams,
// the grains' footprints, the attacks' flashes, the windows' light following them, the glint band
// following the mouse. The message thread's scene keeps the rest (the layout, the beads, the
// controls, the cursor) and still comes 60 times a second.

#include "plugin/PluginProcessor.h"
#include "plugin/ResinRenderer.h"

#include <array>
#include <atomic>
#include <vector>

class LiveLight final : public gssvis::LiveSource
{
public:
    explicit LiveLight (GssAudioProcessor& p);
    // GL thread, each frame of a live scene: its moving part at `now` (seconds on juce::Time's
    // high-resolution counter). It only assigns, so a scene drawn again keeps the message
    // thread's part as it was. While scenes are not live the particles are left to the message
    // thread (the software view takes them).
    void fill (gssvis::Scene& scene, double now) override;
    // Any thread (tests): each window's light as its grains light it, and the share they cover.
    float light (int slot) const noexcept;
    float coverage (int slot) const noexcept;
    // Any thread (the editor's lamps): how much layer k's grains light window `slot` now (0..1,
    // eased as the rails are).
    float layerLight (int slot, int k) const noexcept;
    // Any thread (the SPACE page, 2026-11-07): the attacks' flash in A's window now (0..1).
    float attackFlash() const noexcept { return shownFlash.load (std::memory_order_relaxed); }
    // Any thread (the editor's overview strip, 2026-11-07): where the latest note's main playhead
    // is on the tracks' timeline (seconds; < 0: no note sounds).
    double playheadSeconds() const noexcept { return shownPlayhead.load (std::memory_order_relaxed); }

private:
    void keep (const gss::Particle* list, int count, double now, const gssvis::Scene& scene);
    void fillWindow (gssvis::Scene::Window& w, int slot, const GssAudioProcessor::Playheads& h, double resting, float snap, double now);

    GssAudioProcessor& processor;
    gss::ParamRead positionParam;  // (as it is heard: where a macro holds it, if one does)
    std::array<gss::Particle, 2048> taken {};
    std::array<std::vector<gss::Particle>, 2> kept;  // each sample's, sounding, until their light is out
    bool wasLive = false;
    double lastFrame = 0.0;
    std::array<float, 2> sound {};  // each window's light, eased
    std::array<std::atomic<float>, 2> shownLight {}, shownCoverage {};
    std::array<std::array<float, gssvis::Scene::maxRails>, 2> layerEase {};  // each layer's light, eased
    std::array<std::array<float, gssvis::Scene::maxRungs>, 2> rungEase {};   // each Classic band's, eased (by its band)
    std::array<float, 2> rungGapEased { -1.0f, -1.0f };                     // the rungs' spacing they were eased at
    std::array<std::array<std::atomic<float>, gssvis::Scene::maxRails>, 2> shownLayer {};
    std::atomic<double> shownPlayhead { -1.0 };
    std::atomic<float> shownFlash { 0.0f };
    gssvis::GlintBand glint;
};
