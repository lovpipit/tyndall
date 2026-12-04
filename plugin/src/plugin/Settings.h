#pragma once

// The settings that belong to no project (2026-11-14, docs/UI_PLAN.md decisions 13 and 27): the look
// (dark or light) and, later, the mode the editor was last in. One small file for the user, read
// when an editor opens and written when a setting changes, so every project and every instance
// opens the same way. Not in the Documents folder (it may be synced).

#include <juce_core/juce_core.h>

namespace gss::settings
{
// A setting's value (`fallback`: not set yet, or the file not there).
juce::String get (const juce::String& key, const juce::String& fallback = {});
// (false: it could not be written)
bool set (const juce::String& key, const juce::String& value);
// The file (the user's application data, Marlou Audio/Tyndall/settings.xml), or the one given
// with useFile (the tests': never the user's).
juce::File file();
void useFile (const juce::File& other);
} // namespace gss::settings
