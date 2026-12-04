// Tyndall - the shell: what a host loads (Windows).
//
// The plug-in is two files in its VST3 folder. The one with the plug-in's name is the shell: built
// for any 64-bit processor, it asks the processor what it has (CpuGate.h) and, where the engine can
// run, loads the file next to it (GSS_ENGINE_FILE: the whole plug-in, built for AVX2) and hands the
// host's calls on to it. Where it cannot, the shell is a plug-in of its own with the same identity
// that says why, stays silent and keeps the project's state as it is (Notice.h). Nothing built for
// AVX2 is in the shell, so there is nothing for an older processor to trip over.
// ARCHITECTURE 13.6.

#pragma once

namespace gss::shell
{

// Why the shell stands in for the plug-in.
enum class Reason
{
    noAvx2,          // the processor (or the operating system on it) cannot run the engine
    engineNotLoaded  // it can, but the engine's file is not there or would not load
};

// What the shell is doing in this process: the answer of its export GssShellMode() (for the tests,
// and to ask an installed plug-in why it shows the notice).
enum Mode : int
{
    undecided = 0,        // no host call yet
    engine = 1,           // the calls go to the engine
    refusedProcessor = 2, // the notice, Reason::noAvx2
    engineNotFound = 3    // the notice, Reason::engineNotLoaded
};

// Set to "1" (and nothing else: a variable a host happens to inherit must not switch the plug-in
// off by accident), the shell and the application behave as on a processor without AVX2: to see
// the notice on a machine that has it.
inline constexpr wchar_t pretendVariable[] = L"GSS_PRETEND_NO_AVX2";

// Reason::engineNotLoaded comes with Windows' own error number: this one where the engine's file
// is not there (ERROR_FILE_NOT_FOUND), any other where it is and would not load.
inline constexpr unsigned long engineFileMissing = 2;

// The reason the next notice processor is made with (Notice.cpp; set by the shell's entry).
void setNoticeReason (Reason reason, unsigned long systemError = 0) noexcept;
Reason noticeReason() noexcept;
unsigned long noticeSystemError() noexcept;

} // namespace gss::shell
