"""Behavioural tests for polyphonic MIDI rendering."""
from __future__ import annotations

import numpy as np
import pytest

from gss.curves import Curve, PlayheadCurves
from gss.measure import out_of_key_ratio, pitch_class_profile
from gss.midi import Note, VoiceParams, render_midi
from midi_helpers import (
    KEY,
    PROG,
    SR,
    make_midi_material,
    onset_energy_ratio,
    rms,
)


ONSET_MIN_RATIO = 0.1
ONSET_MIN_FRACTION = 0.9
ONSET_POOLED_MIN = 0.7


@pytest.fixture(scope='module')
def midi_material() -> np.ndarray:
    return make_midi_material()


def render_onset_signals(
    midi_material: np.ndarray,
    shape: float,
    seeds: range,
) -> list[np.ndarray]:
    note = Note(0.5, 0.6, 61)
    out_len = round(2.0 * SR)
    cache: dict = {}
    voice = VoiceParams(attack_s=0.0)
    signals = []
    for seed in seeds:
        y = render_midi(
            [note], [midi_material], SR, KEY, 57, shape, PROG, seed,
            out_len, voice, cache=cache,
        )
        start = round(note.start_s * SR)
        assert np.array_equal(y[:start], np.zeros_like(y[:start]))
        signals.append(y)
    return signals


def pooled_onset_ratio(signals: list[np.ndarray], start_s: float) -> float:
    start = round(start_s * SR)
    early_end = start + round(0.03 * SR)
    steady_start = start + round(0.2 * SR)
    steady_end = start + round(0.5 * SR)
    early_energy_total = np.float64(0.0)
    steady_energy_total = np.float64(0.0)
    early_sample_count_total = 0
    steady_sample_count_total = 0
    for signal in signals:
        early = np.asarray(signal[start:early_end], dtype=np.float64)
        steady = np.asarray(signal[steady_start:steady_end], dtype=np.float64)
        early_energy_total += np.sum(early ** 2, dtype=np.float64)
        steady_energy_total += np.sum(steady ** 2, dtype=np.float64)
        early_sample_count_total += early.size
        steady_sample_count_total += steady.size
    early_mean = early_energy_total / early_sample_count_total
    steady_mean = steady_energy_total / steady_sample_count_total
    return float(early_mean / steady_mean)


# With onset pre-roll the pooled ratios are about 0.93 / 1.21 / 0.93 for these
# seed counts; with pre-roll disabled they fall to 0.50 / 0.08 / 0.004, so 0.7
# separates the two with margin on both sides (unlike the old per-seed criterion).
@pytest.mark.parametrize(
    'shape,n_seeds',
    [(0.0, 200), (0.25, 40), (0.4, 40)],
)
def test_render_midi_onset_time_engine_pooled(
    midi_material: np.ndarray,
    shape: float,
    n_seeds: int,
) -> None:
    signals = render_onset_signals(midi_material, shape, range(n_seeds))
    assert pooled_onset_ratio(signals, 0.5) >= ONSET_POOLED_MIN


# These are spectral-engine onset guards only: they pass with and without onset
# pre-roll, so they do not guard it; the pooled test above is the pre-roll guard.
@pytest.mark.parametrize('shape', (0.5, 1.0))
def test_render_midi_onset_spectral_engine_guard(
    midi_material: np.ndarray,
    shape: float,
) -> None:
    note = Note(0.5, 0.6, 61)
    signals = render_onset_signals(midi_material, shape, range(12))
    ratios = [onset_energy_ratio(y, note.start_s) for y in signals]
    passing = sum(ratio >= ONSET_MIN_RATIO for ratio in ratios)
    assert passing / len(ratios) >= ONSET_MIN_FRACTION


def test_render_midi_gap_and_second_onset(midi_material: np.ndarray) -> None:
    notes = [Note(0.2, 0.3, 57), Note(1.0, 0.4, 61)]
    voice = VoiceParams(release_s=0.3)
    y = render_midi(
        notes, [midi_material], SR, KEY, 57, 0.5, PROG, 9,
        round(1.8 * SR), voice,
    )
    gap = y[round(0.8 * SR):round(1.0 * SR)]
    assert np.array_equal(gap, np.zeros_like(gap))
    assert onset_energy_ratio(y, 1.0) >= 0.01


def test_render_midi_release(midi_material: np.ndarray) -> None:
    note = Note(0.2, 0.5, 57)
    voice = VoiceParams(release_s=0.4)
    y = render_midi(
        [note], [midi_material], SR, KEY, 57, 0.5, PROG, 5,
        round(1.3 * SR), voice,
    )
    sustain = rms(y[round(0.35 * SR):round(0.65 * SR)])
    middle_release = rms(y[round(0.75 * SR):round(0.85 * SR)])
    after = y[round(1.1 * SR):round(1.2 * SR)]
    assert 20.0 * np.log10((rms(after) + 1e-300) / sustain) < -40.0
    assert 20.0 * np.log10(middle_release / sustain) > -20.0
    assert np.array_equal(y[round(1.1 * SR):], np.zeros_like(y[round(1.1 * SR):]))


def test_render_midi_polyphony_is_additive(midi_material: np.ndarray) -> None:
    n0 = Note(0.2, 0.5, 57)
    n1 = Note(0.4, 0.5, 64)
    far = Note(10.0, 0.5, 57)
    out_len = round(1.5 * SR)
    cache: dict = {}

    def render(notes: list[Note]) -> np.ndarray:
        return render_midi(
            notes, [midi_material], SR, KEY, 57, 0.5, PROG, 13,
            out_len, cache=cache,
        )

    mix = render([n0, n1])
    a = render([n0, far])
    b = render([far, n1])
    assert np.max(np.abs(mix - (a + b))) < 1e-9
    assert rms(a) > 0.0 and rms(b) > 0.0


def test_render_midi_diatonic_chromatic_contrast(
    midi_material: np.ndarray,
) -> None:
    chord_midis = (
        (57, 61, 64),
        (54, 57, 61),
        (50, 54, 57),
        (52, 56, 59),
    )
    notes = [
        Note(0.8 * chord_index, 0.7, note)
        for chord_index, chord in enumerate(chord_midis)
        for note in chord
    ]
    out_len = round(3.6 * SR)
    diatonic = render_midi(
        notes, [midi_material], SR, KEY, 57, 0.5, PROG, 17, out_len
    )
    chromatic = render_midi(
        notes,
        [midi_material],
        SR,
        KEY,
        57,
        0.5,
        PROG,
        17,
        out_len,
        VoiceParams(mode='chromatic'),
    )
    diatonic_ratio = out_of_key_ratio(pitch_class_profile(diatonic, SR)[0], KEY)
    chromatic_ratio = out_of_key_ratio(pitch_class_profile(chromatic, SR)[0], KEY)
    assert diatonic_ratio < 0.03
    assert chromatic_ratio > 0.10


def test_render_midi_velocity(midi_material: np.ndarray) -> None:
    note127 = Note(0.1, 0.4, 61, velocity=127)
    note64 = Note(0.1, 0.4, 61, velocity=64)
    out_len = round(1.1 * SR)
    cache: dict = {}

    def render(note: Note, depth: float) -> np.ndarray:
        return render_midi(
            [note], [midi_material], SR, KEY, 57, 0.5, PROG, 23,
            out_len, VoiceParams(velocity_depth=depth), cache=cache,
        )

    y127 = render(note127, 0.5)
    y64 = render(note64, 0.5)
    factor = 1.0 - 0.5 * (1.0 - 64.0 / 127.0)
    np.testing.assert_allclose(
        y64, y127 * factor, rtol=0.0, atol=1e-12 * np.max(np.abs(y127))
    )
    np.testing.assert_allclose(
        render(note64, 0.0), render(note127, 0.0), rtol=0.0,
        atol=1e-12 * np.max(np.abs(y127)),
    )


def test_render_midi_attack(midi_material: np.ndarray) -> None:
    note = Note(0.1, 0.5, 57)
    out_len = round(1.2 * SR)
    cache: dict = {}
    attacked = render_midi(
        [note], [midi_material], SR, KEY, 57, 0.5, PROG, 25,
        out_len, VoiceParams(attack_s=0.02), cache=cache,
    )
    immediate = render_midi(
        [note], [midi_material], SR, KEY, 57, 0.5, PROG, 25,
        out_len, VoiceParams(attack_s=0.0), cache=cache,
    )
    a = round(note.start_s * SR)
    indices = np.arange(1000)
    envelope = np.minimum(1.0, indices / round(0.02 * SR))
    peak = np.max(np.abs(immediate))
    np.testing.assert_allclose(
        attacked[a:a + 1000],
        immediate[a:a + 1000] * envelope[:, None],
        rtol=0.0,
        atol=1e-12 * peak,
    )


def test_render_midi_linked_stereo(midi_material: np.ndarray) -> None:
    left_only = midi_material.copy()
    left_only[:, 1] = 0.0
    y = render_midi(
        [Note(0.1, 0.5, 61)], [left_only], SR, KEY, 57, 0.5, PROG,
        27, round(1.2 * SR),
    )
    relative_db = 10.0 * np.log10(
        (np.sum(y[:, 1] ** 2) + 1e-300) / (np.sum(y[:, 0] ** 2) + 1e-300)
    )
    assert relative_db < -40.0


def test_render_midi_input_contracts(midi_material: np.ndarray) -> None:
    out_len = round(0.7 * SR)
    note = Note(0.0, 0.2, 57)
    mono = midi_material[:, 0]
    y = render_midi([note], [mono], SR, KEY, 57, 0.5, PROG, 29, out_len)
    assert y.shape == (out_len, 2)
    assert y.dtype == np.float64
    assert np.any(y != 0.0)
    empty = render_midi([], [mono], SR, KEY, 57, 0.5, PROG, 29, out_len)
    assert np.array_equal(empty, np.zeros_like(empty))
    beyond = render_midi(
        [Note(10.0, 0.2, 57)], [mono], SR, KEY, 57, 0.5, PROG, 29,
        out_len,
    )
    assert np.array_equal(beyond, np.zeros_like(beyond))
    with pytest.raises(ValueError):
        render_midi(
            [note], [mono], SR, KEY, 57, 0.5, PROG, 29, out_len,
            VoiceParams(mode='semitone'),
        )
    with pytest.raises(ValueError):
        render_midi(
            [note], [mono, mono[:-1]], SR, KEY, 57, 0.5, PROG, 29,
            out_len,
        )
    with pytest.raises(ValueError, match='all layers must have the same length'):
        render_midi(
            [], [mono, mono[:-1]], SR, KEY, 57, 0.5, PROG, 29, out_len
        )
    clipped_left = render_midi(
        [Note(-0.1, 0.3, 57)], [mono], SR, KEY, 57, 0.5, PROG, 29,
        out_len,
    )
    clipped_right = render_midi(
        [Note(0.5, 0.5, 57)], [mono], SR, KEY, 57, 0.5, PROG, 29,
        out_len,
    )
    assert clipped_left.shape == clipped_right.shape == (out_len, 2)
    assert np.all(np.isfinite(clipped_left)) and np.all(np.isfinite(clipped_right))


def test_render_midi_layer_curve_crop(midi_material: np.ndarray) -> None:
    layers = [midi_material, 0.5 * midi_material]
    curves = PlayheadCurves(offset=Curve(tilt=0.75))
    out_len = round(0.8 * SR)
    y = render_midi(
        [Note(0.1, 0.3, 61)], layers, SR, KEY, 57, 0.5, PROG, 31,
        out_len, layer_curves=curves,
    )
    assert y.shape == (out_len, 2)
    assert np.all(np.isfinite(y))
    assert np.any(y != 0.0)
