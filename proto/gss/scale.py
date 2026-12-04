"""Keys, modes and pitch helpers."""
from __future__ import annotations

import math
from dataclasses import dataclass

import numpy as np

NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']

MODES: dict[str, tuple[int, ...]] = {
    'major': (0, 2, 4, 5, 7, 9, 11),
    'minor': (0, 2, 3, 5, 7, 8, 10),
    'dorian': (0, 2, 3, 5, 7, 9, 10),
    'phrygian': (0, 1, 3, 5, 7, 8, 10),
    'lydian': (0, 2, 4, 6, 7, 9, 11),
    'mixolydian': (0, 2, 4, 5, 7, 9, 10),
}

_LETTER_PC = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}


@dataclass(frozen=True)
class Key:
    """A tonic pitch class and a mode name."""

    root_pc: int
    mode: str

    @property
    def intervals(self) -> tuple[int, ...]:
        return MODES[self.mode]

    @property
    def pcs(self) -> tuple[int, ...]:
        return tuple((self.root_pc + i) % 12 for i in self.intervals)

    @property
    def triad_pcs(self) -> tuple[int, ...]:
        p = self.pcs
        return (p[0], p[2], p[4])


def parse_key(name: str, mode: str = 'major') -> Key:
    """Parse a tonic such as 'A', 'c#', 'Db', 'Bb' into a Key."""
    if not isinstance(name, str):
        raise ValueError(f'invalid key name: {name!r}')
    s = name.strip()
    if not s or s[0].upper() not in _LETTER_PC:
        raise ValueError(f'invalid key name: {name!r}')
    pc = _LETTER_PC[s[0].upper()]
    acc = s[1:]
    if acc in ('#', '♯'):
        pc += 1
    elif acc in ('b', '♭'):
        pc -= 1
    elif acc != '':
        raise ValueError(f'invalid key name: {name!r}')
    m = mode.strip().lower() if isinstance(mode, str) else mode
    if m not in MODES:
        raise ValueError(f'unknown mode: {mode!r}')
    return Key(pc % 12, m)


def freq_to_midi(f, a4: float = 440.0):
    """Frequency in Hz to fractional MIDI note number (scalar or ndarray)."""
    return 69.0 + 12.0 * np.log2(np.asarray(f, dtype=np.float64) / a4)


def midi_to_freq(m, a4: float = 440.0):
    """MIDI note number to frequency in Hz (scalar or ndarray)."""
    return a4 * 2.0 ** ((np.asarray(m, dtype=np.float64) - 69.0) / 12.0)


def snap_midi(midi: float, key: Key, tie_cents: float = 20.0) -> int:
    """Snap a fractional MIDI note to the nearest in-key integer note."""
    midi = float(midi)
    inkey = set(key.pcs)
    triad = set(key.triad_pcs)
    lo = math.floor(midi)
    while lo % 12 not in inkey:
        lo -= 1
    hi = math.ceil(midi)
    while hi % 12 not in inkey:
        hi += 1
    if lo == hi:
        return lo
    d_lo = midi - lo
    d_hi = hi - midi
    if abs(d_lo - d_hi) * 100.0 <= tie_cents:
        lo_t = (lo % 12) in triad
        hi_t = (hi % 12) in triad
        return hi if (hi_t and not lo_t) else lo
    return lo if d_lo < d_hi else hi


def _snap_tables(key: Key) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    inkey = set(key.pcs)
    down = np.zeros(12, dtype=np.int64)
    up = np.zeros(12, dtype=np.int64)
    for pc in range(12):
        d = 0
        while (pc - d) % 12 not in inkey:
            d += 1
        down[pc] = d
        u = 0
        while (pc + u) % 12 not in inkey:
            u += 1
        up[pc] = u
    triad = np.zeros(12, dtype=bool)
    triad[list(key.triad_pcs)] = True
    return down, up, triad


def snap_midi_array(midi: np.ndarray, key: Key, tie_cents: float = 20.0) -> np.ndarray:
    """Vectorized snap_midi with identical semantics."""
    m = np.asarray(midi, dtype=np.float64)
    down, up, triad = _snap_tables(key)
    fl = np.floor(m).astype(np.int64)
    ce = np.ceil(m).astype(np.int64)
    lo = fl - down[fl % 12]
    hi = ce + up[ce % 12]
    d_lo = m - lo
    d_hi = hi - m
    tie = np.abs(d_lo - d_hi) * 100.0 <= tie_cents
    lo_t = triad[lo % 12]
    hi_t = triad[hi % 12]
    tie_pick = np.where(hi_t & ~lo_t, hi, lo)
    near = np.where(d_lo < d_hi, lo, hi)
    out = np.where(tie, tie_pick, near)
    return np.where(lo == hi, lo, out)


def degree_index(pc: int, key: Key) -> int:
    """Scale degree (0-based) of a pitch class; ValueError if not in key."""
    try:
        return key.pcs.index(pc % 12)
    except ValueError:
        raise ValueError(f'pitch class {pc} is not in key') from None


def degree_offset(deg: int, key: Key) -> int:
    """Semitones above the root for any integer scale degree."""
    return 12 * (deg // 7) + key.intervals[deg % 7]


def diatonic_shift_semitones(src_pc: int, steps: int, key: Key) -> int:
    """Semitone shift that moves src_pc by a number of diatonic steps."""
    d = degree_index(src_pc, key)
    return degree_offset(d + steps, key) - degree_offset(d, key)


def quantized_scale_shift(steps: int, key: Key) -> int:
    """Semitone shift of the given number of scale degrees from the root."""
    return degree_offset(steps, key)
