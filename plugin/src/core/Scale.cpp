#include "core/Scale.h"

#include <algorithm>
#include <cmath>

namespace gss
{
namespace
{
constexpr std::array<std::array<int, 7>, 6> modeIntervals {{
    { 0, 2, 4, 5, 7, 9, 11 },  // major
    { 0, 2, 3, 5, 7, 8, 10 },  // minor
    { 0, 2, 3, 5, 7, 9, 10 },  // dorian
    { 0, 1, 3, 5, 7, 8, 10 },  // phrygian
    { 0, 2, 4, 6, 7, 9, 11 },  // lydian
    { 0, 2, 4, 5, 7, 9, 10 },  // mixolydian
}};

int wrap12 (int value) noexcept { return ((value % 12) + 12) % 12; }

int floorDiv (int a, int b) noexcept
{
    const int q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}
} // namespace

const std::array<int, 7>& Key::intervals() const noexcept
{
    const auto index = static_cast<std::size_t> (mode);
    return modeIntervals[index < modeIntervals.size() ? index : 0];
}

bool Key::contains (int pitchClass) const noexcept
{
    return degreeIndex (pitchClass, *this) >= 0;
}

bool Key::inTonicTriad (int pitchClass) const noexcept
{
    const auto& iv = intervals();
    const int pc = wrap12 (pitchClass);
    return pc == wrap12 (rootPc + iv[0]) || pc == wrap12 (rootPc + iv[2])
        || pc == wrap12 (rootPc + iv[4]);
}

int degreeIndex (int pitchClass, const Key& key) noexcept
{
    const auto& iv = key.intervals();
    const int rel = wrap12 (pitchClass - key.rootPc);
    for (int d = 0; d < 7; ++d)
        if (iv[static_cast<std::size_t> (d)] == rel)
            return d;
    return -1;
}

int degreeOffset (int degree, const Key& key) noexcept
{
    const int octave = floorDiv (degree, 7);
    const int d = degree - 7 * octave;
    return 12 * octave + key.intervals()[static_cast<std::size_t> (d)];
}

int snapMidi (double midi, const Key& key, double tieCents) noexcept
{
    if (! std::isfinite (midi))
        return snapMidi (60.0 + wrap12 (key.rootPc), key, tieCents);
    midi = std::clamp (midi, -100000.0, 100000.0);
    int lo = static_cast<int> (std::floor (midi));
    while (! key.contains (lo))
        --lo;
    int hi = static_cast<int> (std::ceil (midi));
    while (! key.contains (hi))
        ++hi;
    if (lo == hi)
        return lo;
    const double dLo = midi - lo;
    const double dHi = hi - midi;
    if (std::abs (dLo - dHi) * 100.0 <= tieCents)
        return (key.inTonicTriad (hi) && ! key.inTonicTriad (lo)) ? hi : lo;
    return dLo < dHi ? lo : hi;
}

int snapMidiToPcs (double midi, std::uint16_t pcs) noexcept
{
    if (! std::isfinite (midi))
        return 60;
    midi = std::clamp (midi, -100000.0, 100000.0);
    pcs &= 0x0fffu;
    if (pcs == 0u)
        return static_cast<int> (std::lround (midi));
    const auto in = [pcs] (int note) { return ((pcs >> wrap12 (note)) & 1u) != 0u; };
    int lo = static_cast<int> (std::floor (midi));
    while (! in (lo))
        --lo;
    int hi = static_cast<int> (std::ceil (midi));
    while (! in (hi))
        ++hi;
    return midi - lo <= hi - midi ? lo : hi;
}

int nearestPcOffset (int pc, std::uint16_t pcs) noexcept
{
    pcs &= 0x0fffu;
    if (pcs == 0u)
        return 0;
    pc = wrap12 (pc);
    for (int d = 0; d <= 6; ++d)
    {
        if (((pcs >> wrap12 (pc - d)) & 1u) != 0u)
            return -d;
        if (d < 6 && ((pcs >> wrap12 (pc + d)) & 1u) != 0u)
            return d;
    }
    return 0;
}

int pcsOf (std::uint16_t pcs, int* out) noexcept
{
    int n = 0;
    for (int pc = 0; pc < 12; ++pc)
        if (((pcs >> pc) & 1u) != 0u && n < maxChordNotes)
            out[n++] = pc;
    for (int i = n; i < maxChordNotes; ++i)
        out[i] = -1;
    return n;
}

int diatonicShiftSemitones (int pc, int steps, const Key& key) noexcept
{
    int folded = wrap12 (pc);
    if (! key.contains (folded))
        folded = wrap12 (snapMidi (60.0 + folded, key));
    const int d = degreeIndex (folded, key);
    return degreeOffset (d + steps, key) - degreeOffset (d, key);
}

int midiToScaleSteps (double note, double rootMidi, const Key& key, double tieCents) noexcept
{
    const int foldedNote = snapMidi (note, key, tieCents);
    const int foldedRoot = snapMidi (rootMidi, key, tieCents);
    auto degreeOf = [&key] (int midi) {
        const int delta = midi - key.rootPc;
        return 7 * floorDiv (delta, 12) + degreeIndex (wrap12 (delta) + key.rootPc, key);
    };
    return degreeOf (foldedNote) - degreeOf (foldedRoot);
}

} // namespace gss
