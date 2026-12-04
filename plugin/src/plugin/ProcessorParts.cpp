// GssAudioProcessor: the presets of a part (2026-11-14, docs/UI_PLAN.md decisions 10 and 11). Beside the
// whole presets (everything, with the sample or without) a part of the sound can be kept alone, without
// the sample, as a file of the user's own: SPACE (every cloud's place and motion), FX (every layer's
// effects and the room's objects), the macros (their names, what they hold, where they stand).
// Loading one changes its part and nothing else. A file names its parameters by their ids and gives
// their values in their own units; one it does not name goes to its default, one it names that is no
// longer there is passed over: files stay readable as parameters come and go.

#include "plugin/PluginProcessor.h"

namespace
{
const juce::Identifier partType ("TYNDALL_PART"), kindProp ("kind"), versionProp ("version"), paramType ("PARAM"), idProp ("id"), valueProp ("value");

const char* kindName (GssAudioProcessor::Part part)
{
    return part == GssAudioProcessor::Part::space ? "space" : part == GssAudioProcessor::Part::fx ? "fx" : "macros";
}

// "layer12Pan" / "wholePan" / "attackPan": what follows the cloud's name (empty: not a cloud's).
juce::String cloudSuffix (const juce::String& id)
{
    if (id.startsWith ("layer"))
    {
        int at = 5;
        while (at < id.length() && juce::CharacterFunctions::isDigit (id[at]))
            ++at;
        return at > 5 ? id.substring (at) : juce::String();
    }
    if (id.startsWith ("whole"))
        return id.substring (5);
    if (id.startsWith ("attack") && id.length() > 6 && juce::CharacterFunctions::isUpperCase (id[6]))
        return id.substring (6);
    return {};
}
} // namespace

bool GssAudioProcessor::inPart (Part part, const juce::String& id)
{
    static const juce::StringArray placing { "Pan", "Distance", "Spread", "Motion", "Flow", "MotionAmount", "Clock", "Doppler", "OwnPlace" };
    static const juce::StringArray effects { "Stretch", "StretchMode", "StretchOn", "Strip", "StripAmount", "StripOn", "Excite", "ExciteMode", "ExciteOn", "Disperse", "DisperseOrder", "DisperseOn",
                                             "Prism", "PrismWidth", "PrismAmount", "PrismOn", "Ratchet", "RatchetOn", "Crush", "CrushOn", "CrushMode", "Zip", "ZipOn", "ZipMode",
                                             "Jump", "JumpOn" };
    if (part == Part::macros)
        return id.startsWith ("macro") && id.length() == 6 && juce::CharacterFunctions::isDigit (id[5]);
    const bool object = id.startsWith ("well") || id.startsWith ("fog") || id.startsWith ("strings") || id.startsWith ("glass") || id.startsWith ("glitch")
                        || (id.startsWith ("fx") && id.endsWith ("Master"));
    if (part == Part::fx)
        return object || effects.contains (cloudSuffix (id));
    return ! object && (placing.contains (cloudSuffix (id)) || id == "spaceWidth" || id == "spaceDepth" || id == "spaceSpread" || id == "motionMaster" || id == "motionStagger");
}

juce::File GssAudioProcessor::partFolder (Part part)
{
    return presetRoot().getChildFile (part == Part::space ? "Space" : part == Part::fx ? "FX" : "Macros");
}

const char* GssAudioProcessor::partExtension (Part part) noexcept
{
    return part == Part::space ? ".tynspace" : part == Part::fx ? ".tynfx" : ".tynmacro";
}

juce::String GssAudioProcessor::partPattern (Part part)
{
    return juce::String ("*") + partExtension (part) + ";*" + oldPartExtension;
}

juce::Array<juce::File> GssAudioProcessor::partFiles (Part part)
{
    // (its own extension and the one from before; one file a name, its own extension's first)
    juce::Array<juce::File> found;
    const auto folder = partFolder (part);
    for (const char* e : { partExtension (part), oldPartExtension })
        for (const auto& file : folder.findChildFiles (juce::File::findFiles, false, juce::String ("*") + e))
        {
            bool have = false;
            for (int i = 0; i < found.size() && ! have; ++i)
                have = found[i].getFileNameWithoutExtension().equalsIgnoreCase (file.getFileNameWithoutExtension());
            if (! have)
                found.add (file);
        }
    found.sort();
    return found;
}

bool GssAudioProcessor::savePart (Part part, const juce::File& file, juce::String& error)
{
    juce::ValueTree tree (partType);
    tree.setProperty (kindProp, kindName (part), nullptr);
    tree.setProperty (versionProp, 1, nullptr);
    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter); ranged != nullptr && inPart (part, ranged->getParameterID()))
            tree.appendChild (juce::ValueTree (paramType, { { idProp, ranged->getParameterID() }, { valueProp, ranged->convertFrom0to1 (ranged->getValue()) } }), nullptr);
    if (part == Part::macros)
    {
        const juce::ScopedLock lock (macroLinksLock);
        tree.appendChild (macroLinks.toTree(), nullptr);
    }
    const auto xml = tree.createXml();
    file.getParentDirectory().createDirectory();
    if (xml == nullptr || ! xml->writeTo (file))
    {
        error = "could not write " + file.getFullPathName();
        return false;
    }
    if (part == Part::macros)
        macrosAreHome();  // (what is here is that preset now)
    setPartPicked (part, file.getFileNameWithoutExtension());
    return true;
}

bool GssAudioProcessor::loadPart (Part part, const juce::File& file, juce::String& error)
{
    const auto xml = juce::XmlDocument::parse (file);
    const auto tree = xml != nullptr ? juce::ValueTree::fromXml (*xml) : juce::ValueTree();
    if (! tree.hasType (partType) || tree.getProperty (kindProp).toString() != kindName (part))
    {
        error = file.getFileName() + " is not a " + juce::String (part == Part::space ? "SPACE" : part == Part::fx ? "FX" : "macro") + " preset of this plug-in";
        return false;
    }
    // As the user's own changes (the host told), those that change only.
    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter); ranged != nullptr && inPart (part, ranged->getParameterID()))
        {
            const auto saved = tree.getChildWithProperty (idProp, ranged->getParameterID());
            const juce::String said = saved.isValid() ? saved.getProperty (valueProp).toString().trim() : juce::String();
            const bool number = said.isNotEmpty() && said.containsOnly ("0123456789.-+eE") && said.containsAnyOf ("0123456789");
            const float value = number ? ranged->convertTo0to1 (static_cast<float> (said.getDoubleValue())) : ranged->getDefaultValue();
            if (std::abs (ranged->getValue() - value) < 1.0e-6f)
                continue;
            ranged->beginChangeGesture();
            ranged->setValueNotifyingHost (value);
            ranged->endChangeGesture();
        }
    if (part == Part::macros)
    {
        {
            const juce::ScopedLock lock (macroLinksLock);
            macroLinks.fromTree (tree.getChildWithName (gss::MacroLinks::treeId));
            macrosToState();
        }
        macrosAreHome();
    }
    setPartPicked (part, file.getFileNameWithoutExtension());
    markEdited();  // (a part of it another's: no longer the whole preset's sound)
    return true;
}
