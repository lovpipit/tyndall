#pragma once

// The presets' parts (2026-11-18, docs/art/presets_ui.html; the user: "the presets' interface
// designed, in the style of the rest"). In the top bar a slot cut in: the whole preset's name
// between two arrows, a small light before it once the sound has been changed. A panel in the
// page's own place (no window, no frame): the four kinds of preset as tabs, each a list (the
// built-in ones, the user's), a row pressed loaded; at the right a name to keep this one under,
// and what else there is to do. Saving, renaming, deleting (into the system's bin) and what goes
// wrong are all said here: no menu, no dialog of the system's (but to load a file from elsewhere).

#include "plugin/SpaceWidgets.h"
#include "plugin/Ui.h"

#include <array>
#include <functional>
#include <map>
#include <vector>

namespace gsseditor
{

// The slot of the top bar.
class PresetSlot final : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum Zone { none = -1, before, name, after, chevron };
    PresetSlot() { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    std::function<void()> onToggle;
    std::function<void (int direction)> onStep;

    void show (const juce::String& newName, bool isEdited, bool isOpen, const juce::String& newNote, bool noteBad)
    {
        if (said == newName && edited == isEdited && open == isOpen && note == newNote && bad == noteBad)
            return;
        said = newName;
        edited = isEdited;
        open = isOpen;
        note = newNote;
        bad = noteBad;
        repaint();
    }
    juce::String shownForTests() const { return (edited ? "* " : "") + (note.isNotEmpty() ? note : said); }
    void press (Zone zone)
    {
        if ((zone == before || zone == after) && onStep)
            onStep (zone == before ? -1 : 1);
        else if ((zone == name || zone == chevron) && onToggle)
            onToggle();
    }
    Zone zoneAt (int x) const noexcept { return x < 22 ? before : x >= getWidth() - 20 ? chevron : x >= getWidth() - 42 ? after : name; }

    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        const auto b = getLocalBounds().toFloat();
        mat::well (g, b, 9.0f);
        if (open)
            LookAndFeel::underline (g, { b.getX() + 10.0f, b.getBottom() - 1.5f, b.getWidth() - 20.0f, 1.0f }, colours::accent);
        const auto arrow = [&] (float cx, bool left, bool isHot) {
            juce::Path p;
            p.startNewSubPath (cx + (left ? 2.0f : -2.0f), b.getCentreY() - 4.0f);
            p.lineTo (cx + (left ? -2.0f : 2.0f), b.getCentreY());
            p.lineTo (cx + (left ? 2.0f : -2.0f), b.getCentreY() + 4.0f);
            g.setColour (isHot ? colours::text.get() : colours::ash.get());
            g.strokePath (p, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };
        arrow (11.0f, true, hot == before);
        arrow (b.getRight() - 31.0f, false, hot == after);
        {
            const float cx = b.getRight() - 11.0f, cy = b.getCentreY() + (open ? 1.0f : -1.0f), d = open ? -1.0f : 1.0f;
            juce::Path p;
            p.startNewSubPath (cx - 3.0f, cy - 1.5f * d);
            p.lineTo (cx, cy + 1.5f * d);
            p.lineTo (cx + 3.0f, cy - 1.5f * d);
            g.setColour (hot == chevron ? colours::text.get() : colours::ash.get());
            g.strokePath (p, juce::PathStrokeType (1.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        float x = 26.0f;
        const float right = b.getRight() - 44.0f;
        if (edited && note.isEmpty())
        {
            mat::glow (g, { x + 3.0f, b.getCentreY() }, colours::accent, 0.5f, 6.0f);
            g.setColour (colours::accent);
            g.fillEllipse (x + 0.5f, b.getCentreY() - 2.5f, 5.0f, 5.0f);
            x += 11.0f;
        }
        g.setFont (uiFont (type::name));
        const bool empty = said.isEmpty() && note.isEmpty();
        g.setColour (note.isNotEmpty() ? (bad ? colours::text.get() : colours::dim.get()) : empty ? colours::ash.get() : hot == name ? colours::spark.get() : colours::text.get());
        g.drawText (note.isNotEmpty() ? note : empty ? juce::String ("No preset") : said, juce::Rectangle<float> (x, 0.0f, right - x, b.getHeight()), juce::Justification::centredLeft, true);
    }
    void mouseMove (const juce::MouseEvent& e) override { heat (zoneAt (e.x)); }
    void mouseExit (const juce::MouseEvent&) override { heat (none); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (getLocalBounds().contains (e.getPosition()) && ! e.mods.isPopupMenu())
            press (zoneAt (e.x));
    }

private:
    void heat (Zone z)
    {
        if (z != hot)
        {
            hot = z;
            repaint();
        }
    }
    juce::String said, note;
    bool edited = false, open = false, bad = false;
    Zone hot = none;
};

// A preset in a list: one of the user's files, or a built-in one (its number).
struct PresetEntry
{
    juce::String name;
    juce::File file;
    int builtIn = -1;
    bool own = false;     // (one of the user's own: renamed, deleted)
    bool sample = false;  // (a whole preset that carries its samples)
    juce::String meta;    // (2026-11-30: said faintly at its right: its kind and style, or where it is from)
};
struct PresetGroup
{
    juce::String title;
    std::vector<PresetEntry> entries;
};
// (2026-11-23) Where whole presets come from, as the panel's first drop-down lists them: a key the
// content knows it by, what is shown, a heading over it (Artists) if one starts there.
struct PresetSource
{
    juce::String key, label, heading;
};

// The list: the groups one under another, in columns filled one after another (more than fit: it
// scrolls sideways). The one in use a cast, lit key. One of the user's under the mouse: a pencil
// (its name changed where it stands) and a cross (asked once more, there).
class PresetList final : public juce::Component, private juce::TextEditor::Listener
{
public:
    static constexpr int rowHeight = 28, headHeight = 24, between = 18;
    std::function<void (const PresetEntry&, bool andClose)> onLoad;
    std::function<void (const PresetEntry&, const juce::String& newName)> onRename;
    std::function<void (const PresetEntry&)> onDelete;
    std::function<void()> onClose;  // (the row in use pressed twice: it is loaded already)

    PresetList()
    {
        editor.setFont (gssui::uiFont (gssui::type::name));
        editor.setIndents (6, 3);
        editor.addListener (this);
        addChildComponent (editor);
    }
    void set (std::vector<PresetGroup> newGroups, const juce::String& inUse, const juce::String& filter, int columnsWanted, int heightHave)
    {
        groups = std::move (newGroups);
        current = inUse;
        columns = std::max (1, columnsWanted);
        asking = -1;
        stopRenaming();
        // Its rows, column after column (2026-11-30: one column: one under another, as tall as they are).
        items.clear();
        const bool oneColumn = columns == 1;
        const int columnW = (viewWidth - (columns - 1) * between) / columns;
        int x = 0, y = 0;
        const auto place = [&] (int h) {
            if (! oneColumn && y + h > heightHave && y > 0)
            {
                x += columnW + between;
                y = 0;
            }
            const juce::Rectangle<int> box (x, y, columnW, h);
            y += h;
            return box;
        };
        const auto needle = filter.trim().toLowerCase();
        for (int gi = 0; gi < static_cast<int> (groups.size()); ++gi)
        {
            std::vector<int> shown;
            for (int ei = 0; ei < static_cast<int> (groups[static_cast<std::size_t> (gi)].entries.size()); ++ei)
                if (needle.isEmpty() || groups[static_cast<std::size_t> (gi)].entries[static_cast<std::size_t> (ei)].name.toLowerCase().contains (needle))
                    shown.push_back (ei);
            if (shown.empty())
                continue;
            if (! oneColumn && y + headHeight + rowHeight > heightHave && y > 0)
            {
                x += columnW + between;
                y = 0;
            }
            items.push_back ({ gi, -1, place (headHeight) });
            for (const int ei : shown)
                items.push_back ({ gi, ei, place (rowHeight) });
        }
        if (oneColumn)
            setSize (viewWidth, std::max (heightHave, y + 4));
        else
            setSize (std::max (viewWidth, x + columnW), heightHave);
        hot = -1;
        repaint();
    }
    // (2026-11-30) The row of the one in use (its box: the list scrolled to it), -1 none.
    int rowInUse() const { return rowOf (current); }
    int firstEntryRow() const
    {
        for (int i = 0; i < static_cast<int> (items.size()); ++i)
            if (items[static_cast<std::size_t> (i)].entry >= 0)
                return i;
        return -1;
    }
    void setViewWidth (int w) { viewWidth = std::max (100, w); }
    int rowsShown() const
    {
        int n = 0;
        for (const auto& i : items)
            n += i.entry >= 0 ? 1 : 0;
        return n;
    }
    // (tests, and the mouse: the row of that name; what is done to it)
    int rowOf (const juce::String& name) const
    {
        for (int i = 0; i < static_cast<int> (items.size()); ++i)
            if (items[static_cast<std::size_t> (i)].entry >= 0 && entryOf (i).name == name)
                return i;
        return -1;
    }
    bool isAsking() const noexcept { return asking >= 0; }
    bool isRenaming() const noexcept { return renaming >= 0; }
    void load (int row, bool andClose)
    {
        if (row >= 0 && row < static_cast<int> (items.size()) && items[static_cast<std::size_t> (row)].entry >= 0 && onLoad)
            onLoad (PresetEntry (entryOf (row)), andClose);
    }
    void askDelete (int row)
    {
        stopRenaming();
        asking = row >= 0 && row < static_cast<int> (items.size()) && items[static_cast<std::size_t> (row)].entry >= 0 && entryOf (row).own ? row : -1;
        repaint();
    }
    void answerDelete (bool yes)
    {
        const int row = asking;
        asking = -1;
        repaint();
        if (yes && row >= 0 && onDelete)
            onDelete (PresetEntry (entryOf (row)));
    }
    void startRenaming (int row)
    {
        asking = -1;
        if (row < 0 || row >= static_cast<int> (items.size()) || items[static_cast<std::size_t> (row)].entry < 0 || ! entryOf (row).own)
            return;
        renaming = row;
        editor.setColour (juce::TextEditor::backgroundColourId, gssui::colours::wellLo);
        editor.setColour (juce::TextEditor::outlineColourId, gssui::colours::panelEdge);
        editor.setColour (juce::TextEditor::focusedOutlineColourId, gssui::colours::accent.withAlpha (0.5f));
        editor.setColour (juce::TextEditor::textColourId, gssui::colours::text);
        editor.setBounds (items[static_cast<std::size_t> (row)].box.reduced (0, 3));
        editor.setText (entryOf (row).name, false);
        editor.setVisible (true);
        editor.grabKeyboardFocus();
        editor.selectAll();
        repaint();
    }
    void finishRenaming (const juce::String& newName)
    {
        const int row = renaming;
        stopRenaming();
        if (row >= 0 && newName.trim().isNotEmpty() && newName.trim() != entryOf (row).name && onRename)
            onRename (PresetEntry (entryOf (row)), newName.trim());
    }

    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        for (int i = 0; i < static_cast<int> (items.size()); ++i)
        {
            const auto& item = items[static_cast<std::size_t> (i)];
            const auto box = item.box.toFloat();
            if (item.entry < 0)
            {
                g.setFont (LookAndFeel::capsFont (type::least));
                g.setColour (colours::hint);
                g.drawText (groups[static_cast<std::size_t> (item.group)].title.toUpperCase(), box.withTrimmedLeft (9.0f).withTrimmedTop (4.0f), juce::Justification::centredLeft, true);
                continue;
            }
            if (i == renaming)
                continue;
            const auto& entry = entryOf (i);
            const bool inUse = entry.name == current, isHot = i == hot;
            g.setFont (uiFont (type::name));
            if (i == asking)
            {
                mat::well (g, box.reduced (0.0f, 2.0f), 8.0f);
                g.setColour (colours::text);
                g.drawText ("Delete " + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9c")) + entry.name + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9d")) + "?",
                            box.withTrimmedLeft (9.0f).withTrimmedRight (112.0f), juce::Justification::centredLeft, true);
                for (const bool yes : { true, false })
                {
                    const auto key = answerBox (i, yes).toFloat();
                    mat::key (g, key, 7.0f, yes ? 1.0f : 0.0f, hotAnswer == (yes ? 1 : 0) ? 1.0f : 0.0f, colours::accent, true);
                    g.setColour (colours::text);
                    g.setFont (uiFont (type::note));
                    g.drawText (yes ? "Delete" : "Keep", key, juce::Justification::centred, false);
                }
                continue;
            }
            // (2026-11-30, docs/art/presets_v2.html) the one in use: its row cut in a little, its bead
            // lit; under the mouse: a faint lift
            if (inUse)
                mat::well (g, box.reduced (0.0f, 2.0f), 7.0f);
            else if (isHot)
            {
                g.setColour (colours::sheen.withAlpha (theme().isLight ? 0.35f : 0.03f));
                g.fillRoundedRectangle (box.reduced (0.0f, 2.0f), 7.0f);
            }
            float x = box.getX() + 10.0f, right = box.getRight() - 8.0f;
            {
                const juce::Point<float> at (x + 3.0f, box.getCentreY());
                if (inUse)
                {
                    if (! theme().isLight)
                        mat::glow (g, at, colours::accent, 0.7f, 6.0f);
                    g.setColour (colours::accent);
                }
                else
                    g.setColour (colours::dust.withAlpha (0.22f));
                g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (at));
                x += 15.0f;
            }
            if (entry.own && isHot)
            {
                // The pencil and the cross.
                for (const bool cross : { false, true })
                {
                    const auto zone = actionBox (i, cross).toFloat();
                    const auto c = zone.getCentre();
                    g.setColour (hotAction == (cross ? 1 : 0) ? colours::text.get() : colours::ash.get());
                    if (cross)
                    {
                        g.drawLine (c.x - 3.2f, c.y - 3.2f, c.x + 3.2f, c.y + 3.2f, 1.2f);
                        g.drawLine (c.x - 3.2f, c.y + 3.2f, c.x + 3.2f, c.y - 3.2f, 1.2f);
                    }
                    else
                    {
                        g.drawLine (c.x - 3.6f, c.y + 3.6f, c.x + 2.6f, c.y - 2.6f, 1.6f);
                        g.drawLine (c.x - 4.2f, c.y + 4.4f, c.x + 0.4f, c.y + 4.4f, 1.0f);
                    }
                }
                right = static_cast<float> (actionBox (i, false).getX()) - 4.0f;
            }
            // (what it is, faintly at the right, unless its pencil and cross are there)
            if (entry.meta.isNotEmpty() && ! (entry.own && isHot))
            {
                g.setFont (uiFont (type::least));
                const float w = std::min (right - x - 60.0f, juce::GlyphArrangement::getStringWidth (uiFont (type::least), entry.meta) + 2.0f);
                if (w > 20.0f)
                {
                    g.setColour (colours::ash);
                    g.drawText (entry.meta, juce::Rectangle<float> (right - w, box.getY(), w, box.getHeight()), juce::Justification::centredRight, true);
                    right -= w + 10.0f;
                }
            }
            g.setFont (uiFont (type::name));
            const float nameW = std::min (right - x, juce::GlyphArrangement::getStringWidth (uiFont (type::name), entry.name) + 2.0f);
            g.setColour (inUse || isHot ? colours::text.get() : colours::dim.get());
            g.drawText (entry.name, juce::Rectangle<float> (x, box.getY(), nameW, box.getHeight()), juce::Justification::centredLeft, true);
            if (entry.sample && right - (x + nameW) > 60.0f)
            {
                // (it carries its samples: a small tag after its name)
                const auto font = uiFont (type::least);
                const float tw = juce::GlyphArrangement::getStringWidth (font, "samples") + 10.0f;
                const juce::Rectangle<float> tag (x + nameW + 8.0f, box.getCentreY() - 7.5f, tw, 15.0f);
                g.setColour (colours::dust.withAlpha (0.22f));
                g.drawRoundedRectangle (tag.reduced (0.5f), 4.5f, 1.0f);
                g.setFont (font);
                g.setColour (colours::ash);
                g.drawText ("samples", tag, juce::Justification::centred, false);
            }
        }
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        int over = -1;
        for (int i = 0; i < static_cast<int> (items.size()); ++i)
            if (items[static_cast<std::size_t> (i)].entry >= 0 && items[static_cast<std::size_t> (i)].box.contains (e.getPosition()))
                over = i;
        int action = -1, answer = -1;
        if (over >= 0 && over == asking)
            answer = answerBox (over, true).contains (e.getPosition()) ? 1 : answerBox (over, false).contains (e.getPosition()) ? 0 : -1;
        else if (over >= 0 && entryOf (over).own)
            action = actionBox (over, true).contains (e.getPosition()) ? 1 : actionBox (over, false).contains (e.getPosition()) ? 0 : -1;
        if (over != hot || action != hotAction || answer != hotAnswer)
        {
            hot = over;
            hotAction = action;
            hotAnswer = answer;
            setMouseCursor (over >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        hot = hotAction = hotAnswer = -1;
        repaint();
    }
    void mouseDown (const juce::MouseEvent&) override { busyAtPress = renaming >= 0 || asking >= 0; }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || e.mouseWasDraggedSinceMouseDown())
            return;
        mouseMove (e);
        // A name being typed, a question being asked: this press ends it (the answer, if it is on one
        // of the two keys), and is not a row's press too.
        if (renaming >= 0)
        {
            finishRenaming (editor.getText());
            return;
        }
        if (asking >= 0)
        {
            answerDelete (hot == asking && hotAnswer == 1);
            return;
        }
        if (busyAtPress || hot < 0)
            return;
        if (hotAction == 1)
            askDelete (hot);
        else if (hotAction == 0)
            startRenaming (hot);
        else if (e.getNumberOfClicks() >= 2 && entryOf (hot).name == current)
        {
            // (pressed twice: its first press loaded it: the panel goes, nothing loaded again)
            if (onClose)
                onClose();
        }
        else
            load (hot, false);
    }
    juce::Rectangle<int> rowBox (int row) const
    {
        return row >= 0 && row < static_cast<int> (items.size()) ? items[static_cast<std::size_t> (row)].box : juce::Rectangle<int>();
    }
    juce::Rectangle<int> actionBox (int row, bool cross) const
    {
        const auto box = items[static_cast<std::size_t> (row)].box;
        return { box.getRight() - (cross ? 24 : 46), box.getY() + 3, 22, box.getHeight() - 6 };
    }
    juce::Rectangle<int> answerBox (int row, bool yes) const
    {
        const auto box = items[static_cast<std::size_t> (row)].box;
        return { box.getRight() - (yes ? 108 : 50), box.getY() + 4, yes ? 54 : 46, box.getHeight() - 8 };
    }

private:
    struct Item
    {
        int group = 0, entry = -1;  // (entry -1: the group's title)
        juce::Rectangle<int> box;
    };
    const PresetEntry& entryOf (int row) const
    {
        const auto& item = items[static_cast<std::size_t> (row)];
        return groups[static_cast<std::size_t> (item.group)].entries[static_cast<std::size_t> (item.entry)];
    }
    void stopRenaming()
    {
        renaming = -1;
        editor.setVisible (false);
        repaint();
    }
    void textEditorReturnKeyPressed (juce::TextEditor&) override { finishRenaming (editor.getText()); }
    void textEditorEscapeKeyPressed (juce::TextEditor&) override { stopRenaming(); }
    void textEditorFocusLost (juce::TextEditor&) override
    {
        if (renaming >= 0)
            finishRenaming (editor.getText());
    }
    std::vector<PresetGroup> groups;
    std::vector<Item> items;
    juce::String current;
    juce::TextEditor editor;
    int columns = 3, viewWidth = 800, hot = -1, hotAction = -1, hotAnswer = -1, asking = -1, renaming = -1;
    bool busyAtPress = false;
};

// (2026-11-30, docs/art/presets_v2.html) A key with a small drawing for a word: the top bar's New
// sound (a plus), the library (a stack of cards), the settings (a gear; with "gssText" no key under it).
class IconKey final : public juce::TextButton
{
public:
    enum class Icon
    {
        plus,
        library,
        gear
    };
    explicit IconKey (Icon what) : icon (what) {}
    void paintButton (juce::Graphics& g, bool hot, bool down) override
    {
        using namespace gssui;
        getLookAndFeel().drawButtonBackground (g, *this, {}, hot, down);
        const auto c = getLocalBounds().toFloat().getCentre().translated (0.0f, down ? 0.5f : 0.0f);
        const bool lit = static_cast<bool> (getProperties()["gssLit"]);
        g.setColour (hot || lit ? colours::text.get() : colours::dim.get());
        const juce::PathStrokeType stroke (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        juce::Path p;
        if (icon == Icon::plus)
        {
            p.startNewSubPath (c.x - 4.5f, c.y);
            p.lineTo (c.x + 4.5f, c.y);
            p.startNewSubPath (c.x, c.y - 4.5f);
            p.lineTo (c.x, c.y + 4.5f);
            g.strokePath (p, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else if (icon == Icon::library)
        {
            // (two cards, one behind the other)
            p.addRoundedRectangle (c.x - 5.0f, c.y - 2.5f, 7.5f, 8.0f, 1.3f);
            p.startNewSubPath (c.x - 2.5f, c.y - 5.0f);
            p.lineTo (c.x + 3.6f, c.y - 5.0f);
            p.quadraticTo (c.x + 5.0f, c.y - 5.0f, c.x + 5.0f, c.y - 3.6f);
            p.lineTo (c.x + 5.0f, c.y + 3.0f);
            g.strokePath (p, stroke);
        }
        else
        {
            g.drawEllipse (juce::Rectangle<float> (4.6f, 4.6f).withCentre (c), 1.2f);
            for (int k = 0; k < 8; ++k)
            {
                const float a = juce::MathConstants<float>::twoPi * static_cast<float> (k) / 8.0f;
                g.drawLine (c.x + std::cos (a) * 4.3f, c.y + std::sin (a) * 4.3f, c.x + std::cos (a) * 6.2f, c.y + std::sin (a) * 6.2f, 1.3f);
            }
        }
    }

private:
    Icon icon;
};

// (2026-11-30) The library's left column: where the presets come from and what kind they are, a
// word a line with how many beside it (a heading over a few: Artists); a line pressed chooses it,
// the one chosen cut in a little, lit.
class PresetNav final : public juce::Component
{
public:
    struct Item
    {
        juce::String key, label;
        int count = -1;
        bool heading = false, sub = false;
    };
    static constexpr int rowHeight = 26, headHeight = 26;
    std::function<void (bool types, const juce::String& key)> onPick;

    void set (std::vector<Item> sourceItems, const juce::String& sourceChosen, std::vector<Item> typeItems, const juce::String& typeChosen)
    {
        sources = std::move (sourceItems);
        types = std::move (typeItems);
        chosenSource = sourceChosen;
        chosenType = typeChosen;
        repaint();
    }
    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        const auto w = static_cast<float> (getWidth());
        for (const auto& r : rows())
        {
            const auto box = r.box.toFloat();
            if (r.title.isNotEmpty())
            {
                g.setFont (LookAndFeel::capsFont (type::least));
                g.setColour (colours::hint);
                g.drawText (r.title.toUpperCase(), box.withTrimmedLeft (8.0f), juce::Justification::centredLeft, false);
                continue;
            }
            const auto& item = *r.item;
            if (item.heading)
            {
                g.setFont (uiFont (type::note));
                g.setColour (colours::ash);
                g.drawText (item.label, box.withTrimmedLeft (8.0f), juce::Justification::centredLeft, true);
                continue;
            }
            const bool chosen = item.key == (r.types ? chosenType : chosenSource), isHot = r.index == hot;
            if (chosen)
                mat::well (g, box.reduced (0.0f, 1.0f), 7.0f);
            const float x = box.getX() + (item.sub ? 22.0f : 8.0f);
            g.setFont (uiFont (item.sub ? type::note : type::name));
            g.setColour (chosen || isHot ? colours::text.get() : item.count == 0 ? colours::ash.get() : colours::dim.get());
            g.drawText (item.label, juce::Rectangle<float> (x, box.getY(), w - x - 34.0f, box.getHeight()), juce::Justification::centredLeft, true);
            if (item.count >= 0)
            {
                g.setFont (uiFont (type::least));
                g.setColour (colours::ash);
                g.drawText (juce::String (item.count), juce::Rectangle<float> (w - 40.0f, box.getY(), 32.0f, box.getHeight()), juce::Justification::centredRight, false);
            }
        }
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        int over = -1;
        for (const auto& r : rows())
            if (r.item != nullptr && ! r.item->heading && r.box.contains (e.getPosition()))
                over = r.index;
        if (over != hot)
        {
            hot = over;
            setMouseCursor (over >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        hot = -1;
        repaint();
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
            return;
        for (const auto& r : rows())
            if (r.item != nullptr && ! r.item->heading && r.box.contains (e.getPosition()) && onPick)
            {
                onPick (r.types, r.item->key);
                return;
            }
    }
    // (tests) the lines' words, in order
    juce::StringArray labelsForTests() const
    {
        juce::StringArray out;
        for (const auto& r : rows())
            out.add (r.item != nullptr ? r.item->label : r.title);
        return out;
    }

private:
    struct Row
    {
        juce::String title;  // (the column's two headings)
        const Item* item = nullptr;
        bool types = false;
        int index = -1;
        juce::Rectangle<int> box;
    };
    std::vector<Row> rows() const
    {
        std::vector<Row> out;
        int y = 0, index = 0;
        const auto add = [&] (const juce::String& title, const std::vector<Item>& list, bool isTypes) {
            if (list.empty())
                return;
            out.push_back ({ title, nullptr, isTypes, -1, { 0, y, getWidth(), headHeight } });
            y += headHeight;
            for (const auto& item : list)
            {
                out.push_back ({ {}, &item, isTypes, index++, { 0, y, getWidth(), rowHeight } });
                y += rowHeight;
            }
            y += 12;
        };
        add ("Source", sources, false);
        add ("Type", types, true);
        return out;
    }
    std::vector<Item> sources, types;
    juce::String chosenSource, chosenType;
    int hot = -1;
};

// (2026-11-30, docs/art/presets_v2.html) The top bar's list: the slot's name pressed. A search, where
// from (Factory, Artists, Yours, how many each), the presets by kind; one pressed is loaded and the
// list goes. At its foot: Save... (the library, at its saving) and Open library. A tray of the
// material over the page (as a menu), not a window of its own.
class PresetDrop final : public juce::Component, private juce::TextEditor::Listener
{
public:
    static constexpr int width = 372, height = 430;
    std::function<void (int source)> onSource;  // (the content fills it again)
    std::function<void()> onSave, onLibrary, onClose;
    PresetList list;

    PresetDrop()
    {
        setWantsKeyboardFocus (true);
        search.setFont (gssui::uiFont (gssui::type::name));
        search.setTextToShowWhenEmpty ("Search", gssui::colours::ash);
        search.setIndents (9, 5);
        search.setComponentID ("presetDropSearch");
        search.setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        search.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        search.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        search.addListener (this);
        addAndMakeVisible (search);
        static const char* const names[3] { "Factory", "Artists", "Yours" };
        for (int i = 0; i < 3; ++i)
        {
            auto& b = sources[static_cast<std::size_t> (i)];
            b.setButtonText (names[i]);
            b.setComponentID (juce::String ("presetDrop") + names[i]);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (12);
            b.onClick = [this, i] {
                if (sources[static_cast<std::size_t> (i)].getToggleState() && i != chosen && onSource)
                    onSource (i);
            };
            addAndMakeVisible (b);
        }
        save.setComponentID ("presetDropSave");
        save.setTooltip ("The library, at its saving: a name, its kind, its notes");
        save.onClick = [this] {
            if (onSave)
                onSave();
        };
        addAndMakeVisible (save);
        library.getProperties().set ("gssText", true);
        library.setComponentID ("presetDropLibrary");
        library.onClick = [this] {
            if (onLibrary)
                onLibrary();
        };
        addAndMakeVisible (library);
        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (6);
        addAndMakeVisible (viewport);
        setSize (width, height);
    }
    // What it lists: each source's name and count, the one chosen, its presets by kind, the one in use.
    void setContent (const std::array<int, 3>& counts, int source, std::vector<PresetGroup> newGroups, const juce::String& inUse)
    {
        static const char* const names[3] { "Factory", "Artists", "Yours" };
        chosen = std::clamp (source, 0, 2);
        for (int i = 0; i < 3; ++i)
        {
            auto& b = sources[static_cast<std::size_t> (i)];
            b.setButtonText (juce::String (names[i]) + "  " + juce::String (counts[static_cast<std::size_t> (i)]));
            b.setToggleState (i == chosen, juce::dontSendNotification);
        }
        groups = std::move (newGroups);
        current = inUse;
        resized();
        fill();
        // (the one in use in sight)
        if (const int row = list.rowInUse(); row >= 0)
            viewport.setViewPosition (0, std::max (0, list.rowBox (row).getY() - viewport.getHeight() / 3));
    }
    int sourceShown() const noexcept { return chosen; }
    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        // A tray of the material: its shadow, its body lighter at the top, a line of light along its top edge.
        const auto b = getLocalBounds().toFloat().reduced (6.0f, 4.0f).withTrimmedBottom (6.0f);
        for (int i = 6; i >= 1; --i)
        {
            g.setColour (colours::shade.withAlpha ((theme().isLight ? 0.035f : 0.09f) * static_cast<float> (7 - i) / 6.0f));
            g.fillRoundedRectangle (b.translated (0.0f, static_cast<float> (i)).expanded (static_cast<float> (i) * 0.8f), 12.0f + static_cast<float> (i));
        }
        g.setGradientFill (juce::ColourGradient (colours::castMid, 0.0f, b.getY(), colours::castLo, 0.0f, b.getBottom(), false));
        g.fillRoundedRectangle (b, 12.0f);
        g.setColour (colours::sheen.withAlpha (theme().isLight ? 0.9f : 0.1f));
        g.fillRect (b.getX() + 10.0f, b.getY() + 0.5f, b.getWidth() - 20.0f, 1.0f);
        mat::well (g, search.getBounds().toFloat(), 8.0f);
        // (the foot: a hairline over it)
        g.setColour (colours::panelEdge);
        g.fillRect (b.getX(), static_cast<float> (save.getY() - 9), b.getWidth(), 1.0f);
        if (list.rowsShown() == 0)
        {
            g.setFont (uiFont (type::note));
            g.setColour (colours::hint);
            g.drawText (search.getText().trim().isNotEmpty() ? "Nothing by that name" : chosen == 2 ? "None kept yet: Save... keeps this one" : "None here yet",
                        viewport.getBounds().toFloat().withHeight (28.0f).withTrimmedLeft (10.0f), juce::Justification::centredLeft, true);
        }
    }
    void resized() override
    {
        const auto b = getLocalBounds().reduced (6, 4).withTrimmedBottom (6).reduced (10, 10);
        search.setBounds (b.getX(), b.getY(), b.getWidth(), 26);
        int x = b.getX();
        for (auto& s : sources)
        {
            const int w = juce::roundToInt (juce::GlyphArrangement::getStringWidth (gssui::uiFont (gssui::type::name), s.getButtonText())) + 14;
            s.setBounds (x, b.getY() + 32, w, 26);
            x += w + 6;
        }
        save.setBounds (b.getX(), b.getBottom() - 24, 64, 24);
        const int lw = juce::roundToInt (juce::GlyphArrangement::getStringWidth (gssui::uiFont (gssui::type::name), library.getButtonText())) + 12;
        library.setBounds (b.getRight() - lw, b.getBottom() - 24, lw, 24);
        viewport.setBounds (b.getX() - 2, b.getY() + 64, b.getWidth() + 4, save.getY() - 12 - (b.getY() + 64));
        list.setViewWidth (viewport.getWidth() - viewport.getScrollBarThickness() - 2);
    }
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey && onClose)
        {
            onClose();
            return true;
        }
        return false;
    }
    juce::String searched() const { return search.getText(); }
    void focusSearch() { search.grabKeyboardFocus(); }  // (typing finds at once; Esc closes)
    void searchFor (const juce::String& text)  // (tests: as typed)
    {
        search.setText (text, false);
        fill();
        repaint();
    }

private:
    void fill() { list.set (groups, current, search.getText(), 1, viewport.getHeight()); }
    void textEditorTextChanged (juce::TextEditor&) override
    {
        fill();
        repaint();
    }
    void textEditorEscapeKeyPressed (juce::TextEditor&) override
    {
        if (search.getText().isNotEmpty())
            searchFor ({});
        else if (onClose)
            onClose();
    }
    void textEditorReturnKeyPressed (juce::TextEditor&) override
    {
        // (the first one found, loaded)
        if (const int row = list.firstEntryRow(); row >= 0)
            list.load (row, true);
    }
    juce::TextEditor search;
    std::array<juce::TextButton, 3> sources;
    juce::TextButton save { "Save..." }, library { "Open library" };
    juce::Viewport viewport;
    std::vector<PresetGroup> groups;
    juce::String current;
    int chosen = 0;
};

// The library (2026-11-30, docs/art/presets_v2.html: the user, "这样好了许多"): in the page's own
// place, three columns. At the left where the presets come from and what kind (whole presets; the
// parts': what they are); in the middle the list (a style to show at its top, the folder, a file
// from elsewhere), a row pressed loaded (one after another can be heard), pressed twice loaded and
// the library gone; at the right, above, the one in use (its name, kind, style, notes), below,
// saving this one (a name, its kind and style, its notes, with its samples or not).
class PresetPanel final : public juce::Component, private juce::TextEditor::Listener
{
public:
    enum Tab { whole, space, fx, macros, numTabs };
    std::function<void (int tab)> onTab;
    std::function<void (const juce::String& name, bool withSamples)> onSave;
    // A name as its file would have it (empty: it cannot be one), and whether a file of the user's
    // by that name is there already: what is asked before it is replaced (2026-11-18, after the
    // review: "Pad #2" is written as "Pad 2", and must ask if there is one).
    std::function<juce::String (const juce::String& typed)> fileName;
    std::function<bool (const juce::String& legal)> isThere;
    std::function<void()> onDone, onShowFolder, onLoadFile, onClearMacros;
    // (2026-11-23, whole presets) The source or a filter changed: the list again. The kind, the
    // style or the notes changed: what this sound has (and a preset saved now keeps).
    std::function<void()> onBrowse;
    std::function<void (const juce::String& type, const juce::String& style, const juce::String& notes)> onInfo;
    PresetList list;
    PresetNav nav;

    explicit PresetPanel (bool isSimple) : simple (isSimple)
    {
        setOpaque (true);
        setWantsKeyboardFocus (true);
        static const char* const names[numTabs] { "Whole", "Space", "FX", "Macros" };
        for (int t = 0; t < numTabs; ++t)
        {
            auto& b = tabs[static_cast<std::size_t> (t)];
            b.setButtonText (names[t]);
            b.setComponentID (juce::String ("presetTab") + names[t]);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (11);
            b.onClick = [this, t] {
                if (tabs[static_cast<std::size_t> (t)].getToggleState() && t != tab && onTab)
                    onTab (t);
            };
            addAndMakeVisible (b);
        }
        const auto field = [this] (juce::TextEditor& e, const juce::String& empty, const char* id) {
            e.setFont (gssui::uiFont (gssui::type::name));
            e.setTextToShowWhenEmpty (empty, gssui::colours::ash);
            e.setIndents (9, 5);
            e.setComponentID (id);
            e.addListener (this);
            addAndMakeVisible (e);
        };
        field (search, "Search", "presetSearch");
        field (name, "Name it to keep it", "presetNameField");
        name.setInputRestrictions (60);
        const auto quiet = [this] (juce::TextButton& b, const char* id, const juce::String& tip, std::function<void()>& what) {
            b.getProperties().set ("gssText", true);
            b.setComponentID (id);
            b.setTooltip (tip);
            b.onClick = [&what] {
                if (what)
                    what();
            };
            addAndMakeVisible (b);
        };
        done.setComponentID ("presetDone");
        done.getProperties().set ("gssLit", true);  // (the library open: what is going on)
        done.onClick = [this] {
            if (onDone)
                onDone();
        };
        addAndMakeVisible (done);
        save.setComponentID ("presetSave");
        save.onClick = [this] { saveNow(); };
        addAndMakeVisible (save);
        cancel.getProperties().set ("gssText", true);
        cancel.onClick = [this] {
            replacing.clear();
            layoutSide();
        };
        addChildComponent (cancel);
        withSamples.setComponentID ("presetWithSamples");
        withSamples.setButtonText ("With its samples");
        withSamples.setToggleState (true, juce::dontSendNotification);
        withSamples.setTooltip ("The samples kept inside the preset's file (else its settings alone: it plays whatever sample is there)");
        withSamples.onClick = [this] { repaint(); };
        addAndMakeVisible (withSamples);
        quiet (showFolder, "presetFolder", "Where these presets are kept", onShowFolder);
        quiet (loadFile, "presetLoadFile", "A preset's file from anywhere else", onLoadFile);
        quiet (clearMacros, "presetClearMacros", "The macros as a new sound has them: no names, nothing held", onClearMacros);
        for (auto* e : { &search, &name })
        {
            e->setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
            e->setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
            e->setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        }
        // Where from and what kind: the left column (the two drop-downs kept, hidden, as what it
        // chooses); what style: a drop-down over the list. This sound's kind, style, notes: saving's.
        source.setComponentID ("presetSource");
        typeFilter.setComponentID ("presetTypeFilter");
        styleFilter.setComponentID ("presetStyleFilter");
        styleFilter.setTooltip ("Only the presets of this style");
        kind.setComponentID ("presetKind");
        kind.setTooltip ("This sound's kind, kept with it when it is saved");
        style.setComponentID ("presetStyle");
        style.setTooltip ("This sound's style, kept with it when it is saved");
        for (auto* c : { &source, &typeFilter, &styleFilter })
        {
            c->onChange = [this] {
                if (! quietly && onBrowse)
                    onBrowse();
            };
            addChildComponent (*c);
        }
        for (auto* c : { &kind, &style })
        {
            c->onChange = [this] { infoChanged(); };
            addChildComponent (*c);
        }
        notes.setComponentID ("presetNotes");
        notes.setMultiLine (true, true);
        notes.setReturnKeyStartsNewLine (true);
        notes.setScrollbarsShown (true);
        notes.setFont (gssui::uiFont (gssui::type::note));
        notes.setTextToShowWhenEmpty ("How to play it: the samples it wants, the macros to move", gssui::colours::ash);
        notes.setIndents (9, 6);
        notes.setInputRestrictions (800);
        notes.setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        notes.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        notes.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        notes.addListener (this);
        addChildComponent (notes);
        nav.setComponentID ("presetNav");
        nav.onPick = [this] (bool types, const juce::String& key) {
            if (types)
                pick (typeFilter, key, 1, juce::sendNotificationSync);
            else
                chooseSource (key);
        };
        addChildComponent (nav);
        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (6);
        addAndMakeVisible (viewport);
    }

    int tabShown() const noexcept { return tab; }
    // (2026-11-23) The drop-downs' choices: the kinds and the styles (once), the sources (each fill).
    void setChoices (const juce::StringArray& types, const juce::StringArray& styles)
    {
        const juce::ScopedValueSetter<bool> hush (quietly, true);
        for (auto* c : { &typeFilter, &styleFilter, &kind, &style })
            c->clear (juce::dontSendNotification);
        typeFilter.addItem ("Any type", 1);
        styleFilter.addItem ("Any style", 1);
        kind.addItem ("No type", 1);
        style.addItem ("No style", 1);
        typeFilter.addItemList (types, 2);
        styleFilter.addItemList (styles, 2);
        kind.addItemList (types, 2);
        style.addItemList (styles, 2);
        typeFilter.setSelectedId (1, juce::dontSendNotification);
        styleFilter.setSelectedId (1, juce::dontSendNotification);
        kind.setTextWhenNothingSelected ("Type");
        style.setTextWhenNothingSelected ("Style");
        typeNames = types;
    }
    void setSources (const std::vector<PresetSource>& sources, const juce::String& chosen)
    {
        const juce::ScopedValueSetter<bool> hush (quietly, true);
        source.clear (juce::dontSendNotification);
        sourceKeys.clear();
        sourcesShown = sources;
        for (const auto& s : sources)
        {
            if (s.heading.isNotEmpty())
                source.addSectionHeading (s.heading);
            sourceKeys.add (s.key);
            source.addItem (s.label, sourceKeys.size());
        }
        source.setSelectedId (sourceKeys.indexOf (chosen) + 1, juce::dontSendNotification);
    }
    // (2026-11-30) How many there are: each source's, and of the source chosen each kind's (the style
    // chosen, if one is); the left column says so.
    void setCounts (const std::map<juce::String, int>& perSource, const std::map<juce::String, int>& perType, int all)
    {
        sourceCount = perSource;
        typeCount = perType;
        allCount = all;
        updateNav();
    }
    juce::String sourceChosen() const { return sourceKeys[source.getSelectedId() - 1]; }
    juce::String typeChosen() const { return typeFilter.getSelectedId() > 1 ? typeFilter.getText() : juce::String(); }
    juce::String styleChosen() const { return styleFilter.getSelectedId() > 1 ? styleFilter.getText() : juce::String(); }
    // (tests: as the user picks them)
    void chooseSource (const juce::String& key) { source.setSelectedId (sourceKeys.indexOf (key) + 1, juce::sendNotificationSync); }
    void chooseFilters (const juce::String& type, const juce::String& styleWanted)
    {
        pick (typeFilter, type, 1, juce::sendNotificationSync);
        pick (styleFilter, styleWanted, 1, juce::sendNotificationSync);
    }
    void chooseInfo (const juce::String& type, const juce::String& styleWanted)
    {
        pick (kind, type, 1, juce::sendNotificationSync);
        pick (style, styleWanted, 1, juce::sendNotificationSync);
    }
    void typeNotes (const juce::String& text)  // (tests: as typed; the editor tells its listeners later, this at once)
    {
        notes.setText (text, false);
        infoChanged();
    }
    // Before another preset is loaded: the notes let go (what was typed is this sound's first),
    // so the new one's are shown, not kept out by the typing.
    void letGoOfNotes()
    {
        if (notes.hasKeyboardFocus (true))
        {
            infoChanged();
            grabKeyboardFocus();
        }
    }
    juce::String notesShown() const { return notes.getText(); }
    juce::String kindShown() const { return kind.getText(); }
    // This sound's kind, style and notes, as the panel shows them (the notes not while being typed).
    void setInfo (const juce::String& type, const juce::String& styleNow, const juce::String& notesNow)
    {
        const juce::ScopedValueSetter<bool> hush (quietly, true);
        // (a kind or style the lists lack, from a file made elsewhere: added, so it is kept)
        for (auto [c, text] : { std::pair<juce::ComboBox*, juce::String> { &kind, type }, { &style, styleNow } })
        {
            bool known = text.isEmpty();
            for (int i = 0; i < c->getNumItems() && ! known; ++i)
                known = c->getItemText (i) == text;
            if (! known)
                c->addItem (text, c->getNumItems() + 1);
        }
        pick (kind, type, 0, juce::dontSendNotification);
        pick (style, styleNow, 0, juce::dontSendNotification);
        if (! notes.hasKeyboardFocus (true) && notes.getText() != notesNow)
            notes.setText (notesNow, false);
        infoType = type;
        infoStyle = styleNow;
        infoNotes = notesNow;
        repaint();
    }
    juce::String searched() const { return search.getText(); }
    juce::String messageShown() const { return message; }
    juce::String saveKeySaid() const { return save.getButtonText(); }
    // What it shows: a tab's groups, the one in use, the name offered to save under.
    void setContent (int newTab, std::vector<PresetGroup> newGroups, const juce::String& inUse, const juce::String& nameOffered)
    {
        const bool otherTab = newTab != tab;
        tab = std::clamp (newTab, 0, numTabs - 1);
        tabs[static_cast<std::size_t> (tab)].setToggleState (true, juce::dontSendNotification);
        groups = std::move (newGroups);
        current = inUse;
        currentSamples = false;
        for (const auto& group : groups)
            for (const auto& entry : group.entries)
                if (entry.name == current)
                    currentSamples = entry.sample;
        if (otherTab)
        {
            search.setText ({}, false);
            replacing.clear();
        }
        if (otherTab || ! name.hasKeyboardFocus (true))
            name.setText (nameOffered, false);
        layoutLeft();
        layoutSide();
        updateNav();
        repaint();
    }
    void setMessage (const juce::String& text, bool isBad)
    {
        message = text;
        bad = isBad;
        repaint();
    }
    void setName (const juce::String& text)
    {
        name.setText (text, false);
        replacing.clear();
        layoutSide();
    }
    void focusName() { name.grabKeyboardFocus(); }  // (the top bar's Save...: straight to the name)
    void setWithSamples (bool on) { withSamples.setToggleState (on, juce::dontSendNotification); }
    void saveNow()
    {
        if (name.getText().trim().isEmpty())
        {
            setMessage ("Give it a name first", true);
            return;
        }
        const auto wanted = legalName();
        if (wanted.isEmpty())
        {
            setMessage ("That cannot be a file's name", true);
            return;
        }
        if (wanted != name.getText())
            name.setText (wanted, false);  // (as it will be written)
        if (taken (wanted) && ! replacing.equalsIgnoreCase (wanted))
        {
            replacing = wanted;  // (asked once more: the key says what it will replace)
            layoutSide();
            return;
        }
        replacing.clear();
        if (onSave)
            onSave (wanted, tab == whole && withSamples.getToggleState());
        layoutSide();
    }

    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        g.fillAll (colours::background);
        const float left = static_cast<float> (margin), right = static_cast<float> (getWidth() - margin), side = static_cast<float> (sideX());
        const auto capsW = [] (const juce::String& t) { return juce::GlyphArrangement::getStringWidth (LookAndFeel::capsFont (type::head, true), t); };
        // The head: PRESETS, its tabs, a hairline to the search.
        g.setFont (LookAndFeel::capsFont (type::head, true));
        g.setColour (colours::dim);
        g.drawText ("PRESETS", juce::Rectangle<float> (left, 4.0f, 200.0f, 20.0f), juce::Justification::centredLeft, false);
        {
            const float from = static_cast<float> (tabs[numTabs - 1].getRight() + 14), to = static_cast<float> (search.getX() - 14);
            if (to - from > 6.0f)
            {
                g.setColour (colours::panelEdge);
                g.fillRect (from, 14.0f, to - from, 1.0f);
            }
        }
        mat::well (g, search.getBounds().toFloat(), 9.0f);
        // The left column: the parts' tabs say what they keep (the whole presets': where from, what kind).
        static const char* const about[numTabs] { "", "Where every layer stands and how it moves; nothing else changes.",
                                                  "Every layer's effects and the room's objects; nothing else changes.",
                                                  "The eight macros: their names, what they hold, where they stand." };
        if (tab != whole)
        {
            g.setFont (uiFont (type::note));
            g.setColour (colours::hint);
            g.drawFittedText (about[tab], juce::Rectangle<int> (margin + 8, top + 8, navW() - 16, 80), juce::Justification::topLeft, 5, 1.0f);
        }
        // The middle: the list cut in.
        mat::well (g, viewport.getBounds().toFloat().expanded (4.0f), 12.0f);
        if (list.rowsShown() == 0)
        {
            const bool filtered = tab == whole && (typeFilter.getSelectedId() > 1 || styleFilter.getSelectedId() > 1);
            const bool yours = tab != whole || sourceChosen() == "yours";
            g.setFont (uiFont (type::note));
            g.setColour (colours::hint);
            g.drawText (search.getText().trim().isNotEmpty() ? "Nothing by that name"
                        : filtered                           ? "None of that kind here"
                        : yours                              ? "None kept yet: name this one at the right and save it"
                                                             : "None here yet",
                        juce::Rectangle<float> (static_cast<float> (viewport.getX() + 10), static_cast<float> (viewport.getY() + 6), static_cast<float> (viewport.getWidth() - 20), 20.0f),
                        juce::Justification::centredLeft, true);
        }
        // The right, above: the one in use.
        const auto card = juce::Rectangle<float> (side, static_cast<float> (top), right - side, static_cast<float> (cardBottom() - top));
        mat::well (g, card, 12.0f);
        {
            auto in = card.reduced (16.0f, 14.0f);
            g.setFont (uiFont (17.0f, true));
            g.setColour (current.isNotEmpty() ? colours::text.get() : colours::ash.get());
            g.drawText (current.isNotEmpty() ? current : juce::String ("Not saved yet"), in.removeFromTop (24.0f), juce::Justification::centredLeft, true);
            in.removeFromTop (6.0f);
            juce::StringArray chips;
            if (tab == whole)
            {
                if (infoType.isNotEmpty())
                    chips.add (infoType);
                if (infoStyle.isNotEmpty())
                    chips.add (infoStyle);
                if (currentSamples)
                    chips.add ("with samples");
            }
            else
                chips.add (tab == space ? "Space" : tab == fx ? "FX" : "Macros");
            float x = in.getX();
            const auto chipFont = uiFont (type::least);
            for (const auto& c : chips)
            {
                const float w = juce::GlyphArrangement::getStringWidth (chipFont, c) + 16.0f;
                const juce::Rectangle<float> chip (x, in.getY(), w, 18.0f);
                g.setColour (colours::sheen.withAlpha (theme().isLight ? 0.5f : 0.035f));
                g.fillRoundedRectangle (chip, 6.0f);
                g.setColour (colours::dust.withAlpha (0.2f));
                g.drawRoundedRectangle (chip.reduced (0.5f), 5.5f, 1.0f);
                g.setFont (chipFont);
                g.setColour (colours::dim);
                g.drawText (c, chip, juce::Justification::centred, false);
                x += w + 6.0f;
            }
            if (! chips.isEmpty())
                in.removeFromTop (28.0f);
            if (tab == whole)
            {
                g.setFont (uiFont (type::note));
                g.setColour (infoNotes.isNotEmpty() ? colours::dim.get() : colours::ash.get());
                g.drawFittedText (infoNotes.isNotEmpty() ? infoNotes : juce::String ("No notes."), in.toNearestInt(), juce::Justification::topLeft,
                                  std::max (1, static_cast<int> (in.getHeight() / 17.0f)), 1.0f);
            }
        }
        // The right, below: saving this one.
        static const char* const what[numTabs] { "SAVE THIS SOUND", "SAVE THIS SPACE", "SAVE THESE EFFECTS", "SAVE THESE MACROS" };
        {
            const float y = static_cast<float> (cardBottom() + 12);
            g.setFont (LookAndFeel::capsFont (type::least, true));
            g.setColour (colours::hint);
            g.drawText (what[tab], juce::Rectangle<float> (side, y, 300.0f, 18.0f), juce::Justification::centredLeft, false);
            const float w = capsW (what[tab]) * (type::least / type::head);
            g.setColour (colours::panelEdge);
            g.fillRect (side + w + 14.0f, y + 9.0f, right - side - w - 14.0f, 1.0f);
        }
        mat::well (g, name.getBounds().toFloat(), 9.0f);
        if (tab == whole)
            mat::well (g, notes.getBounds().toFloat(), 9.0f);
        if (message.isNotEmpty())
        {
            const float y = static_cast<float> (save.getBottom() + 6);
            float x = side;
            if (bad)
            {
                g.setColour (colours::text);
                g.drawEllipse (x + 0.5f, y + 6.5f, 6.0f, 6.0f, 1.3f);
                x += 13.0f;
            }
            g.setFont (uiFont (type::note));
            g.setColour (bad ? colours::text.get() : colours::dim.get());
            g.drawFittedText (message, juce::Rectangle<float> (x, y, right - x, 34.0f).toNearestInt(), juce::Justification::topLeft, 2, 1.0f);
        }
    }
    void resized() override
    {
        int x = margin + juce::roundToInt (juce::GlyphArrangement::getStringWidth (gssui::LookAndFeel::capsFont (gssui::type::head, true), "PRESETS")) + 20;
        for (auto& b : tabs)
        {
            const int w = juce::roundToInt (juce::GlyphArrangement::getStringWidth (gssui::uiFont (gssui::type::name), b.getButtonText())) + 12;
            b.setBounds (x, 2, w, 24);
            x += w + 8;
        }
        const int right = getWidth() - margin;
        done.setBounds (right - 60, 2, 60, 24);
        const int searchW = simple ? 150 : 220;
        search.setBounds (done.getX() - 12 - searchW, 1, searchW, 26);
        layoutLeft();
        layoutSide();
    }
    void mouseDown (const juce::MouseEvent&) override
    {
        // (a press on the panel itself: whatever was being asked or typed in the list is let go)
        if (list.isAsking())
            list.answerDelete (false);
        grabKeyboardFocus();
    }

private:
    static constexpr int margin = 24, top = 40, gap = 22;
    int navW() const noexcept { return simple ? 150 : 190; }
    int sideW() const noexcept { return simple ? 262 : 350; }
    int sideX() const noexcept { return getWidth() - margin - sideW(); }
    int cardBottom() const noexcept
    {
        // (the one in use: as much as saving leaves; the parts' keep less)
        const int saving = tab == whole ? (simple ? 214 : 252) : 120;
        return std::clamp (getHeight() - 6 - saving - 30, top + 80, top + (simple ? 140 : 200));
    }
    static void pick (juce::ComboBox& c, const juce::String& text, int otherwise, juce::NotificationType how)
    {
        int id = otherwise;
        for (int i = 0; i < c.getNumItems() && text.isNotEmpty(); ++i)
            if (c.getItemText (i) == text)
                id = c.getItemId (i);
        c.setSelectedId (id, how);
    }
    void updateNav()
    {
        // (whole presets: their sources, an Artists heading over the artists; All and each kind)
        std::vector<PresetNav::Item> s, t;
        for (const auto& src : sourcesShown)
        {
            const bool artist = src.key.startsWith ("artist:");
            if (src.heading.isNotEmpty() && src.heading != src.label)
                s.push_back ({ {}, src.heading, -1, true, false });
            const auto found = sourceCount.find (src.key);
            s.push_back ({ src.key, src.label, found != sourceCount.end() ? found->second : -1, false, artist });
        }
        t.push_back ({ "All", "All", allCount, false, false });
        for (const auto& type : typeNames)
        {
            const auto found = typeCount.find (type);
            t.push_back ({ type, type, found != typeCount.end() ? found->second : 0, false, false });
        }
        nav.set (std::move (s), sourceChosen(), std::move (t), typeChosen().isNotEmpty() ? typeChosen() : juce::String ("All"));
    }
    void layoutLeft()
    {
        const int x0 = margin + navW() + gap, x1 = sideX() - gap;
        nav.setVisible (tab == whole);
        nav.setBounds (margin, top - 6, navW(), getHeight() - top);
        // (over the list: the style to show at its left, the folder and a file from elsewhere at its right)
        styleFilter.setVisible (tab == whole);
        styleFilter.setBounds (x0, top, simple ? 120 : 140, 24);
        const auto quietW = [] (juce::TextButton& b) { return juce::roundToInt (juce::GlyphArrangement::getStringWidth (gssui::uiFont (gssui::type::name), b.getButtonText())) + 10; };
        loadFile.setVisible (true);
        loadFile.setBounds (x1 - quietW (loadFile), top + 2, quietW (loadFile), 20);
        showFolder.setBounds (loadFile.getX() - 10 - quietW (showFolder), top + 2, quietW (showFolder), 20);
        clearMacros.setVisible (tab == macros);
        clearMacros.setBounds (showFolder.getX() - 10 - quietW (clearMacros), top + 2, quietW (clearMacros), 20);
        viewport.setBounds (x0 + 4, top + 38, x1 - x0 - 8, getHeight() - (top + 38) - 10);
        list.setViewWidth (viewport.getWidth() - viewport.getScrollBarThickness() - 2);
        fill();
    }
    void infoChanged()
    {
        if (! quietly && onInfo)
            onInfo (kind.getSelectedId() > 1 ? kind.getText() : juce::String(), style.getSelectedId() > 1 ? style.getText() : juce::String(), notes.getText());
    }
    void fill() { list.set (groups, current, search.getText(), 1, viewport.getHeight()); }
    juce::String legalName() const
    {
        const auto typed = name.getText().trim();
        return fileName ? fileName (typed) : typed;
    }
    bool taken (const juce::String& legal) const
    {
        if (legal.isEmpty())
            return false;
        if (isThere)
            return isThere (legal);
        for (const auto& group : groups)
            for (const auto& entry : group.entries)
                if (entry.own && entry.name.equalsIgnoreCase (legal))
                    return true;
        return false;
    }
    void layoutSide()
    {
        const int side = sideX(), right = getWidth() - margin;
        int y = cardBottom() + 38;
        name.setBounds (side, y, right - side, 28);
        y += 36;
        withSamples.setVisible (tab == whole);
        kind.setVisible (tab == whole);
        style.setVisible (tab == whole);
        notes.setVisible (tab == whole);
        if (tab == whole)
        {
            const int w = (right - side - 8) / 2;
            kind.setBounds (side, y, w, 26);
            style.setBounds (kind.getRight() + 8, y, right - kind.getRight() - 8, 26);
            y += 34;
            const int high = std::clamp (getHeight() - y - (26 + 10 + 36) - 8, 40, simple ? 70 : 90);
            notes.setBounds (side, y, right - side, high);
            y += high + 10;
        }
        const auto wanted = legalName();
        const bool there = taken (wanted), asked = there && replacing.isNotEmpty() && replacing.equalsIgnoreCase (wanted);
        if (! asked)
            replacing.clear();
        const juce::String says = asked ? "Replace " + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9c")) + wanted + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9d"))
                                        : there ? juce::String ("Replace") : juce::String ("Save");
        save.setButtonText (says);
        const int saveW = std::min (right - side - 64, juce::roundToInt (juce::GlyphArrangement::getStringWidth (gssui::uiFont (gssui::type::name), says)) + 28);
        save.setBounds (right - saveW, y, saveW, 26);
        cancel.setVisible (asked);
        cancel.setBounds (save.getX() - 8 - 56, y + 3, 56, 20);
        withSamples.setBounds (side, y + 3, 132, 20);
        repaint();
    }
    void textEditorTextChanged (juce::TextEditor& e) override
    {
        if (&e == &notes)
            infoChanged();
        else if (&e == &search)
        {
            fill();
            repaint();
        }
        else
            layoutSide();
    }
    void textEditorReturnKeyPressed (juce::TextEditor& e) override
    {
        if (&e == &name)
            saveNow();
    }
    void textEditorEscapeKeyPressed (juce::TextEditor& e) override
    {
        if (&e == &search)
            search.setText ({}, true);
        else if (onDone)
            onDone();
    }

    const bool simple;
    int tab = whole;
    std::array<juce::TextButton, numTabs> tabs;
    juce::TextEditor search, name;
    juce::TextButton done { "Done" }, save { "Save" }, cancel { "Cancel" }, showFolder { "Show the folder" }, loadFile { "Load a file..." }, clearMacros { "Clear the macros" };
    juce::ToggleButton withSamples;
    juce::ComboBox source, typeFilter, styleFilter, kind, style;
    juce::TextEditor notes;
    juce::StringArray sourceKeys, typeNames;
    std::vector<PresetSource> sourcesShown;
    std::map<juce::String, int> sourceCount, typeCount;
    int allCount = 0;
    bool quietly = false;
    juce::Viewport viewport;
    std::vector<PresetGroup> groups;
    juce::String current, message, replacing, infoType, infoStyle, infoNotes;
    bool bad = false, currentSamples = false;
};

} // namespace gsseditor
