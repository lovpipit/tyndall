// Tyndall - the assembled VST3 loaded the way a host loads it (Windows).
//
//   gss_shell_smoke <the plug-in's file inside the assembled bundle> <the engine's file name>
//
// (And a fourth: one loaded module that answers with the notice and, asked again later, the engine.)
// Three times in one process, each time through the module's three entry points and its factory:
//   1. as on a processor without AVX2 (GSS_PRETEND_NO_AVX2): the notice, and the engine's file is
//      never brought into the process;
//   2. the plug-in's file alone in a folder (the engine's file lost): the notice;
//   3. as it is: the calls reach the engine, which then stays in the process (ShellEntry.cpp).
// And in all three the host is offered the same classes under the same ids, so a project finds its
// plug-in whichever it meets. Each visit is also a careless host's: a pair of InitDll and ExitDll
// in the middle, and an instance and the factory let go only after the last ExitDll.
// No JUCE here: only what a host has, the VST3 interfaces.

#include "shell/Shell.h"

#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

int failures = 0;

#define CHECK(condition) \
    do \
    { \
        if (! (condition)) \
        { \
            ++failures; \
            std::printf ("    FAILED line %d: %s\n", __LINE__, #condition); \
        } \
    } while (false)

struct ClassSeen
{
    std::string id, category, name, subCategories, vendor, version;
    bool operator== (const ClassSeen&) const = default;
};

std::string hex (const Steinberg::TUID id)
{
    std::string out;
    char pair[4];
    for (int i = 0; i < 16; ++i)
    {
        std::snprintf (pair, sizeof (pair), "%02X", static_cast<unsigned> (static_cast<unsigned char> (id[i])));
        out += pair;
    }
    return out;
}

std::string text (const char* chars, size_t capacity)
{
    return std::string (chars, strnlen (chars, capacity));
}

// A host between two calls: whatever the plug-in left in this thread's queue gets its turn.
void pump (DWORD milliseconds)
{
    const DWORD until = GetTickCount() + milliseconds;
    for (;;)
    {
        MSG message;
        while (PeekMessageW (&message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage (&message);
            DispatchMessageW (&message);
        }
        if (static_cast<LONG> (GetTickCount() - until) >= 0)
            break;
        Sleep (5);
    }
}

// One host's visit: load, InitDll, the factory and what it offers, one instance of the audio class
// made and let go, ExitDll, a second instance and the factory let go after that, unload. The mode
// the module reported while it was in use.
int visit (const std::wstring& file, std::vector<ClassSeen>& classes, bool& engineWasIn, const wchar_t* engineFile)
{
    classes.clear();
    engineWasIn = false;
    const HMODULE module = LoadLibraryExW (file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    CHECK (module != nullptr);
    if (module == nullptr)
    {
        std::printf ("    could not load %ls (error %lu)\n", file.c_str(), GetLastError());
        return -1;
    }
    using ModuleCall = bool (*)();
    using ModeCall = int (*)();
    const auto initDll = reinterpret_cast<ModuleCall> (reinterpret_cast<void*> (GetProcAddress (module, "InitDll")));
    const auto exitDll = reinterpret_cast<ModuleCall> (reinterpret_cast<void*> (GetProcAddress (module, "ExitDll")));
    const auto getFactory = reinterpret_cast<GetFactoryProc> (reinterpret_cast<void*> (GetProcAddress (module, "GetPluginFactory")));
    const auto getMode = reinterpret_cast<ModeCall> (reinterpret_cast<void*> (GetProcAddress (module, "GssShellMode")));
    CHECK (initDll != nullptr && exitDll != nullptr && getFactory != nullptr && getMode != nullptr);
    int mode = -1;
    if (initDll != nullptr && exitDll != nullptr && getFactory != nullptr && getMode != nullptr)
    {
        CHECK (getMode() == gss::shell::undecided);  // nothing is decided, nothing loaded, by loading alone
        CHECK (GetModuleHandleW (engineFile) == nullptr);
        CHECK (initDll());
        mode = getMode();
        engineWasIn = GetModuleHandleW (engineFile) != nullptr;
        Steinberg::IPluginFactory* factory = getFactory();
        Steinberg::Vst::IComponent* heldLate = nullptr;
        CHECK (factory != nullptr);
        if (factory != nullptr)
        {
            Steinberg::IPluginFactory2* factory2 = nullptr;
            const bool hasFactory2 = factory->queryInterface (Steinberg::IPluginFactory2_iid, reinterpret_cast<void**> (&factory2)) == Steinberg::kResultOk
                                     && factory2 != nullptr;
            CHECK (hasFactory2);
            const Steinberg::int32 count = factory->countClasses();
            for (Steinberg::int32 i = 0; i < count; ++i)
            {
                Steinberg::PClassInfo info {};
                CHECK (factory->getClassInfo (i, &info) == Steinberg::kResultOk);
                ClassSeen seen;
                seen.id = hex (info.cid);
                seen.category = text (info.category, sizeof (info.category));
                seen.name = text (info.name, sizeof (info.name));
                if (hasFactory2)
                {
                    Steinberg::PClassInfo2 more {};
                    CHECK (factory2->getClassInfo2 (i, &more) == Steinberg::kResultOk);
                    seen.subCategories = text (more.subCategories, sizeof (more.subCategories));
                    seen.vendor = text (more.vendor, sizeof (more.vendor));
                    seen.version = text (more.version, sizeof (more.version));
                }
                // The audio class: one made, asked what a host asks first, and let go.
                if (seen.category == kVstAudioEffectClass)
                {
                    Steinberg::Vst::IComponent* component = nullptr;
                    const auto made = factory->createInstance (info.cid, Steinberg::Vst::IComponent_iid, reinterpret_cast<void**> (&component));
                    CHECK (made == Steinberg::kResultOk && component != nullptr);
                    if (component != nullptr)
                    {
                        pump (30);
                        component->release();
                        pump (30);
                    }
                    if (heldLate == nullptr)
                        CHECK (factory->createInstance (info.cid, Steinberg::Vst::IComponent_iid, reinterpret_cast<void**> (&heldLate)) == Steinberg::kResultOk
                               && heldLate != nullptr);
                }
                classes.push_back (seen);
            }
            if (factory2 != nullptr)
                factory2->release();
        }
        CHECK (getMode() == mode);  // (decided once)
        // A pair of the host's calls in between (a scan, say) changes nothing for what is held.
        CHECK (initDll());
        CHECK (exitDll());
        CHECK (getMode() == mode);
        CHECK (exitDll());
        // The engine stays once it is in; the notice is asked afresh next time.
        CHECK (getMode() == (mode == gss::shell::engine ? gss::shell::engine : gss::shell::undecided));
        CHECK ((GetModuleHandleW (engineFile) != nullptr) == (mode == gss::shell::engine));
        // What the host still held, let go now: its code has to be there still.
        if (heldLate != nullptr)
        {
            pump (30);
            CHECK (heldLate->release() == 0);
            pump (30);
        }
        if (factory != nullptr)
            factory->release();
    }
    CHECK (FreeLibrary (module) != 0);
    return mode;
}

void print (const std::vector<ClassSeen>& classes)
{
    for (const auto& c : classes)
        std::printf ("    %s  %-28s %s | %s | %s | %s\n", c.id.c_str(), c.category.c_str(), c.name.c_str(), c.subCategories.c_str(), c.vendor.c_str(),
                     c.version.c_str());
}

} // namespace

int wmain (int argc, wchar_t** argv)
{
    if (argc < 3)
    {
        std::printf ("usage: gss_shell_smoke <the plug-in's file in the assembled bundle> <the engine's file name>\n");
        return 2;
    }
    const std::wstring file = argv[1];
    const wchar_t* engineFile = argv[2];
    std::vector<ClassSeen> asOld, asIs, alone;
    bool engineWasIn = false;

    std::printf ("  1. as on a processor without AVX2\n");
    SetEnvironmentVariableW (gss::shell::pretendVariable, L"1");
    CHECK (visit (file, asOld, engineWasIn, engineFile) == gss::shell::refusedProcessor);
    CHECK (! engineWasIn);
    print (asOld);

    // (Set to anything else, the variable does nothing: only "1" pretends.)
    SetEnvironmentVariableW (gss::shell::pretendVariable, L"0");
    std::printf ("  2. the plug-in's file without the engine's\n");
    {
        std::error_code error;
        const auto folder = std::filesystem::temp_directory_path (error) / L"gss_shell_smoke_alone";
        std::filesystem::create_directories (folder, error);
        const auto copy = folder / std::filesystem::path (file).filename();
        std::filesystem::copy_file (file, copy, std::filesystem::copy_options::overwrite_existing, error);
        CHECK (! error);
        CHECK (visit (copy.wstring(), alone, engineWasIn, engineFile) == gss::shell::engineNotFound);
        CHECK (! engineWasIn);
        print (alone);
        std::filesystem::remove (copy, error);
        std::filesystem::remove (folder, error);
    }

    std::printf ("  3. as it is\n");
    SetEnvironmentVariableW (gss::shell::pretendVariable, L"true");
    CHECK (visit (file, asIs, engineWasIn, engineFile) == gss::shell::engine);
    CHECK (engineWasIn);
    print (asIs);
    SetEnvironmentVariableW (gss::shell::pretendVariable, nullptr);

    // 4. One loaded module answering twice: the notice, the host done with it but still holding
    // its factory, then (what was wrong put right meanwhile) the engine. Both stay usable.
    std::printf ("  4. the notice, then the engine, from the same loaded module\n");
    {
        using ModuleCall = bool (*)();
        using ModeCall = int (*)();
        const HMODULE module = LoadLibraryExW (file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        CHECK (module != nullptr);
        const auto initDll = module == nullptr ? nullptr : reinterpret_cast<ModuleCall> (reinterpret_cast<void*> (GetProcAddress (module, "InitDll")));
        const auto exitDll = module == nullptr ? nullptr : reinterpret_cast<ModuleCall> (reinterpret_cast<void*> (GetProcAddress (module, "ExitDll")));
        const auto getFactory = module == nullptr ? nullptr : reinterpret_cast<GetFactoryProc> (reinterpret_cast<void*> (GetProcAddress (module, "GetPluginFactory")));
        const auto getMode = module == nullptr ? nullptr : reinterpret_cast<ModeCall> (reinterpret_cast<void*> (GetProcAddress (module, "GssShellMode")));
        CHECK (initDll != nullptr && exitDll != nullptr && getFactory != nullptr && getMode != nullptr);
        if (initDll != nullptr && exitDll != nullptr && getFactory != nullptr && getMode != nullptr)
        {
            SetEnvironmentVariableW (gss::shell::pretendVariable, L"1");
            CHECK (initDll());
            CHECK (getMode() == gss::shell::refusedProcessor);
            Steinberg::IPluginFactory* const notice = getFactory();
            CHECK (notice != nullptr);
            CHECK (exitDll());
            CHECK (getMode() == gss::shell::undecided);
            SetEnvironmentVariableW (gss::shell::pretendVariable, nullptr);
            Steinberg::IPluginFactory* const real = getFactory();  // (no InitDll: a host need not call it)
            CHECK (real != nullptr && real != notice);
            CHECK (getMode() == gss::shell::engine);
            if (notice != nullptr && real != nullptr)
                CHECK (notice->countClasses() == real->countClasses() && real->countClasses() == static_cast<Steinberg::int32> (asIs.size()));
            pump (30);
            if (notice != nullptr)
                notice->release();
            if (real != nullptr)
                real->release();
            pump (30);
        }
        if (module != nullptr)
            CHECK (FreeLibrary (module) != 0);
    }

    // The same plug-in to a host, whichever it met.
    CHECK (! asIs.empty());
    CHECK (asOld == asIs);
    CHECK (alone == asIs);
    bool audioClass = false;
    for (const auto& c : asIs)
        audioClass = audioClass || c.category == kVstAudioEffectClass;
    CHECK (audioClass);

    std::printf (failures == 0 ? "shell smoke: passed\n" : "shell smoke: %d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
