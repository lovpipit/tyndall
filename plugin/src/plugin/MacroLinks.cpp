#include "plugin/MacroLinks.h"

#include <algorithm>

namespace gss
{

const juce::Identifier MacroLinks::treeId ("MACROS");

namespace
{
const juce::Identifier linkId ("LINK"), nameId ("NAME"), macroProp ("macro"), idProp ("id"), fromProp ("from"), toProp ("to"), nameProp ("name");

juce::String macroParamId (int m)
{
    return "macro" + juce::String (m + 1);
}
} // namespace

float MacroLinks::Cell::held (int m) const noexcept
{
    const float u = std::clamp (owner->macroValue (m), 0.0f, 1.0f);
    float a = 0.0f, b = 1.0f;
    unpacked (range.load(), a, b);
    return parameter->convertFrom0to1 (std::clamp (a + (b - a) * u, 0.0f, 1.0f));
}

bool MacroLinks::canHold (const juce::RangedAudioParameter& parameter)
{
    if (dynamic_cast<const juce::AudioParameterFloat*> (&parameter) == nullptr || ! parameter.isAutomatable())
        return false;
    const auto id = parameter.getParameterID();
    if (id == "outputGain" || id == "mixB")
        return false;
    for (int m = 0; m < numMacros; ++m)
        if (id == macroParamId (m))
            return false;
    return true;
}

void MacroLinks::prepare (juce::AudioProcessorValueTreeState& state)
{
    for (int m = 0; m < numMacros; ++m)
        macroRaw[static_cast<std::size_t> (m)] = state.getRawParameterValue (macroParamId (m));
    for (auto* p : state.processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p); ranged != nullptr && canHold (*ranged))
        {
            auto c = std::make_unique<Cell>();
            c->parameter = ranged;
            c->owner = this;
            cells[ranged->getParameterID()] = std::move (c);
        }
}

const MacroLinks::Cell* MacroLinks::cellOf (const juce::String& id) const
{
    const auto it = cells.find (id);
    return it != cells.end() ? it->second.get() : nullptr;
}

MacroLinks::Cell* MacroLinks::cell (const juce::String& id)
{
    const auto it = cells.find (id);
    return it != cells.end() ? it->second.get() : nullptr;
}

bool MacroLinks::link (int macro, const juce::String& id, float from, float to)
{
    auto* c = cell (id);
    if (c == nullptr || macro < 0 || macro >= numMacros)
        return false;
    from = std::clamp (from, 0.0f, 1.0f);
    to = std::clamp (to, 0.0f, 1.0f);
    const auto mine = std::find_if (links.begin(), links.end(), [&] (const Link& l) { return l.id == id; });
    if (mine != links.end())
    {
        if (mine->macro != macro)
            return false;  // (another macro's)
        mine->from = from;
        mine->to = to;
    }
    else
    {
        if (std::count_if (links.begin(), links.end(), [macro] (const Link& l) { return l.macro == macro; }) >= maxPerMacro)
            return false;
        links.push_back ({ macro, id, from, to });
    }
    // (its range, one value, before the macro that holds it)
    c->range.store (Cell::packed (from, to));
    c->macro.store (macro);
    ++changes;
    return true;
}

void MacroLinks::unlink (const juce::String& id)
{
    if (auto* c = cell (id))
        c->macro.store (-1);
    const auto before = links.size();
    links.erase (std::remove_if (links.begin(), links.end(), [&] (const Link& l) { return l.id == id; }), links.end());
    if (links.size() != before)
        ++changes;
}

void MacroLinks::swap (const juce::String& id)
{
    for (auto& l : links)
        if (l.id == id)
        {
            std::swap (l.from, l.to);
            if (auto* c = cell (id))
                c->range.store (Cell::packed (l.from, l.to));
            ++changes;
        }
}

void MacroLinks::suspend (const juce::String& id)
{
    if (auto* c = cell (id))
        c->macro.store (-1);
    ++changes;
}

void MacroLinks::clear()
{
    for (auto& [id, c] : cells)
        c->macro.store (-1);
    if (! links.empty())
        ++changes;
    links.clear();
    for (auto& n : names)
        n.clear();
}

int MacroLinks::macroOf (const juce::String& id) const
{
    for (const auto& l : links)
        if (l.id == id)
            return l.macro;
    return -1;
}

std::vector<MacroLinks::Link> MacroLinks::linksOf (int macro) const
{
    std::vector<Link> mine;
    for (const auto& l : links)
        if (l.macro == macro)
            mine.push_back (l);
    return mine;
}

juce::String MacroLinks::name (int macro) const
{
    if (macro < 0 || macro >= numMacros)
        return {};
    const auto& given = names[static_cast<std::size_t> (macro)];
    return given.isNotEmpty() ? given : "Macro " + juce::String (macro + 1);
}

void MacroLinks::setName (int macro, const juce::String& name)
{
    if (macro < 0 || macro >= numMacros)
        return;
    const auto trimmed = name.trim().substring (0, 24);
    names[static_cast<std::size_t> (macro)] = trimmed == "Macro " + juce::String (macro + 1) ? juce::String() : trimmed;
    ++changes;
}

juce::ValueTree MacroLinks::toTree() const
{
    juce::ValueTree tree (treeId);
    for (int m = 0; m < numMacros; ++m)
        if (names[static_cast<std::size_t> (m)].isNotEmpty())
            tree.appendChild (juce::ValueTree (nameId, { { macroProp, m }, { nameProp, names[static_cast<std::size_t> (m)] } }), nullptr);
    for (const auto& l : links)
        tree.appendChild (juce::ValueTree (linkId, { { macroProp, l.macro }, { idProp, l.id }, { fromProp, l.from }, { toProp, l.to } }), nullptr);
    return tree;
}

void MacroLinks::fromTree (const juce::ValueTree& tree)
{
    // (the new links made over the old ones, then what is no longer held let go: a parameter held
    // before and after is never its own for a moment in between)
    const auto before = links;
    links.clear();
    for (auto& n : names)
        n.clear();
    // (2026-11-30) Links of before to Noise snap, now within Tune noise's first quarter: Tune noise,
    // a quarter as far (unless Tune noise is held itself); to Follow (gone): let go.
    const bool tuneHeld = tree.isValid() && tree.getChildWithProperty (idProp, "noiseTune").isValid();
    if (tree.isValid())
        for (const auto& node : tree)
        {
            const int m = static_cast<int> (node.getProperty (macroProp, -1));
            if (node.hasType (nameId))
                setName (m, node.getProperty (nameProp).toString());
            else if (node.hasType (linkId))
            {
                juce::String id = node.getProperty (idProp).toString();
                float from = static_cast<float> (static_cast<double> (node.getProperty (fromProp, 0.0))),
                      to = static_cast<float> (static_cast<double> (node.getProperty (toProp, 1.0)));
                if (id == "follow" || (id == "noiseSnap" && tuneHeld))
                    continue;
                if (id == "noiseSnap")
                {
                    id = "noiseTune";
                    from *= 0.25f;
                    to *= 0.25f;
                }
                link (m, id, from, to);
            }
        }
    for (const auto& old : before)
        if (std::none_of (links.begin(), links.end(), [&] (const Link& l) { return l.id == old.id; }))
            if (auto* c = cell (old.id))
                c->macro.store (-1);
    ++changes;
}

} // namespace gss
