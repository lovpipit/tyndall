import numpy as np
import pytest

from gss.scale import (
    NOTE_NAMES,
    Key,
    degree_index,
    degree_offset,
    diatonic_shift_semitones,
    freq_to_midi,
    midi_to_freq,
    parse_key,
    quantized_scale_shift,
    snap_midi,
    snap_midi_array,
)

A_MAJ = parse_key('A')


def test_parse_key():
    assert A_MAJ.pcs == (9, 11, 1, 2, 4, 6, 8)
    assert A_MAJ.triad_pcs == (9, 1, 4)
    assert parse_key('Bb', 'minor').root_pc == 10
    assert parse_key('a') == A_MAJ
    assert parse_key('C#').root_pc == 1
    assert parse_key('Db').root_pc == 1
    assert parse_key('Cb').root_pc == 11
    assert parse_key('B#').root_pc == 0


@pytest.mark.parametrize('bad', ['', 'H', 'A##', 'x', 'Ab#', '1'])
def test_parse_key_invalid(bad):
    with pytest.raises(ValueError):
        parse_key(bad)


def test_parse_key_invalid_mode():
    with pytest.raises(ValueError):
        parse_key('A', 'locrian')


def test_freq_midi_roundtrip():
    assert freq_to_midi(440.0) == pytest.approx(69.0)
    assert midi_to_freq(60) == pytest.approx(261.6256, abs=1e-3)
    f = np.array([110.0, 220.0, 523.25])
    assert np.allclose(midi_to_freq(freq_to_midi(f)), f)
    assert freq_to_midi(432.0, a4=432.0) == pytest.approx(69.0)


@pytest.mark.parametrize(
    'midi, expected',
    [(69, 69), (70, 69), (72, 73), (75, 76), (77, 76), (79, 78),
     (70.3, 71), (70.05, 69), (69.4, 69)],
)
def test_snap_midi_a_major(midi, expected):
    assert snap_midi(midi, A_MAJ) == expected


def test_snap_midi_array_matches_scalar():
    grid = np.linspace(40, 90, 2001)
    for key in (A_MAJ, parse_key('Bb', 'minor'), parse_key('C', 'lydian')):
        arr = snap_midi_array(grid, key)
        ref = np.array([snap_midi(float(v), key) for v in grid])
        assert arr.dtype.kind == 'i'
        assert np.array_equal(arr, ref)


def test_snap_midi_array_matches_scalar_other_tie():
    grid = np.concatenate([np.linspace(40, 90, 2001), np.arange(40, 90) + 0.5])
    for tie in (0.0, 5.0, 50.0):
        arr = snap_midi_array(grid, A_MAJ, tie_cents=tie)
        ref = np.array([snap_midi(float(v), A_MAJ, tie_cents=tie) for v in grid])
        assert np.array_equal(arr, ref)


def test_snap_results_are_in_key():
    grid = np.linspace(30, 100, 1000)
    out = snap_midi_array(grid, A_MAJ)
    assert set((out % 12).tolist()) <= set(A_MAJ.pcs)


def test_degree_helpers():
    assert degree_index(9, A_MAJ) == 0
    with pytest.raises(ValueError):
        degree_index(0, A_MAJ)
    assert degree_offset(7, A_MAJ) == 12
    assert degree_offset(-1, A_MAJ) == -1
    assert degree_offset(-8, A_MAJ) == -13


def test_diatonic_shift():
    pc = NOTE_NAMES.index
    assert diatonic_shift_semitones(pc('A'), 2, A_MAJ) == 4
    assert diatonic_shift_semitones(pc('B'), 2, A_MAJ) == 3
    assert diatonic_shift_semitones(pc('G#'), 1, A_MAJ) == 1
    assert diatonic_shift_semitones(pc('E'), -1, A_MAJ) == -2
    assert diatonic_shift_semitones(pc('C#'), 7, A_MAJ) == 12


def test_diatonic_shift_stays_in_key():
    for pc in A_MAJ.pcs:
        for steps in range(-9, 10):
            s = diatonic_shift_semitones(pc, steps, A_MAJ)
            assert (pc + s) % 12 in A_MAJ.pcs


def test_quantized_scale_shift():
    assert quantized_scale_shift(2, A_MAJ) == 4
    assert quantized_scale_shift(-1, A_MAJ) == -1
    assert quantized_scale_shift(-2, A_MAJ) == -3


def test_key_is_frozen():
    with pytest.raises(Exception):
        A_MAJ.root_pc = 3  # type: ignore[misc]
    assert Key(9, 'major') == A_MAJ
