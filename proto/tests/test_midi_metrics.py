"""Tests for the pitch-class metrics used by the MIDI demo."""
from __future__ import annotations

import numpy as np
import pytest

import gss.measure as measure_module
from gss.measure import (
    check_melody_note,
    chroma_correlation,
    diatonic_chroma_map,
    dominant_pitch_class,
    pitch_class_profile,
)
from gss.midi import Note
from gss.scale import diatonic_shift_semitones, midi_to_freq, snap_midi
from gss.shape import ShapeProgram, shape_dims
from gss.transpose import transpose_diatonic
from midi_helpers import KEY, SR, sines


def test_diatonic_chroma_map() -> None:
    chroma = np.zeros(12)
    chroma[list(KEY.triad_pcs)] = (1.0, 0.7, 0.5)
    assert np.array_equal(diatonic_chroma_map(chroma, KEY, 0), chroma)
    assert np.array_equal(diatonic_chroma_map(chroma, KEY, 7), chroma)

    a_only = np.zeros(12)
    a_only[9] = 1.0
    mapped = diatonic_chroma_map(a_only, KEY, 2)
    assert mapped[1] == 1.0
    assert np.count_nonzero(mapped) == 1


@pytest.mark.parametrize(
    'pc,expected_pc',
    [(10, 2), (5, 9)],
    ids=['a-sharp-to-d', 'f-to-a'],
)
def test_diatonic_chroma_map_out_of_key_keeps_own_offset(
    pc: int,
    expected_pc: int,
) -> None:
    chroma = np.zeros(12)
    chroma[pc] = 1.0
    folded_pc = snap_midi(60 + pc, KEY) % 12
    shift = diatonic_shift_semitones(folded_pc, 2, KEY)
    calculated_pc = (pc + shift) % 12

    mapped = diatonic_chroma_map(chroma, KEY, 2)

    assert calculated_pc == expected_pc
    assert mapped[expected_pc] == 1.0
    assert mapped.sum() == 1.0
    assert np.count_nonzero(mapped) == 1
    if pc == 10:
        assert mapped[1] == 0.0


@pytest.mark.parametrize(
    'midi,steps,expected_pc',
    [(70, 2, 2), (70, 3, 3), (65, 2, 9), (65, 3, 10)],
)
def test_diatonic_chroma_map_matches_transposition_engine(
    midi: int,
    steps: int,
    expected_pc: int,
) -> None:
    t = np.arange(round(2.0 * SR), dtype=np.float64) / SR
    tone = 0.3 * np.sin(2.0 * np.pi * float(midi_to_freq(midi)) * t)
    source = np.column_stack([tone, tone])
    heard = transpose_diatonic(source, SR, KEY, steps)
    source_chroma = pitch_class_profile(source, SR)[0]
    heard_chroma = pitch_class_profile(heard, SR)[0]
    predicted = diatonic_chroma_map(source_chroma, KEY, steps)

    assert np.argmax(heard_chroma) == np.argmax(predicted) == expected_pc
    assert chroma_correlation(predicted, heard_chroma) > 0.95


def test_diatonic_chroma_map_matches_engine_mixed_chord() -> None:
    t = np.arange(round(2.0 * SR), dtype=np.float64) / SR
    mono = sum(
        0.2 * np.sin(2.0 * np.pi * float(midi_to_freq(midi)) * t)
        for midi in (69, 70, 76)
    )
    source = np.column_stack([mono, mono])
    heard = transpose_diatonic(source, SR, KEY, 2)
    source_chroma = pitch_class_profile(source, SR)[0]
    heard_chroma = pitch_class_profile(heard, SR)[0]
    predicted = diatonic_chroma_map(source_chroma, KEY, 2)

    assert chroma_correlation(predicted, heard_chroma) > 0.95
    assert set(np.argsort(predicted)[-3:]) == set(np.argsort(heard_chroma)[-3:])


def test_chroma_correlation_constant_is_zero() -> None:
    assert chroma_correlation(np.ones(12), np.arange(12)) == 0.0
    assert chroma_correlation(np.zeros(12), np.zeros(12)) == 0.0
    nearly_constant = np.ones(12) + 1e-14 * np.arange(12)
    assert chroma_correlation(nearly_constant, np.arange(12)) == 0.0


def test_check_melody_note_synthetic_transposition() -> None:
    source = np.column_stack(
        [
            sines((220.0, 277.18, 329.63), 1.0, (0.3, 0.25, 0.2)),
            sines(
                (220.0, 277.18, 329.63),
                1.0,
                (0.2, 0.3, 0.25),
                (0.2, -0.3, 0.5),
            ),
        ]
    )
    heard = transpose_diatonic(source, SR, KEY, 2)
    result = check_melody_note(
        source,
        heard,
        SR,
        KEY,
        ShapeProgram(start_s=0.2, speed=1.0, spray_s=0.0),
        Note(0.0, 0.5, 61),
        2,
        0.5,
    )
    assert result['best_steps'] is not None
    assert int(result['best_steps']) % 7 == 2
    assert result['match'] is True
    assert float(result['corr']) > 0.9


@pytest.mark.parametrize(
    's,start_s',
    [(0.0, 1.0), (0.5, 1.0), (1.0, 1.0), (1.0, 0.0)],
    ids=['time', 'hybrid', 'spectral', 'clipped'],
)
def test_check_melody_note_source_span(
    monkeypatch: pytest.MonkeyPatch,
    s: float,
    start_s: float,
) -> None:
    mono = sines((220.0, 277.18, 329.63), 3.0)
    source = np.column_stack([mono, mono])
    heard = source.copy()
    calls: list[np.ndarray] = []
    real = measure_module.pitch_class_profile

    def recorder(
        x: np.ndarray,
        sr: int,
        *args: object,
        **kwargs: object,
    ) -> tuple[np.ndarray, float]:
        calls.append(np.array(x, copy=True))
        return real(x, sr, *args, **kwargs)

    monkeypatch.setattr(measure_module, 'pitch_class_profile', recorder)
    check_melody_note(
        source,
        heard,
        SR,
        KEY,
        ShapeProgram(start_s=start_s, speed=1.0, spray_s=0.1),
        Note(0.0, 0.6, 61),
        2,
        s,
    )

    lo = max(
        0,
        round((start_s + 0.3 - 0.1 - shape_dims(s)[0] / 1000.0) * SR),
    )
    hi = round((start_s + 0.6 + 0.1) * SR)
    assert len(calls) == 2
    assert np.array_equal(calls[0], source[lo:hi])
    assert np.array_equal(calls[1], heard[round(0.3 * SR):round(0.6 * SR)])


@pytest.mark.parametrize(
    'signal,expected',
    [
        (sines((440.0,)), 9),
        (sines((300.0, 440.0), amps=(0.1, 0.3)), 9),
        (np.zeros(2 * SR), -1),
        (np.column_stack([sines((440.0,)), 0.5 * sines((440.0,))]), 9),
    ],
    ids=['a4', 'louder-a4', 'silence', 'stereo'],
)
def test_dominant_pitch_class(signal: np.ndarray, expected: int) -> None:
    assert dominant_pitch_class(signal, SR) == expected
