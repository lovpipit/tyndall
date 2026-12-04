#include "plugin/Settings.h"

#include <juce_data_structures/juce_data_structures.h>

namespace gss::settings
{
namespace
{
juce::File& chosen()
{
    static juce::File other;
    return other;
}

juce::PropertiesFile::Options options()
{
    juce::PropertiesFile::Options o;
    o.storageFormat = juce::PropertiesFile::storeAsXML;
    o.millisecondsBeforeSaving = 0;
    o.processLock = nullptr;
    return o;
}
} // namespace

juce::File file()
{
    if (chosen() != juce::File())
        return chosen();
    auto folder = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    folder = folder.getChildFile ("Application Support");  // (the directory above is ~/Library there)
#endif
    return folder.getChildFile ("Marlou Audio").getChildFile ("Tyndall").getChildFile ("settings.xml");
}

void useFile (const juce::File& other)
{
    chosen() = other;
}

juce::String get (const juce::String& key, const juce::String& fallback)
{
    const auto f = file();
    if (! f.existsAsFile())
        return fallback;
    juce::PropertiesFile properties (f, options());  // (read anew each time: another instance may have written it)
    return properties.getValue (key, fallback);
}

bool set (const juce::String& key, const juce::String& value)
{
    const auto f = file();
    f.getParentDirectory().createDirectory();
    juce::PropertiesFile properties (f, options());
    properties.setValue (key, value);
    return properties.save();
}
} // namespace gss::settings
