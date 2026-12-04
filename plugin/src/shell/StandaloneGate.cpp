// Tyndall - the application's entry (Windows): asked before anything else runs.
//
// The application is built for AVX2 throughout, its start-up code included, so the question has to
// come before the C++ runtime starts: this is the program's entry point (the build sets it:
// CMakeLists, /ENTRY), compiled without AVX2 and using nothing but Win32. Where the processor can
// run the program it goes on to the runtime's own entry as if it had never been here; where it
// cannot it says so and ends. Shell.h, ARCHITECTURE 13.6.

#include "shell/WinGate.h"

extern "C" int WinMainCRTStartup();

#define GSS_WIDE_(text) L##text
#define GSS_WIDE(text) GSS_WIDE_ (text)

extern "C" int gssStandaloneEntry()
{
    if (! gss::shell::engineMayRun())
    {
        MessageBoxW (nullptr,
                     L"This computer's processor is too old for this program.\n\n"
                     L"It needs AVX2, which Intel processors have had since 2013 (4th-generation Core) and AMD's since 2015.",
                     GSS_WIDE (GSS_PRODUCT_NAME), MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        ExitProcess (1);
    }
    return WinMainCRTStartup();
}
