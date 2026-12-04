#pragma once

// Key, scale and diatonic step logic, ported from the Python prototype (proto/gss/scale.py
// and proto/gss/transpose.py). JUCE-independent and allocation-free, so the audio thread can
// use it.

#include <array>
#include <cstdint>

namespace gss
{

enum class Mode : std::uint8_t
{
    major,
    minor,  // natural minor
    dorian,
    phrygian,
    lydian,
    mixolydian
};

struct Key
{
    int rootPc = 9;  // pitch class of the tonic, 0 = C
    Mode mode = Mode::major;

    // Semitone offsets of the seven scale degrees from the tonic (an out-of-range mode value
    // falls back to major).
    const std::array<int, 7>& intervals() const noexcept;
    bool contains (int pitchClass) const noexcept;
    // Pitch classes of the tonic triad (degrees 1, 3, 5).
    bool inTonicTriad (int pitchClass) const noexcept;
};

// Nearest in-key MIDI note. When the two neighbouring in-key notes are equidistant within a
// window of +-tieCents/2 around the halfway point, a tonic-triad tone wins, otherwise the
// lower note (prototype: snap_midi). Non-finite input returns the tonic nearest middle C;
// input is clamped to +-100000.
int snapMidi (double midi, const Key& key, double tieCents = 20.0) noexcept;

// Index of an in-key pitch class within the scale (0..6), or -1 if out of key.
int degreeIndex (int pitchClass, const Key& key) noexcept;

// Semitones from the tonic to scale degree `degree` (any integer; octaves wrap).
int degreeOffset (int degree, const Key& key) noexcept;

// Semitone shift that moves in-key pitch class `pc` by `steps` scale degrees. An out-of-key
// pitch class is folded to the nearest in-key one first (prototype: transpose_diatonic LUT).
int diatonicShiftSemitones (int pc, int steps, const Key& key) noexcept;

// (2026-11-23) A chord as a set of pitch classes: bit pc set (C = bit 0). The nearest MIDI note
// whose pitch class is in the set (a tie: the lower); none set: the nearest whole note. At most
// maxChordNotes pitch classes are listed anywhere one is (strings, glass, the view).
constexpr int maxChordNotes = 8;
int snapMidiToPcs (double midi, std::uint16_t pcs) noexcept;
// Semitones from pitch class pc to the nearest of the set's (-6 .. +5; a tie: down); none set: 0.
int nearestPcOffset (int pc, std::uint16_t pcs) noexcept;
// The set's pitch classes in order from C (at most maxChordNotes; the rest -1), and how many.
int pcsOf (std::uint16_t pcs, int* out) noexcept;

// Signed scale steps from the (folded) root note to the (folded) played note; out-of-key
// notes fold to the nearest in-key note with the snap rule (prototype: midi_to_scale_steps).
int midiToScaleSteps (double note, double rootMidi, const Key& key, double tieCents = 20.0) noexcept;

} // namespace gss
