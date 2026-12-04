#pragma once

// The controls under the room on SPACE and FX (2026-11-09; docs/art/space_ui.html, second version,
// approved by the user). Each page opens on ALL LAYERS: the master over every layer's own (SPACE:
// the room's width, depth and spread, the motion's amount, the stagger, each layer's motion at a
// glance; FX: which effect is on in which layer, a bead each, each effect's master amount, the
// room's objects). A layer (or an object) chosen on the strip, or its light clicked in the room,
// shows only its own controls; its light in the room in full, the others dimmer. Classic: the
// whole sound's one cloud instead of the layers. Presets for the motion (every layer's place and
// motion), the sound (the effects of every layer, or the one chosen) and the room (its objects):
// a key each beside the title (2026-11-10), which opens them in place of the page's controls, a
// card each with its picture; chosen there, closed by the key again or by choosing on the strip.
// Solo and mute on the strip (and Alt-click in the room). Drawn in software (SpaceWidgets).

#include "plugin/PluginProcessor.h"
#include "plugin/SpaceView.h"
#include "plugin/SpaceWidgets.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>
#include <vector>

namespace gssui
{
// What the two pages show: one selection for both (the FX page's objects are not SPACE's: back to
// ALL there; SPACE's attacks are not FX's).
struct SpaceSelection
{
    enum class Kind
    {
        all,
        layer,
        whole,    // Classic's one cloud
        attacks,  // SPACE only
        well,     // FX only, the room's objects
        fog,
        strings,
        glass
    };
    Kind kind = Kind::all;
    int layer = 0;         // (Kind::layer)
    int pane = 0;          // the pane of glass in focus (Kind::glass)
    bool scopeAll = true;  // the sound presets: every layer, else the one chosen
    // The factory presets open in place of a page's controls (its key beside the title).
    enum class Browse
    {
        none,
        scenes,  // SPACE: every layer's place and motion
        sounds,  // FX: the effects
        rooms    // FX: the room's objects
    };
    Browse browse = Browse::none;
    int version = 0;       // (changed: the pages show it again)
    // The presets last chosen, lit while what they set is as they set it.
    int scene = -1, sound = -1, room = -1;
    std::vector<std::pair<juce::RangedAudioParameter*, float>> sceneMark, soundMark, roomMark;
    // The column's sub-sections (2026-11-14): of each view ("S:all", "F:layer", ...) the ones
    // open, the one opened longest ago first; a view not seen yet opens the ones it wants.
    std::map<juce::String, juce::StringArray> open;
    juce::StringArray seen;
};

class SpaceControls final : public juce::Component
{
public:
    // Beside the room (2026-11-14, docs/art/spacefx_side.html): a column 576 wide and 606 high.
    // The rail of chips (two rows), the title row, then the view's sub-sections, each under
    // its heading: a click on a heading folds or opens it, and opening one that leaves the
    // others no room folds the one opened longest ago.
    static constexpr int width = 576, height = 606;
    SpaceControls (GssAudioProcessor& processor, SpaceView& room, SpaceSelection& selection, bool fxPage);
    ~SpaceControls() override;

    // The owner's tick (its refresh): the sample's layers (0: none), Classic, Classic's bands.
    void update (int layers, bool classic, int bands);
    void resized() override;

    // Selecting (as the strip does), from the room (its SpaceView numbers), the room's for it.
    void select (SpaceSelection::Kind kind, int layer = 0);
    void selectFromRoom (int which);
    int roomThing() const noexcept;
    // The room's object the controls are on now (the mouse on its chip; on FX the one chosen).
    int hotObject() const noexcept;
    bool fxPage() const noexcept { return fx; }

    // The presets, as their keys apply them (each a set of changes, one gesture each, begun and
    // ended together).
    void applyScene (int index);
    void applySound (int index);
    void applyRoom (int index);
    static int numSounds() noexcept;
    static juce::String soundName (int index);
    void applySoundToAll (int index);  // (every layer's effects, whatever is chosen)
    static int numRooms() noexcept;
    // An effect or an object switched on (its amount where a switch alone is heard: its default
    // when 0) or off.
    void setEffect (const juce::String& cloud, int effect, bool on);
    void setObject (int object, bool on);  // (SpaceView's numbers: the well, the strings, a pane, the fog)

    // Tests: what the header says; a chip's area (content px); a control's centre by its name
    // ("" none); the page's controls by name.
    juce::String headerSaid() const;
    juce::Rectangle<int> chipArea (SpaceSelection::Kind kind, int layer = 0) const;
    juce::StringArray controlNames() const;
    juce::Point<int> controlAt (const juce::String& name) const;
    juce::Component* controlForTests (const juce::String& name) const;
    const SpaceSelection& selection() const noexcept { return sel; }
    // The linking of macros (the editor's; null: none): its controls tell it when they are turned,
    // and those a macro holds are not turned by hand.
    MacroLinking* linking = nullptr;
    // The Saved key (the page's presets kept as files): the editor shows its menu under the key.
    std::function<void (bool fxPage, juce::Component& key)> onSavedMenu;
    // The view's sub-sections open now (their ids, the one opened longest ago first), and how
    // high their headings and the open ones stand together.
    juce::StringArray openSections() const;
    float sectionsHeight() const;
    // Tests: what the view writes itself now (its notes, names and states; the open sub-sections' too).
    std::vector<Words> wordsForTests() const;
    // The strip; a layer's chip's M (part 1) or S (part 2), in the strip's numbers.
    juce::Component* stripForTests() const;
    juce::Rectangle<float> chipPartForTests (int layer, int part) const;

private:
    class Strip;
    class Panel;
    struct Chip;

    void rebuild();
    void buildHeader();
    void buildSpaceAll();
    void buildSpaceCloud (bool whole);
    void buildAttacks();
    void buildSceneBrowser();
    void buildFxAll();
    void buildFxCloud (bool whole);
    void buildObject (SpaceSelection::Kind kind);
    void buildGlass();
    void buildSoundBrowser();
    void buildRoomBrowser();
    // The presets this page shows now in place of its controls (none: its controls).
    SpaceSelection::Browse browsing() const;
    void takes (Panel& P, float x, float y, float w, const juce::String& label, int object, std::function<juce::String()> more = {});
    // A sub-section of the view being built: its panel (the controls go into it, in its own
    // numbers; `from`: the part of them it shows, as high as it stands open), under a heading
    // with its name, a word about it, and folded what it is set to.
    Panel& group (const juce::String& id, const juce::String& label, const juce::String& note, juce::Rectangle<float> from,
                  std::function<juce::String()> summary = {}, bool openAtFirst = true);
    void layoutGroups();  // (after the view's builder: the headings and the open ones down the column)
    void toggleGroup (const juce::String& id);
    juce::String viewKey() const;
    float groupsHeight (const juce::StringArray& openIds) const;

    // Parameters.
    juce::RangedAudioParameter* param (const juce::String& id) const;
    float raw (const juce::String& id) const;
    void put (const juce::String& id, float real);
    Value val (const juce::String& id, std::function<juce::String (float)> words = {}) const;
    void putAll (const std::vector<std::pair<juce::String, float>>& changes);
    // The selected cloud's parameters' prefix ("layer3", "whole").
    juce::String cloudId() const;
    juce::Colour cloudColour (int layer) const;
    juce::Colour selectedColour() const;
    juce::Colour objectColour (SpaceSelection::Kind kind) const;
    juce::Colour chipColour (const Chip& c) const;
    bool silent (int layer) const;
    bool anySolo() const;
    bool effectOn (const juce::String& cloud, int effect) const;
    float effectAmount (const juce::String& cloud, int effect) const;  // 0..1 (the bead's light)
    int effectsOn (const juce::String& cloud) const;
    juce::String effectsSaid (const juce::String& cloud) const;
    bool objectOn (SpaceSelection::Kind kind) const;
    juce::String chipSub (const Chip& c) const;
    int layersShown() const noexcept;
    std::vector<juce::Colour> layerColours() const;
    void copyToAll();
    void markScene(), markSound(), markRoom();
    void checkMarks();

    GssAudioProcessor& processor;
    SpaceView& room;
    SpaceSelection& sel;
    const bool fx;
    int layers = 0, bands = 1;
    bool classic = false;
    int builtVersion = -1, builtLayers = -1;
    bool builtClassic = false;
    std::vector<int> builtGlass;  // (the glass panes' kinds when built: their controls follow them)
    std::vector<int> glassKinds() const;
    double copiedUntil = 0.0;
    std::unique_ptr<Panel> panel;
    std::unique_ptr<Strip> strip;
    double lastAnimation = 0.0, lastStates = 0.0;
};

} // namespace gssui
