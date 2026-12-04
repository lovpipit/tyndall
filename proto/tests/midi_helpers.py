"""Shared constants and signal helpers for the MIDI tests."""
from __future__ import annotations

import math

import numpy as np

from gss.scale import midi_to_freq, parse_key
from gss.shape import ShapeProgram

SR = 44100
KEY = parse_key('A')
KEY_CM = parse_key('C', 'minor')
N_PAD = 1 << 20
PROG = ShapeProgram(start_s=1.0, speed=1.0, spray_s=0.05)


def sines(
    freqs: list[float] | tuple[float, ...],
    dur: float = 2.0,
    amps: list[float] | tuple[float, ...] | None = None,
    phases: list[float] | tuple[float, ...] | None = None,
) -> np.ndarray:
    """Return a sum of phase-controlled sine waves."""
    t = np.arange(round(dur * SR), dtype=np.float64) / SR
    amps = amps or [0.3] * len(freqs)
    phases = phases or [0.0] * len(freqs)
    return sum(
        amp * np.sin(2.0 * np.pi * freq * t + phase)
        for freq, amp, phase in zip(freqs, amps, phases)
    )


def middle_spectrum(y: np.ndarray) -> np.ndarray:
    """Power spectrum of the windowed middle half, zero-padded for precision."""
    seg = y[len(y) // 4:3 * len(y) // 4]
    seg = seg * np.hanning(len(seg))
    return np.abs(np.fft.rfft(seg, n=N_PAD)) ** 2


def refine(spec: np.ndarray, k: int) -> float:
    """Refine FFT bin k by log-parabolic interpolation."""
    a, b, c = (
        math.log(spec[k - 1] + 1e-300),
        math.log(spec[k] + 1e-300),
        math.log(spec[k + 1] + 1e-300),
    )
    d = 0.5 * (a - c) / (a - 2.0 * b + c)
    return (k + d) * SR / N_PAD


def freq_near(y: np.ndarray, f0: float, half_width: float = 5.0) -> float:
    """Return the strongest refined frequency close to f0."""
    spec = middle_spectrum(y)
    lo = int((f0 - half_width) * N_PAD / SR)
    hi = int((f0 + half_width) * N_PAD / SR)
    return refine(spec, lo + int(np.argmax(spec[lo:hi])))


def rms(x: np.ndarray) -> float:
    """Return the joint-channel RMS."""
    return float(np.sqrt(np.mean(np.asarray(x, dtype=np.float64) ** 2)))


def onset_energy_ratio(y: np.ndarray, start_s: float) -> float:
    """Compare the first 30 ms with later 30 ms steady-state windows."""
    window = round(0.03 * SR)
    start = round(start_s * SR)
    early = float(np.sum(y[start:start + window] ** 2, dtype=np.float64))
    lo = start + round(0.2 * SR)
    hi = start + round(0.5 * SR)
    steady = y[lo:hi]
    count = len(steady) // window
    pieces = steady[:count * window].reshape(count, window, 2)
    mean_energy = float(np.mean(np.sum(pieces ** 2, axis=(1, 2))))
    return early / (mean_energy + 1e-300)


def make_midi_material() -> np.ndarray:
    """Six-second exact-12-TET A-major stereo source."""
    notes = np.array([57, 61, 64, 69, 73, 76, 80, 83])
    freqs = midi_to_freq(notes)
    left = sines(
        tuple(freqs),
        6.0,
        (0.16, 0.13, 0.12, 0.08, 0.065, 0.055, 0.04, 0.035),
        (0.0, 0.2, -0.4, 0.7, -0.8, 0.4, 1.0, -1.1),
    )
    right = sines(
        tuple(freqs),
        6.0,
        (0.11, 0.15, 0.09, 0.07, 0.08, 0.045, 0.05, 0.025),
        (0.5, -0.6, 0.8, -0.2, 1.1, -0.9, 0.1, 0.7),
    )
    return np.column_stack([left, right])


def time_varying_stereo(dur_s: float = 20.0) -> np.ndarray:
    """Return half-second in-key stereo tone segments with changing pitch."""
    segment_len = round(0.5 * SR)
    segment_count = round(dur_s / 0.5)
    notes = np.asarray([57, 59, 61, 62, 64, 66, 68, 69, 71, 73, 74, 76])
    segments = []
    for index in range(segment_count):
        left_freq = float(midi_to_freq(notes[index % len(notes)]))
        right_freq = float(midi_to_freq(notes[(index * 5 + 3) % len(notes)]))
        t = np.arange(segment_len, dtype=np.float64) / SR
        segments.append(
            np.column_stack(
                [
                    0.25 * np.sin(2.0 * np.pi * left_freq * t),
                    0.2 * np.sin(2.0 * np.pi * right_freq * t + 0.3),
                ]
            )
        )
    return np.concatenate(segments)
