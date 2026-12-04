#pragma once

// The macros' links (2026-11-14, docs/UI_PLAN.md decisions 8 and 9). A macro holds parameters:
// each between two places in its range, where it is with the macro at 0 % and at 100 %. A
// parameter held is where its macro has it and nowhere else; its own value stays as it was and is
// heard again when it is let go. One macro a parameter, eight parameters a macro.
//
// Worked out in the engine: whatever reads a parameter reads it through a ParamRead, which gives
// the parameter's own value or, held, its place for the macro's value now. Nothing is changed
// through the host (no stream of parameter changes for it to record or redraw).
//
// What a macro can hold: a continuous parameter the host may automate (so not what rebuilds the
// instrument), other than the output's level and the A/B mix (the simple mode's own two controls)
// and the macros themselves.

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace gss
{

class MacroLinks
{
public:
    static constexpr int numMacros = 8, maxPerMacro = 8;

    // A parameter a macro can hold: read by the audio thread (the atomics), set by the message thread.
    struct Cell
    {
        juce::RangedAudioParameter* parameter = nullptr;
        const MacroLinks* owner = nullptr;
        std::atomic<int> macro { -1 };                    // which holds it (-1: none)
        // Its places (0..1 of its range) at the macro's 0 % and 100 %, as one value: whatever reads it
        // never has one end of a new range with the other end of the old.
        std::atomic<std::uint64_t> range { packed (0.0f, 1.0f) };
        static std::uint64_t packed (float from, float to) noexcept
        {
            std::uint32_t a = 0, b = 0;
            std::memcpy (&a, &from, sizeof (a));
            std::memcpy (&b, &to, sizeof (b));
            return (static_cast<std::uint64_t> (a) << 32) | b;
        }
        static void unpacked (std::uint64_t both, float& from, float& to) noexcept
        {
            const auto a = static_cast<std::uint32_t> (both >> 32), b = static_cast<std::uint32_t> (both & 0xffffffffu);
            std::memcpy (&from, &a, sizeof (a));
            std::memcpy (&to, &b, sizeof (b));
        }
        // Its value (the parameter's own units) where macro `m` has it now.
        float held (int m) const noexcept;
    };
    struct Link
    {
        int macro = 0;
        juce::String id;
        float from = 0.0f, to = 1.0f;
    };

    // Once, before anything reads through it: a cell for every parameter a macro can hold.
    void prepare (juce::AudioProcessorValueTreeState& state);
    static bool canHold (const juce::RangedAudioParameter& parameter);
    const Cell* cellOf (const juce::String& id) const;

    // (the message thread)
    // Macro `macro` holds it from `from` to `to` (its range set again if it holds it already).
    // False: not one a macro can hold, another macro's, or the macro has its eight.
    bool link (int macro, const juce::String& id, float from, float to);
    void unlink (const juce::String& id);
    void swap (const juce::String& id);   // its two ends exchanged
    // Its own value heard for now (while it is turned to set its range anew); link() holds it again.
    void suspend (const juce::String& id);
    void clear();
    int macroOf (const juce::String& id) const;
    std::vector<Link> linksOf (int macro) const;   // in the order they were made
    juce::String name (int macro) const;           // ("Macro 3" until it is given one)
    void setName (int macro, const juce::String& name);
    // Bumped by every change (what shows the links looks again).
    int version() const noexcept { return changes.load(); }

    // Kept with the project and in presets: a node of the state's tree.
    static const juce::Identifier treeId;
    juce::ValueTree toTree() const;
    void fromTree (const juce::ValueTree& tree);   // (not valid: none)

    // Where macro `m` stands, 0..1: where it is turned to and what the matrix adds to it this block
    // (2026-11-18: the macros are targets; set by the audio thread, PluginProcessor's updateModulation).
    float macroValue (int m) const noexcept
    {
        const auto i = static_cast<std::size_t> (m);
        return std::clamp (macroRaw[i]->load (std::memory_order_relaxed) * 0.01f + added[i].load (std::memory_order_relaxed), 0.0f, 1.0f);
    }
    void setAdded (int m, float amount) noexcept { added[static_cast<std::size_t> (m)].store (amount, std::memory_order_relaxed); }

private:
    std::map<juce::String, std::unique_ptr<Cell>> cells;
    std::array<std::atomic<float>*, numMacros> macroRaw {};
    std::array<std::atomic<float>, numMacros> added {};
    std::vector<Link> links;                       // (the message thread's)
    std::array<juce::String, numMacros> names;
    std::atomic<int> changes { 0 };
    Cell* cell (const juce::String& id);
};

// A parameter's value as the engine reads it: its own, or where its macro holds it. Used as the
// atomic it stands for was (read->load()).
class ParamRead
{
public:
    ParamRead() = default;
    ParamRead (std::nullptr_t) noexcept {}
    ParamRead (std::atomic<float>* own, const MacroLinks::Cell* held) noexcept : raw (own), cell (held) {}

    float load() const noexcept
    {
        if (cell != nullptr)
            if (const int m = cell->macro.load(); m >= 0)
                return cell->held (m);
        return raw->load();
    }
    const ParamRead* operator->() const noexcept { return this; }
    bool operator== (std::nullptr_t) const noexcept { return raw == nullptr; }
    bool operator!= (std::nullptr_t) const noexcept { return raw != nullptr; }

private:
    std::atomic<float>* raw = nullptr;
    const MacroLinks::Cell* cell = nullptr;
};

} // namespace gss
