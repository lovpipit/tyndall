// GssAudioProcessorEditor::Content: the presets in the interface (2026-11-18, docs/art/presets_ui.html;
// the user: "the presets' interface designed, in the style of the rest"). The top bar's slot (the
// whole preset's name between two arrows; a small light once the sound has been changed), and the
// panel that takes the page's place while it is open: the four kinds of preset as tabs (Whole,
// Space, FX, Macros), the built-in ones and the user's files listed together; a row pressed is
// loaded (the panel stays: one after another can be heard), pressed twice it is loaded and the panel
// goes. Saved under a name typed there (one that is there already: asked once more), renamed where
// it stands, deleted into the system's bin; what goes wrong is said there too. No menu and no
// dialog of the system's but one: to load a file from elsewhere.

#include "plugin/EditorContent.h"

namespace
{
using Part = GssAudioProcessor::Part;
using Tab = PresetPanel::Tab;

Part partOf (int tab)
{
    return tab == Tab::space ? Part::space : tab == Tab::fx ? Part::fx : Part::macros;
}
// A name as a file can have it: what no file's name may hold left out, no dot or space at its end;
// empty if nothing is left or it is one of the system's own names (CON, NUL, COM1 ...).
juce::String legalName (const juce::String& typed)
{
    const auto legal = juce::File::createLegalFileName (typed).trim().trimCharactersAtEnd (". ");
    static const juce::StringArray reserved { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                                              "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
    return reserved.contains (legal.upToFirstOccurrenceOf (".", false, false).trim(), true) ? juce::String() : legal;
}
juce::String quoted (const juce::String& name)
{
    return juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9c")) + name + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9d"));
}
} // namespace

void GssAudioProcessorEditor::Content::buildPresets()
{
    presetSlot.setComponentID ("presetSlot");
    presetSlot.setTooltip ("The preset. Its name: the presets, a list to pick from. The arrows: the one before, the next");
    presetSlot.onToggle = [this] {
        if (presetsOpen())
            showPresets (-1);  // (the library open: it goes, the list comes)
        showDrop (! dropOpen());
    };
    presetSlot.onStep = [this] (int direction) { stepPreset (direction); };
    addAndMakeVisible (presetSlot);
    // (2026-11-30) New sound, the library, the settings
    newKey.setComponentID ("presetNew");
    newKey.setTooltip ("New sound: everything as a new instance has it but the tracks (their samples, clips, keys, the A / B mix) and the song's key");
    newKey.onClick = [this] { newSound(); };
    addAndMakeVisible (newKey);
    libraryKey.setComponentID ("presetLibrary");
    libraryKey.setTooltip ("The library: every preset, to load, save, rename, delete");
    libraryKey.onClick = [this] { showPresets (presetsOpen() ? -1 : static_cast<int> (Tab::whole)); };
    addAndMakeVisible (libraryKey);
    gearKey.setComponentID ("settingsKey");
    gearKey.getProperties().set ("gssText", true);
    gearKey.setTooltip ("Settings: low latency, quality, auto level; the project's samples, the analysis cache");
    gearKey.onClick = [this] { showSettings(); };
    addAndMakeVisible (gearKey);
    presetDrop = std::make_unique<PresetDrop>();
    presetDrop->setComponentID ("presetDrop");
    presetDrop->getProperties().set ("gssSoftware", true);
    addChildComponent (*presetDrop);
    presetDrop->onSource = [this] (int source) {
        dropSource = source;
        fillDrop();
    };
    presetDrop->onClose = [this] { showDrop (false); };
    presetDrop->onLibrary = [this] {
        showDrop (false);
        showPresets (Tab::whole);
    };
    presetDrop->onSave = [this] {
        showDrop (false);
        showPresets (Tab::whole);
        if (presetPanel != nullptr)
            presetPanel->focusName();
    };
    presetDrop->list.onLoad = [this] (const PresetEntry& entry, bool) {
        juce::String error;
        if (processor.loadPreset (entry.file, error))
            say ("Loaded " + entry.name, false);
        else
            say (error, true);
        showDrop (false);
        fillPresets();
    };
    presetPanel = std::make_unique<PresetPanel> (simple);
    presetPanel->setComponentID ("presetPanel");
    presetPanel->getProperties().set ("gssSoftware", true);  // (2026-11-30: over the page: its keys drawn with it)
    addChildComponent (*presetPanel);
    auto& panel = *presetPanel;
    panel.onTab = [this] (int tab) {
        presetTab = tab;
        say ({}, false);
        fillPresets();
    };
    panel.onDone = [this] { showPresets (-1); };
    panel.onSave = [this] (const juce::String& name, bool withSamples) { savePresetAs (name, withSamples); };
    panel.fileName = [] (const juce::String& typed) { return legalName (typed); };
    // (2026-11-19: with either extension, its kind's own or the one from before)
    panel.isThere = [this] (const juce::String& legal) {
        const auto file = presetFile (presetTab, legal);
        return file.existsAsFile()
               || file.withFileExtension (presetTab == Tab::whole ? GssAudioProcessor::oldPresetExtension : GssAudioProcessor::oldPartExtension).existsAsFile();
    };
    panel.list.onClose = [this] { showPresets (-1); };
    panel.onShowFolder = [this] {
        const auto folder = presetTab == Tab::whole ? presetSourceFolder (presetSourceNow()) : GssAudioProcessor::partFolder (partOf (presetTab));
        if (presetTab == Tab::whole && presetSourceNow() == "yours")
            GssAudioProcessor::artistsPresetFolder().createDirectory();  // (where an artist's folder goes: seen there)
        folder.createDirectory();
        folder.revealToUser();
    };
    panel.onLoadFile = [this] { openPreset(); };
    panel.onClearMacros = [this] {
        processor.clearMacros();
        processor.setPartPicked (Part::macros, {});
        say ("The macros cleared: no names, nothing held", false);
        fillPresets();
    };
    // (2026-11-23) Where from, what kind, what style; this sound's kind, style, notes.
    panel.setChoices (GssAudioProcessor::presetTypes(), GssAudioProcessor::presetStyles());
    panel.onBrowse = [this] {
        presetSource = presetPanel->sourceChosen();
        fillPresets();
    };
    panel.onInfo = [this] (const juce::String& type, const juce::String& style, const juce::String& notes) { processor.setPresetInfo ({ type, style, notes }); };
    panel.list.onLoad = [this] (const PresetEntry& entry, bool andClose) { loadPresetEntry (entry, andClose); };
    panel.list.onRename = [this] (const PresetEntry& entry, const juce::String& newName) {
        const auto legal = legalName (newName);
        const auto target = entry.file.getSiblingFile (legal + entry.file.getFileExtension());
        if (legal.isEmpty())
            say ("That cannot be a file's name", true);
        else if ((target.existsAsFile() || presetPanel->isThere (legal)) && ! legal.equalsIgnoreCase (entry.name))  // (either extension)
            say ("There is a " + quoted (legal) + " already", true);
        else if (! entry.file.moveFileTo (target))
            say ("Could not rename " + entry.file.getFileName(), true);
        else
        {
            if (presetTab == Tab::whole)
                processor.presetRenamed (entry.name, legal);
            else if (processor.partPicked (partOf (presetTab)) == entry.name)
                processor.setPartPicked (partOf (presetTab), legal);
            say ("Renamed to " + legal, false);
        }
        fillPresets();
    };
    panel.list.onDelete = [this] (const PresetEntry& entry) {
        samplesKnown.erase (entry.file.getFullPathName());
        if (GssAudioProcessor::discardPreset (entry.file))
            say (entry.name + " is in the system's bin", false);
        else
            say ("Could not delete " + entry.file.getFileName(), true);
        fillPresets();
    };
}

bool GssAudioProcessorEditor::Content::presetsOpen() const noexcept
{
    return presetPanel != nullptr && presetPanel->isVisible();
}

void GssAudioProcessorEditor::Content::showPresets (int tab)
{
    if (presetPanel == nullptr)
        return;
    const bool open = tab >= 0;
    if (open)
    {
        // (one thing at a time: no macro being linked, no source being routed, no tray)
        if (linking.macro >= 0)
            setLinking (-1);
        if (arming > 0)
            setArming (0);
        hideTray();
        presetTab = std::clamp (tab, 0, static_cast<int> (Tab::numTabs) - 1);
        presetNote.clear();
        presetPanel->setMessage ({}, false);
    }
    else
        presetNote.clear();  // (what the panel said was read there)
    presetPanel->setVisible (open);
    if (open)
        showDrop (false);
    libraryKey.getProperties().set ("gssLit", open);  // (2026-11-30: the library open, its key lit)
    libraryKey.repaint();
    layoutPresets();
    if (open)
    {
        fillPresets();
        presetPanel->toBehind (&overlay);
    }
    anchorTick = 0;  // (what the routes draw: none of it over the panel, all of it back when it goes)
    repaint();
}

void GssAudioProcessorEditor::Content::layoutPresets()
{
    if (presetPanel == nullptr)
        return;
    const int top = stripB.getBottom() + 8;
    presetPanel->setBounds (0, top, getWidth(), std::max (120, getHeight() - top - 2));
}

juce::File GssAudioProcessorEditor::Content::presetSourceFolder (const juce::String& key) const
{
    if (key == "factory")
        return GssAudioProcessor::factoryPresetFolder();
    if (key == "old")
        return GssAudioProcessor::legacyPresetFolder();
    if (key.startsWith ("artist:"))
        return GssAudioProcessor::artistsPresetFolder().getChildFile (key.fromFirstOccurrenceOf (":", false, false));
    return GssAudioProcessor::defaultPresetFolder();
}

std::vector<PresetSource> GssAudioProcessorEditor::Content::presetSources() const
{
    // The factory's, each artist's (their folders, by name), the user's; the old name's if it left any.
    std::vector<PresetSource> sources { { "factory", "Factory", {} } };
    auto artists = GssAudioProcessor::artistsPresetFolder().findChildFiles (juce::File::findDirectories, false);
    artists.sort();
    bool first = true;
    for (const auto& folder : artists)
        if (! GssAudioProcessor::presetFilesIn (folder).isEmpty())
        {
            sources.push_back ({ "artist:" + folder.getFileName(), folder.getFileName(), first ? juce::String ("Artists") : juce::String() });
            first = false;
        }
    sources.push_back ({ "yours", "Yours", artists.isEmpty() || first ? juce::String() : juce::String ("Yours") });
    const auto old = GssAudioProcessor::legacyPresetFolder();
    if (old != GssAudioProcessor::defaultPresetFolder() && ! old.findChildFiles (juce::File::findFiles, false, juce::String ("*") + GssAudioProcessor::oldPresetExtension).isEmpty())
        sources.push_back ({ "old", "From Granular Spectral Synth", {} });
    return sources;
}

juce::String GssAudioProcessorEditor::Content::presetSourceNow() const
{
    const auto sources = presetSources();
    for (const auto& s : sources)
        if (s.key == presetSource)
            return presetSource;
    return GssAudioProcessor::presetFilesIn (GssAudioProcessor::factoryPresetFolder()).isEmpty() ? juce::String ("yours") : juce::String ("factory");
}

GssAudioProcessor::PresetInfo GssAudioProcessorEditor::Content::infoOf (const juce::File& file) const
{
    const auto stamp = juce::String (file.getSize()) + " " + juce::String (file.getLastModificationTime().toMilliseconds());
    auto& known = infoKnown[file.getFullPathName()];
    if (known.first != stamp)
        known = { stamp, GssAudioProcessor::readPresetInfo (file) };
    return known.second;
}

juce::Array<juce::File> GssAudioProcessorEditor::Content::presetsListed() const
{
    const auto key = presetSourceNow();
    auto files = key == "old" ? presetSourceFolder (key).findChildFiles (juce::File::findFiles, false, juce::String ("*") + GssAudioProcessor::oldPresetExtension)
                              : GssAudioProcessor::presetFilesIn (presetSourceFolder (key));
    files.sort();
    const auto type = presetPanel != nullptr ? presetPanel->typeChosen() : juce::String();
    const auto style = presetPanel != nullptr ? presetPanel->styleChosen() : juce::String();
    juce::Array<juce::File> listed;
    for (const auto& file : files)
    {
        const auto info = type.isNotEmpty() || style.isNotEmpty() ? infoOf (file) : GssAudioProcessor::PresetInfo {};
        if ((type.isEmpty() || info.type == type) && (style.isEmpty() || info.style == style))
            listed.add (file);
    }
    return listed;
}

std::vector<PresetGroup> GssAudioProcessorEditor::Content::presetGroups (int tab) const
{
    std::vector<PresetGroup> groups;
    if (tab == Tab::whole)
    {
        // (2026-11-23) The source's, as filtered, by kind (in the kinds' order); those of no kind
        // last, under the source's name.
        const auto key = presetSourceNow();
        const bool own = key == "yours";
        juce::String title = own ? "Yours" : key == "factory" ? "Factory" : key == "old" ? "From Granular Spectral Synth" : key.fromFirstOccurrenceOf (":", false, false);
        const auto& types = GssAudioProcessor::presetTypes();
        groups.resize (static_cast<std::size_t> (types.size()) + 1);
        for (int i = 0; i < types.size(); ++i)
            groups[static_cast<std::size_t> (i)].title = types[i];
        groups.back().title = title;
        for (const auto& file : presetsListed())
        {
            const auto info = infoOf (file);
            const int at = types.indexOf (info.type);
            const auto meta = info.type.isNotEmpty() && info.style.isNotEmpty() ? info.type + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + info.style
                                                                                : info.type + info.style;
            groups[static_cast<std::size_t> (at >= 0 ? at : types.size())].entries.push_back ({ file.getFileNameWithoutExtension(), file, -1, own, carriesSamples (file), meta });
        }
        groups.erase (std::remove_if (groups.begin(), groups.end(), [] (const PresetGroup& g) { return g.entries.empty(); }), groups.end());
        return groups;
    }
    PresetGroup builtIn { "Built in", {} }, yours { "Yours", {} };
    if (tab == Tab::space)
        for (int i = 0; i < gss::numSpaceScenes; ++i)
            builtIn.entries.push_back ({ gss::spaceScene (i, gss::InstrumentSettings::maxLayers).name, {}, i, false, false });
    else if (tab == Tab::fx)
        for (int i = 0; i < gssui::SpaceControls::numSounds(); ++i)
            builtIn.entries.push_back ({ gssui::SpaceControls::soundName (i), {}, i, false, false });
    else
    {
        builtIn.entries.push_back ({ "Starter", {}, 0, false, false });
        builtIn.entries.push_back ({ "Layers in and out", {}, 1, false, false });  // (2026-11-25)
    }
    for (const auto& file : GssAudioProcessor::partFiles (partOf (tab)))
        yours.entries.push_back ({ file.getFileNameWithoutExtension(), file, -1, true, false });
    groups.push_back (std::move (builtIn));
    groups.push_back (std::move (yours));
    return groups;
}

juce::File GssAudioProcessorEditor::Content::presetFile (int tab, const juce::String& legal)
{
    return tab == Tab::whole ? GssAudioProcessor::defaultPresetFolder().getChildFile (legal + GssAudioProcessor::presetExtension)
                             : GssAudioProcessor::partFolder (partOf (tab)).getChildFile (legal + GssAudioProcessor::partExtension (partOf (tab)));
}

bool GssAudioProcessorEditor::Content::carriesSamples (const juce::File& file) const
{
    // (asked of the file once, and again only when it has changed: its size, when it was written)
    const auto stamp = juce::String (file.getSize()) + " " + juce::String (file.getLastModificationTime().toMilliseconds());
    auto& known = samplesKnown[file.getFullPathName()];
    if (known.first != stamp)
        known = { stamp, GssAudioProcessor::presetCarriesSamples (file) };
    return known.second;
}

void GssAudioProcessorEditor::Content::fillPresets()
{
    if (! presetsOpen())
        return;
    auto groups = presetGroups (presetTab);
    const auto current = presetTab == Tab::whole ? processor.presetNameNow() : processor.partPicked (partOf (presetTab));
    // (the name offered to save under: the one in use, if it is the user's own)
    juce::String offered;
    for (const auto& group : groups)
        for (const auto& entry : group.entries)
            if (entry.own && entry.name == current)
                offered = current;
    if (presetTab == Tab::whole)
    {
        const auto sources = presetSources();
        presetPanel->setSources (sources, presetSourceNow());
        const auto info = processor.presetInfoNow();
        presetPanel->setInfo (info.type, info.style, info.notes);
        // (2026-11-30) how many: each source's; of the one chosen, each kind's (the style chosen in)
        std::map<juce::String, int> perSource, perType;
        for (const auto& s : sources)
            perSource[s.key] = s.key == "old" ? presetSourceFolder (s.key).findChildFiles (juce::File::findFiles, false, juce::String ("*") + GssAudioProcessor::oldPresetExtension).size()
                                              : GssAudioProcessor::presetFilesIn (presetSourceFolder (s.key)).size();
        const auto key = presetSourceNow();
        const auto style = presetPanel->styleChosen();
        int all = 0;
        for (const auto& file : key == "old" ? presetSourceFolder (key).findChildFiles (juce::File::findFiles, false, juce::String ("*") + GssAudioProcessor::oldPresetExtension)
                                             : GssAudioProcessor::presetFilesIn (presetSourceFolder (key)))
        {
            const auto i = infoOf (file);
            if (style.isNotEmpty() && i.style != style)
                continue;
            ++all;
            ++perType[i.type];
        }
        presetPanel->setCounts (perSource, perType, all);
    }
    presetPanel->setContent (presetTab, std::move (groups), current, offered);
    presetsSeen = current + (processor.presetEdited() ? "*" : "");
}

void GssAudioProcessorEditor::Content::loadPresetEntry (const PresetEntry& entry, bool andClose)
{
    presetPanel->letGoOfNotes();
    juce::String error;
    bool ok = true;
    if (presetTab == Tab::whole)
        ok = processor.loadPreset (entry.file, error);
    else if (entry.builtIn < 0)
        ok = processor.loadPart (partOf (presetTab), entry.file, error);
    else
    {
        if (presetTab == Tab::space)
            controlsOf (false).applyScene (entry.builtIn);
        else if (presetTab == Tab::fx)
            controlsOf (true).applySoundToAll (entry.builtIn);
        else if (entry.builtIn == 1)
            processor.applyLayerMacros();
        else
            processor.applyStarterMacros (true);
        processor.setPartPicked (partOf (presetTab), entry.name);
    }
    say (ok ? "Loaded " + entry.name : error, ! ok);
    if (ok && andClose)
        showPresets (-1);
    else
        fillPresets();
}

void GssAudioProcessorEditor::Content::savePresetAs (const juce::String& name, bool withSamples)
{
    const auto legal = legalName (name);
    if (legal.isEmpty())
    {
        say ("That cannot be a file's name", true);
        return;
    }
    juce::String error;
    bool ok = false;
    if (presetTab == Tab::whole)
        ok = processor.savePreset (presetFile (presetTab, legal), withSamples, error);
    else
        ok = processor.savePart (partOf (presetTab), presetFile (presetTab, legal), error);
    if (ok)
        say ("Saved as " + legal, false);
    else
        say (error.substring (0, 1).toUpperCase() + error.substring (1), true);
    if (ok && presetTab == Tab::whole)
        presetSource = "yours";  // (where it now is: seen there)
    fillPresets();
    if (ok)
        presetPanel->setName (legal);
}

void GssAudioProcessorEditor::Content::say (const juce::String& text, bool bad)
{
    // (in the panel while it is open; else in the slot, for a few seconds)
    presetNote = text;
    presetNoteBad = bad;
    presetNoteUntil = juce::Time::getMillisecondCounterHiRes() * 0.001 + (bad ? 7.0 : 3.0);
    if (presetPanel != nullptr)
        presetPanel->setMessage (text, bad);
}

void GssAudioProcessorEditor::Content::refreshPresets()
{
    if (presetPanel == nullptr)
        return;
    if (presetNote.isNotEmpty() && juce::Time::getMillisecondCounterHiRes() * 0.001 > presetNoteUntil)
        presetNote.clear();
    const auto name = processor.presetNameNow();
    const bool edited = processor.presetEdited() && name.isNotEmpty();
    presetSlot.show (name, edited, presetsOpen() || dropOpen(), presetsOpen() || dropOpen() ? juce::String() : presetNote, presetNoteBad);
    {
        // (2026-11-23) its notes, the mouse resting on it
        const auto notes = processor.presetInfoNow().notes;
        const auto tip = notes.isNotEmpty() && name.isNotEmpty() ? name + "\n" + notes
                                                                 : juce::String ("The preset. Its name: the presets, to load, save, rename. The arrows: the one before, the next");
        if (presetSlot.getTooltip() != tip)
            presetSlot.setTooltip (tip);
    }
    // (the panel: the one in use lit, as it changes under it: the slot's arrows, the simple mode's pickers)
    if (presetsOpen())
    {
        const auto current = (presetTab == Tab::whole ? name : processor.partPicked (partOf (presetTab))) + (processor.presetEdited() ? "*" : "");
        if (current != presetsSeen)
            fillPresets();
    }
    if (simple)
        for (int i = 0; i < 3; ++i)
        {
            auto& label = pickers[static_cast<std::size_t> (i)].name;
            // (none picked, or a whole preset loaded since: a dash)
            const auto picked = processor.partPicked (i == 0 ? Part::space : i == 1 ? Part::fx : Part::macros);
            const auto says = picked.isNotEmpty() ? picked : juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x94"));
            if (label.getText() != says)
                label.setText (says, juce::dontSendNotification);
        }
}

void GssAudioProcessorEditor::Content::openPreset()
{
    // (2026-11-19) The panel's tab's kind: its folder, its extensions (and the old ones).
    const int tab = presetTab;
    const bool whole = tab == Tab::whole;
    if (presetPanel != nullptr)
        presetPanel->letGoOfNotes();
    const auto part = whole ? Part::space : partOf (tab);
    const auto folder = whole ? GssAudioProcessor::defaultPresetFolder() : GssAudioProcessor::partFolder (part);
    folder.createDirectory();  // (opened there, even before the first is saved)
    chooser = std::make_unique<juce::FileChooser> (whole ? "Load a preset" : "Load a part's preset", folder,
                                                   whole ? GssAudioProcessor::presetPattern() : GssAudioProcessor::partPattern (part));
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, whole, part] (const juce::FileChooser& fc) {
                              juce::String error;
                              if (! fc.getResult().existsAsFile())
                                  return;
                              if (whole ? processor.loadPreset (fc.getResult(), error) : processor.loadPart (part, fc.getResult(), error))
                                  say ("Loaded " + fc.getResult().getFileNameWithoutExtension(), false);
                              else
                                  report (error);
                              fillPresets();
                          });
}

// (2026-11-30, docs/art/presets_v2.html) The top bar's list: the slot's name pressed.
void GssAudioProcessorEditor::Content::showDrop (bool open)
{
    if (presetDrop == nullptr)
        return;
    if (open)
    {
        if (linking.macro >= 0)
            setLinking (-1);
        if (arming > 0)
            setArming (0);
        hideTray();
        // (first: where the one in use is from, else the factory's if there are any)
        const auto files = dropFiles();
        dropSource = files[0].isEmpty() ? 2 : 0;
        for (int s = 0; s < 3; ++s)
            for (const auto& f : files[static_cast<std::size_t> (s)])
                if (f.getFileNameWithoutExtension() == processor.presetNameNow())
                    dropSource = s;
    }
    presetDrop->setVisible (open);
    if (open)
    {
        const auto slot = presetSlot.getBounds();
        presetDrop->setBounds (std::max (4, slot.getX() - 6), slot.getBottom() + 2, PresetDrop::width, std::min (PresetDrop::height, getHeight() - slot.getBottom() - 8));
        presetDrop->searchFor ({});  // (what was searched last time: not kept)
        fillDrop();
        presetDrop->toFront (true);
        presetDrop->focusSearch();
    }
    else if (presetDrop->hasKeyboardFocus (true))
        grabKeyboardFocus();  // (the keys the page's again)
    presetSlot.show (processor.presetNameNow(), processor.presetEdited() && processor.presetNameNow().isNotEmpty(), open || presetsOpen(), {}, false);
}

std::array<juce::Array<juce::File>, 3> GssAudioProcessorEditor::Content::dropFiles() const
{
    // Factory; every artist's; the user's (and the old name's, if it left any)
    std::array<juce::Array<juce::File>, 3> out;
    out[0] = GssAudioProcessor::presetFilesIn (GssAudioProcessor::factoryPresetFolder());
    for (const auto& s : presetSources())
        if (s.key.startsWith ("artist:"))
            out[1].addArray (GssAudioProcessor::presetFilesIn (presetSourceFolder (s.key)));
    out[2] = GssAudioProcessor::presetFilesIn (GssAudioProcessor::defaultPresetFolder());
    const auto old = GssAudioProcessor::legacyPresetFolder();
    if (old != GssAudioProcessor::defaultPresetFolder())
        out[2].addArray (old.findChildFiles (juce::File::findFiles, false, juce::String ("*") + GssAudioProcessor::oldPresetExtension));
    for (auto& files : out)
        files.sort();
    return out;
}

std::vector<PresetGroup> GssAudioProcessorEditor::Content::dropGroups (int source) const
{
    // (as the library's: by kind, in the kinds' order, those of no kind last; an artist's: their
    // name beside it)
    const auto files = dropFiles()[static_cast<std::size_t> (std::clamp (source, 0, 2))];
    const auto& types = GssAudioProcessor::presetTypes();
    std::vector<PresetGroup> groups (static_cast<std::size_t> (types.size()) + 1);
    for (int i = 0; i < types.size(); ++i)
        groups[static_cast<std::size_t> (i)].title = types[i];
    groups.back().title = source == 0 ? "Factory" : source == 1 ? "Artists" : "Yours";
    for (const auto& file : files)
    {
        const auto info = infoOf (file);
        const int at = types.indexOf (info.type);
        const auto meta = source == 1 ? file.getParentDirectory().getFileName() : info.style;
        groups[static_cast<std::size_t> (at >= 0 ? at : types.size())].entries.push_back ({ file.getFileNameWithoutExtension(), file, -1, false, carriesSamples (file), meta });
    }
    groups.erase (std::remove_if (groups.begin(), groups.end(), [] (const PresetGroup& g) { return g.entries.empty(); }), groups.end());
    return groups;
}

void GssAudioProcessorEditor::Content::fillDrop()
{
    if (! dropOpen())
        return;
    const auto files = dropFiles();
    presetDrop->setContent ({ files[0].size(), files[1].size(), files[2].size() }, dropSource, dropGroups (dropSource), processor.presetNameNow());
}

void GssAudioProcessorEditor::Content::newSound()
{
    if (presetPanel != nullptr)
        presetPanel->letGoOfNotes();
    processor.newSound();
    say ("A new sound: everything as new but the tracks", false);
    fillPresets();
}

void GssAudioProcessorEditor::Content::showSettings()
{
    // (2026-11-30) What belongs to the project, not to a preset: the samples kept in it, the analyses kept on disk.
    // (2026-11-30, with VOICE taken apart: low latency, quality and auto level here too)
    auto& state = processor.getState();
    const auto on = [&state] (const char* id) { return state.getRawParameterValue (id)->load() > 0.5f; };
    const int quality = juce::roundToInt (state.getRawParameterValue ("quality")->load());
    juce::PopupMenu menu;
    menu.addSectionHeader ("Sound");
    menu.addItem (10, "Low latency (64 samples)", true, on ("lowLatency"));
    juce::PopupMenu q;
    static const char* const qualities[] { "Eco: lighter", "Standard", "High: smoother" };
    for (int i = 0; i < 3; ++i)
        q.addItem (20 + i, qualities[i], true, quality == i);
    menu.addSubMenu ("Quality", q);
    menu.addItem (11, "Auto level (samples to about -18 dBFS)", true, on ("loudnessAlign"));
    menu.addSectionHeader ("Project");
    menu.addItem (1, "Keep the samples in the project", true, processor.getEmbedSample());
    menu.addItem (2, "Clear the analysis cache");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&gearKey), [safe = juce::Component::SafePointer<Content> (this)] (int chosen) {
        // (the editor closed while the menu was open: it is called with 0, nothing to do)
        if (chosen == 0 || safe == nullptr)
            return;
        auto* self = safe.getComponent();
        auto& processor = self->processor;
        auto& st = processor.getState();
        const auto flip = [&st] (const char* id) {
            if (auto* p = st.getParameter (id))
                gssui::setOnce (*dynamic_cast<juce::RangedAudioParameter*> (p), p->getValue() > 0.5f ? 0.0f : 1.0f);
        };
        if (chosen == 1)
            processor.setEmbedSample (! processor.getEmbedSample());
        else if (chosen == 2)
        {
            processor.clearAnalysisCache();
            self->say ("The analysis cache cleared", false);
        }
        else if (chosen == 10)
            flip ("lowLatency");
        else if (chosen == 11)
            flip ("loudnessAlign");
        else if (chosen >= 20 && chosen < 23)
            if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (st.getParameter ("quality")))
                gssui::setOnce (*p, static_cast<float> (chosen - 20));
    });
}
