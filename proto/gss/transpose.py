"""Linked spectral transposition for MIDI-controlled playback."""
from __future__ import annotations

from collections.abc import Callable

import numpy as np

from .scale import Key, diatonic_shift_semitones, snap_midi
from .snap import (
    SnapConfig,
    snap_to_key,
    snap_to_key_stereo,
    snapped_signal,
    snapped_signal_stereo,
)


def midi_to_scale_steps(
    note: float, root_midi: int, key: Key, tie_cents: float = 20.0
) -> int:
    """Return the signed diatonic distance from a folded root to a folded note."""
    folded_note = snap_midi(note, key, tie_cents)
    folded_root = snap_midi(root_midi, key, tie_cents)
    note_delta = folded_note - key.root_pc
    root_delta = folded_root - key.root_pc
    note_degree = 7 * (note_delta // 12) + key.intervals.index(note_delta % 12)
    root_degree = 7 * (root_delta // 12) + key.intervals.index(root_delta % 12)
    return int(note_degree - root_degree)


def _transpose(
    x: np.ndarray,
    sr: int,
    key: Key,
    n_fft: int,
    hop: int,
    extra_semitones_fn: Callable[[np.ndarray], np.ndarray],
) -> np.ndarray:
    """Transpose mono or linked-stereo audio through the snap core."""
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim == 1:
        stereo = False
    elif signal.ndim == 2 and signal.shape[1] == 2:
        stereo = True
    else:
        raise ValueError('x must have shape (n,) or (n, 2)')
    if len(signal) == 0:
        return signal.copy()
    cfg = SnapConfig(
        n_fft=n_fft,
        hop=hop,
        fmin=30.0,
        fmax=0.45 * sr,
        strength=0.0,
    )
    if stereo:
        result = snap_to_key_stereo(
            signal, sr, key, cfg, extra_semitones_fn, want_labels=False
        )
        return snapped_signal_stereo(result)
    result = snap_to_key(
        signal, sr, key, cfg, extra_semitones_fn, want_labels=False
    )
    return snapped_signal(result)


def transpose_diatonic(
    x: np.ndarray,
    sr: int,
    key: Key,
    steps: int,
    n_fft: int = 16384,
    hop: int = 2048,
) -> np.ndarray:
    """Move every detected partial by the same number of scale steps."""
    lut = np.empty(12, dtype=np.int64)
    in_key = set(key.pcs)
    for pc in range(12):
        folded = pc if pc in in_key else snap_midi(60 + pc, key) % 12
        lut[pc] = diatonic_shift_semitones(folded, steps, key)

    def extra_semitones(t_in: np.ndarray) -> np.ndarray:
        return lut[t_in % 12]

    return _transpose(x, sr, key, n_fft, hop, extra_semitones)


def transpose_chromatic(
    x: np.ndarray,
    sr: int,
    semitones: int,
    n_fft: int = 16384,
    hop: int = 2048,
) -> np.ndarray:
    """Move every detected partial by a fixed whole number of semitones."""
    if semitones != int(semitones):
        raise ValueError('use transpose_semitones for fractional shifts')

    def extra_semitones(t_in: np.ndarray) -> np.ndarray:
        return np.full_like(t_in, semitones)

    return _transpose(x, sr, Key(0, 'major'), n_fft, hop, extra_semitones)


def transpose_semitones(
    x: np.ndarray,
    sr: int,
    semitones: float,
    n_fft: int = 16384,
    hop: int = 2048,
) -> np.ndarray:
    """Move every detected partial by a possibly fractional number of semitones.

    For unpitched parts (noise, transients), which have no note name to follow.
    """
    if not np.isfinite(semitones):
        raise ValueError('semitones must be finite')

    def extra_semitones(t_in: np.ndarray) -> np.ndarray:
        return np.full(t_in.shape, float(semitones), dtype=np.float64)

    return _transpose(x, sr, Key(0, 'major'), n_fft, hop, extra_semitones)
