// Tyndall - the shell's entry: the three functions a VST3 host calls on the module.
//
// JUCE's own three are in this module too, under other names (the build renames them for this
// target: CMakeLists, GssShell_VST3); they serve the notice. The ones here carry the real names.
// On the first call they decide once: the engine where the processor can run it and its file
// loads, otherwise the notice. From then on every call goes the same way. Shell.h, ARCHITECTURE 13.6.
//
// The engine, once in, is never unloaded from here. A host may still hold a factory or an instance
// after its last ExitDll (JUCE's own ExitDll does nothing, so plug-ins built with it have always
// allowed that, and a host may never have called InitDll at all): unloading there would pull the
// code from under them. The price: the engine's file stays in the process until the host quits.

#undef GetPluginFactory
#undef InitDll
#undef ExitDll

#include "shell/WinGate.h"

#include <string>

namespace Steinberg
{
class IPluginFactory;
}

extern "C"
{
// JUCE's, for the notice.
Steinberg::IPluginFactory* __stdcall gssNoticeGetPluginFactory();
bool gssNoticeInitDll();
bool gssNoticeExitDll();
}

#define GSS_WIDE_(text) L##text
#define GSS_WIDE(text) GSS_WIDE_ (text)

namespace
{

using namespace gss::shell;

using FactoryCall = Steinberg::IPluginFactory* (__stdcall*)();
using ModuleCall = bool (*)();

struct Shell
{
    SRWLOCK lock = SRWLOCK_INIT;
    int mode = undecided;
    int initCalls = 0;  // InitDll without its ExitDll yet
    HMODULE engineModule = nullptr;
    DWORD engineError = 0;  // why the engine did not come in (Windows' number; Shell.h, engineFileMissing)
    FactoryCall engineFactory = nullptr;
    ModuleCall engineInit = nullptr;
    ModuleCall engineExit = nullptr;
};

Shell shell;

struct Locked
{
    Locked() noexcept { AcquireSRWLockExclusive (&shell.lock); }
    ~Locked() noexcept { ReleaseSRWLockExclusive (&shell.lock); }
    Locked (const Locked&) = delete;
    Locked& operator= (const Locked&) = delete;
};

// The engine's file: next to this module's own, wherever the plug-in was put. Its full path, so
// nothing else of that name anywhere on the search path can be taken for it.
std::wstring enginePath()
{
    HMODULE self = nullptr;
    if (! GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR> (&shell), &self))
        return {};
    std::wstring path (MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD length = GetModuleFileNameW (self, path.data(), static_cast<DWORD> (path.size()));
        if (length == 0)
            return {};
        if (length < path.size())
        {
            path.resize (length);
            break;
        }
        if (path.size() >= 32768)
            return {};
        path.resize (path.size() * 2);  // (cut short: a long path)
    }
    // (Looked for by hand: the library's own search is written for AVX2 where the processor has
    // it. It asks first, so it would be safe; but then the shell would not be free of AVX2 to
    // the last instruction, which is what tools/check_baseline.py holds it to.)
    size_t folderLength = path.size();
    while (folderLength > 0 && path[folderLength - 1] != L'\\' && path[folderLength - 1] != L'/')
        --folderLength;
    if (folderLength == 0)
        return {};
    path.resize (folderLength);
    path += GSS_WIDE (GSS_ENGINE_FILE);
    return path;
}

// (With the lock held.) The engine brought in, or engineError says why not.
void loadEngine() noexcept
{
    std::wstring path;
    try
    {
        path = enginePath();
    }
    catch (...)
    {
    }
    if (path.empty())
    {
        // (Not even this module's own folder could be told: said as "not there", which is as much
        // as is known, and not as "there, and Windows would not load it".)
        shell.engineError = engineFileMissing;
        return;
    }
    // Not there, said apart from there and not loading: the two are put right differently.
    if (GetFileAttributesW (path.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD error = GetLastError();
        shell.engineError = (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == 0) ? engineFileMissing : error;
        return;
    }
    // (A file that is there but will not load must not put a system dialog in front of the host.)
    DWORD errorModeBefore = 0;
    const bool errorModeSet = SetThreadErrorMode (SEM_FAILCRITICALERRORS, &errorModeBefore) != 0;
    const HMODULE module = LoadLibraryExW (path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    const DWORD loadError = module == nullptr ? GetLastError() : 0;
    if (errorModeSet)
        SetThreadErrorMode (errorModeBefore, nullptr);
    if (module == nullptr)
    {
        // (Never engineFileMissing from here: the file is there; what is missing is something it needs.)
        shell.engineError = (loadError == 0 || loadError == engineFileMissing) ? ERROR_MOD_NOT_FOUND : loadError;
        return;
    }
    const auto factory = reinterpret_cast<FactoryCall> (reinterpret_cast<void*> (GetProcAddress (module, "GetPluginFactory")));
    if (factory == nullptr)
    {
        FreeLibrary (module);  // (not the engine: some other file under its name; nothing of it has been handed out)
        shell.engineError = ERROR_PROC_NOT_FOUND;
        return;
    }
    shell.engineError = 0;
    shell.engineModule = module;
    shell.engineFactory = factory;
    shell.engineInit = reinterpret_cast<ModuleCall> (reinterpret_cast<void*> (GetProcAddress (module, "InitDll")));
    shell.engineExit = reinterpret_cast<ModuleCall> (reinterpret_cast<void*> (GetProcAddress (module, "ExitDll")));
}

// (With the lock held.) Once: which way the host's calls go.
void decide() noexcept
{
    if (shell.mode != undecided)
        return;
    if (! engineMayRun())
    {
        shell.mode = refusedProcessor;
        setNoticeReason (Reason::noAvx2);
        return;
    }
    loadEngine();
    if (shell.engineModule != nullptr)
    {
        shell.mode = engine;
        return;
    }
    shell.mode = engineNotFound;
    setNoticeReason (Reason::engineNotLoaded, shell.engineError);
}

} // namespace

extern "C" __declspec (dllexport) bool InitDll()
{
    ModuleCall forward = nullptr;
    {
        const Locked locked;
        decide();
        ++shell.initCalls;
        forward = shell.mode == engine ? shell.engineInit : &gssNoticeInitDll;
    }
    return forward == nullptr || forward();
}

extern "C" __declspec (dllexport) bool ExitDll()
{
    ModuleCall forward = nullptr;
    {
        const Locked locked;
        if (shell.mode == engine)
            forward = shell.engineExit;
        else if (shell.mode != undecided)
            forward = &gssNoticeExitDll;
        // The host is done with the module (as many ExitDll as InitDll). The engine stays (the top
        // of this file). The notice is all inside this module, so nothing of it can go missing:
        // a host that comes back is answered afresh (the engine's file may have been put back).
        if (shell.initCalls > 0 && --shell.initCalls == 0 && shell.mode != engine)
            shell.mode = undecided;
    }
    return forward == nullptr || forward();
}

extern "C" __declspec (dllexport) Steinberg::IPluginFactory* __stdcall GetPluginFactory()
{
    FactoryCall forward = nullptr;
    {
        const Locked locked;
        decide();  // (a host need not have called InitDll)
        forward = shell.mode == engine ? shell.engineFactory : &gssNoticeGetPluginFactory;
    }
    return forward();
}

// What this module is doing in this process (Shell.h, Mode): for the tests, and to ask an installed
// plug-in why it shows the notice.
extern "C" __declspec (dllexport) int GssShellMode()
{
    const Locked locked;
    return shell.mode;
}
