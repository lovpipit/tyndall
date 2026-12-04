// Tyndall - whether this processor can run the engine.
//
// The engine (the DSP core, and with it the whole plug-in) is built for AVX2: the compiler puts
// those instructions anywhere, so one that lacks them stops with an illegal instruction wherever
// it first meets one. What is loaded first (the shell, src/shell/ShellEntry.cpp; the application's
// entry, StandaloneGate.cpp) is built without them and asks here before going further.
// No JUCE, no C++ runtime: it also runs before the runtime has started.

#pragma once

#include <cstdint>

#if defined(_MSC_VER) && defined(_M_X64)
 #include <intrin.h>
 #include <immintrin.h>
#endif

namespace gss::shell
{

// What the processor says of itself (CPUID) and what the operating system saves of it per thread
// (XCR0), as read: the decision is a function of these, so any processor's can be put to it.
struct CpuFacts
{
    std::uint32_t leaf1Ecx = 0;     // CPUID 1, ECX
    std::uint32_t leaf7Ebx = 0;     // CPUID 7 (sub-leaf 0), EBX
    std::uint32_t extendedEcx = 0;  // CPUID 0x80000001, ECX
    std::uint64_t xcr0 = 0;         // XGETBV 0 (0 where the processor has no such register)
};

// Everything a compiler may use when told /arch:AVX2 (or -mavx2 -mfma -mf16c): AVX and AVX2, FMA,
// F16C (the half floats of the tiles), BMI1 and BMI2, LZCNT and POPCNT (<bit>). And the operating
// system has to keep the upper halves of the wide registers across a thread switch (XCR0's bits 1
// and 2): a processor that has AVX2 under a system that does not save it cannot use it either.
constexpr bool runsEngine (const CpuFacts& f) noexcept
{
    constexpr std::uint32_t fma = 1u << 12, popcnt = 1u << 23, osxsave = 1u << 27, avx = 1u << 28, f16c = 1u << 29;
    constexpr std::uint32_t bmi1 = 1u << 3, avx2 = 1u << 5, bmi2 = 1u << 8;
    constexpr std::uint32_t lzcnt = 1u << 5;
    constexpr std::uint64_t wideRegisters = 0x6;  // the SSE half and the AVX half
    constexpr std::uint32_t inLeaf1 = fma | popcnt | osxsave | avx | f16c;
    constexpr std::uint32_t inLeaf7 = bmi1 | avx2 | bmi2;
    return (f.leaf1Ecx & inLeaf1) == inLeaf1
        && (f.leaf7Ebx & inLeaf7) == inLeaf7
        && (f.extendedEcx & lzcnt) == lzcnt
        && (f.xcr0 & wideRegisters) == wideRegisters;
}

#if defined(_MSC_VER) && defined(_M_X64)
// This processor's. (XCR0 is only read where the processor says the system uses it: on one that
// does not, the instruction itself is illegal.)
inline CpuFacts readCpu() noexcept
{
    CpuFacts f;
    int r[4] = { 0, 0, 0, 0 };
    __cpuid (r, 0);
    const int highestLeaf = r[0];
    if (highestLeaf >= 1)
    {
        __cpuid (r, 1);
        f.leaf1Ecx = static_cast<std::uint32_t> (r[2]);
    }
    if (highestLeaf >= 7)
    {
        __cpuidex (r, 7, 0);
        f.leaf7Ebx = static_cast<std::uint32_t> (r[1]);
    }
    __cpuid (r, static_cast<int> (0x80000000u));
    if (static_cast<std::uint32_t> (r[0]) >= 0x80000001u)
    {
        __cpuid (r, static_cast<int> (0x80000001u));
        f.extendedEcx = static_cast<std::uint32_t> (r[2]);
    }
    if ((f.leaf1Ecx & (1u << 27)) != 0)
        f.xcr0 = _xgetbv (0);
    return f;
}
#endif

} // namespace gss::shell
