"""Write reference tables from the Python prototype for the C++ transient split tests.

Run from anywhere:  python plugin/tests/golden/make_transient_golden.py
Outputs (next to this script): transient_blocks.txt (stereo), transient_edges.txt (mono).

The test signals are built from closed-form tones and an LCG noise stream, so the C++ tests
make the same float32 samples (transientTestSignal / edgeTestSignal in CoreTests.cpp). Each
output line is `block channel energy dot`: per 256-sample block, the energy of the transient
part and its dot product with the input (which catches a shifted or inverted transient part).
"""
import math
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / 'proto'))
from gss.transient import split_transients  # noqa: E402

SR = 44100
BLOCK = 256


def lcg(state: int) -> tuple[int, float]:
    state = (1664525 * state + 1013904223) & 0xFFFFFFFF
    return state, state / 4294967296.0 * 2.0 - 1.0


def stereo_signal() -> np.ndarray:
    """Three steady partials, a 660 Hz pluck at 1.25 s, four noise hits (louder on the left)."""
    length, hits = 110250, (0.4, 0.9, 1.6, 2.1)
    out = np.zeros((length, 2), dtype=np.float32)
    for c in range(2):
        state = c + 1
        for i in range(length):
            state, noise = lcg(state)
            t = i / SR
            x = (0.15 * math.sin(2.0 * math.pi * 220.0 * t)
                 + 0.08 * math.sin(2.0 * math.pi * 330.0 * t + 0.3 * c)
                 + 0.05 * math.sin(2.0 * math.pi * 440.0 * t)
                 + 0.003 * noise)
            if t >= 1.25:
                x += 0.3 * math.sin(2.0 * math.pi * 660.0 * (t - 1.25)) * math.exp(-(t - 1.25) / 0.15)
            for hit in hits:
                if t >= hit:
                    x += (0.7 if c == 0 else 0.5) * noise * math.exp(-(t - hit) / 0.012)
            out[i, c] = x
    return out


def edge_signal() -> np.ndarray:
    """Mono, 1 s: a hit on the very first sample (a one-shot), 70 Hz and 330 Hz from the start,
    a second hit 50 ms before the end."""
    length = 44100
    out = np.zeros(length, dtype=np.float32)
    state = 7
    for i in range(length):
        state, noise = lcg(state)
        t = i / SR
        x = (0.2 * math.sin(2.0 * math.pi * 70.0 * t) + 0.1 * math.sin(2.0 * math.pi * 330.0 * t)
             + 0.002 * noise + 0.6 * noise * math.exp(-t / 0.015))
        if t >= 0.95:
            x += 0.5 * noise * math.exp(-(t - 0.95) / 0.01)
        out[i] = x
    return out


def write(name: str, x: np.ndarray) -> None:
    transient, _ = split_transients(x, SR)
    if x.ndim == 1:
        x, transient = x[:, None], transient[:, None]
    with open(HERE / name, 'w', encoding='ascii') as f:
        for block in range(len(x) // BLOCK):
            part = slice(block * BLOCK, (block + 1) * BLOCK)
            for c in range(x.shape[1]):
                energy = float(np.sum(transient[part, c] ** 2))
                dot = float(np.sum(transient[part, c] * x[part, c]))
                f.write(f'{block} {c} {energy:.9e} {dot:.9e}\n')


def main() -> None:
    write('transient_blocks.txt', stereo_signal().astype(np.float64))
    write('transient_edges.txt', edge_signal().astype(np.float64))


if __name__ == '__main__':
    main()
