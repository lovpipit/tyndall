"""A sample for the benchmarks where no recording is at hand (the macOS machine: the repository
holds no audio). Twelve seconds, 44.1 kHz, stereo, 16 bit: six chords of three voices in A major,
each voice five partials that decay at their own rates, a short noise burst at every chord's
start (attacks for the analysis to find) and a quiet noise floor (something for the noise layer).
The same file from the same seed on every machine, so two machines' numbers are of one input.

    python make_bench_sample.py <out.wav>

Standard library only.
"""

import math
import random
import struct
import sys
import wave

RATE = 44100
SECONDS = 12.0
CHORDS = [(57, 61, 64), (54, 57, 61), (50, 54, 57), (52, 56, 59), (57, 61, 64), (45, 52, 61)]  # MIDI notes


def main(path):
    rng = random.Random(20261116)
    total = int(RATE * SECONDS)
    per_chord = total // len(CHORDS)
    left = [0.0] * total
    right = [0.0] * total
    two_pi = 2.0 * math.pi
    for c, chord in enumerate(CHORDS):
        start = c * per_chord
        for v, note in enumerate(chord):
            f0 = 440.0 * 2.0 ** ((note - 69) / 12.0)
            pan = 0.5 + 0.3 * (v - 1)  # the three voices across the stereo field
            for h in range(1, 6):
                f = f0 * h * (1.0 + 0.0004 * h * h)  # slightly stretched, as a string's
                if f > 0.45 * RATE:
                    continue
                amp = 0.16 / h
                decay = 0.9 + 0.5 * h  # the higher partials go sooner
                phase = rng.random() * two_pi
                step = two_pi * f / RATE
                for i in range(per_chord):
                    t = i / RATE
                    env = min(1.0, t / 0.004) * math.exp(-decay * t)
                    s = amp * env * math.sin(phase + step * i)
                    left[start + i] += s * (1.0 - pan)
                    right[start + i] += s * pan
        # The chord's attack: 6 ms of noise, fading.
        burst = int(0.006 * RATE)
        for i in range(burst):
            n = 0.25 * (1.0 - i / burst) * (rng.random() * 2.0 - 1.0)
            left[start + i] += n
            right[start + i] += n
    # A noise floor, smoothed (one pole), a little different in each channel.
    low_l = low_r = 0.0
    for i in range(total):
        low_l += 0.2 * ((rng.random() * 2.0 - 1.0) - low_l)
        low_r += 0.2 * ((rng.random() * 2.0 - 1.0) - low_r)
        left[i] += 0.02 * low_l
        right[i] += 0.02 * low_r
    peak = max(max(abs(x) for x in left), max(abs(x) for x in right))
    gain = 0.89 / peak
    frames = bytearray()
    for l, r in zip(left, right):
        frames += struct.pack("<hh", int(round(l * gain * 32767.0)), int(round(r * gain * 32767.0)))
    with wave.open(path, "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(bytes(frames))
    print("%s: %.1f s, %d Hz, stereo, peak %.2f before the gain" % (path, SECONDS, RATE, peak))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
