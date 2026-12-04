// Tyndall - what the shell's entry and the application's entry both ask (Windows).
// Only Win32 calls: the application's entry runs before the C++ runtime has started.

#pragma once

#include "shell/CpuGate.h"
#include "shell/Shell.h"

#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

namespace gss::shell
{

// Whether GSS_PRETEND_NO_AVX2 is set to "1".
inline bool pretendsOldProcessor() noexcept
{
    wchar_t value[4];
    const DWORD length = GetEnvironmentVariableW (pretendVariable, value, 4);
    return length == 1 && value[0] == L'1';  // (0: not set; 4 or more: longer than the buffer)
}

// The one question: may anything built for AVX2 run in this process?
inline bool engineMayRun() noexcept
{
    return ! pretendsOldProcessor() && runsEngine (readCpu());
}

} // namespace gss::shell
