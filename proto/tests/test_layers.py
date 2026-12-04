import numpy as np

from gss.layers import chroma_per_frame, grain_dominant_pc, layer_names, render_layers
from gss.measure import pitch_class_profile
from gss.scale import NOTE_NAMES, parse_key
from gss.snap import snap_to_key, snapped_signal

SR = 44100
KEY = parse_key('A')


def chord(freqs, dur=3.0, amp=0.2):
    t = np.arange(int(dur * SR)) / SR
    return sum(amp * np.sin(2 * np.pi * f * t) for f in freqs)


def test_layer_names():
    names = layer_names(KEY)
    assert [n[0] for n in names] == list(range(1, 8))
    assert [n[2] for n in names] == ['A', 'B', 'C#', 'D', 'E', 'F#', 'G#']
    assert [n[1] for n in names] == list(KEY.pcs)


def test_layers_sum_to_snapped_signal():
    rng = np.random.default_rng(5)
    x = chord([261.63, 450.0, 1000.0]) + 0.02 * rng.standard_normal(3 * SR)
    res = snap_to_key(x, SR, KEY)
    layers = render_layers(res, KEY)
    assert set(layers) == {'A', 'B', 'C#', 'D', 'E', 'F#', 'G#', 'residual'}
    total = sum(layers.values())
    ref = snapped_signal(res)
    assert np.max(np.abs(total - ref)) < 1e-4 * np.max(np.abs(ref))


def test_each_layer_holds_its_own_pitch_class():
    x = chord([220.0, 277.18, 329.63])
    res = snap_to_key(x, SR, KEY)
    layers = render_layers(res, KEY)
    total_energy = sum(float(np.sum(v ** 2)) for v in layers.values())
    for name in ('A', 'C#', 'E'):
        prof, _ = pitch_class_profile(layers[name], SR)
        assert prof[NOTE_NAMES.index(name)] >= 0.9, (name, prof)
    for name in ('B', 'D', 'F#', 'G#'):
        assert float(np.sum(layers[name] ** 2)) < 0.01 * total_energy


def test_off_key_chord_lands_in_snapped_layers():
    # C E G in A major snaps to C# E F#; the labels must follow the snapped pitches.
    res = snap_to_key(chord([261.63, 329.63, 392.00]), SR, KEY)
    layers = render_layers(res, KEY)
    total_energy = sum(float(np.sum(v ** 2)) for v in layers.values())
    for name in ('C#', 'E', 'F#'):
        prof, _ = pitch_class_profile(layers[name], SR)
        assert prof[NOTE_NAMES.index(name)] >= 0.9, (name, prof)
        assert float(np.sum(layers[name] ** 2)) > 0.2 * total_energy
    for name in ('A', 'B', 'D', 'G#'):
        assert float(np.sum(layers[name] ** 2)) < 0.01 * total_energy


def test_chroma_per_frame_finds_c_sharp():
    res = snap_to_key(chord([277.18]), SR, KEY)
    chroma = chroma_per_frame(res)
    assert chroma.shape == (res.band.shape[1], 12)
    assert chroma.sum(axis=0).argmax() == NOTE_NAMES.index('C#')


def test_grain_dominant_pc_tracks_signal_halves():
    x = np.concatenate((chord([220.0], dur=2.0), chord([329.63], dur=2.0)))
    res = snap_to_key(x, SR, KEY)
    chroma = chroma_per_frame(res)
    assert grain_dominant_pc(chroma, res.hop, 0.3 * SR, 0.3 * SR) == NOTE_NAMES.index('A')
    assert grain_dominant_pc(chroma, res.hop, 3.2 * SR, 0.3 * SR) == NOTE_NAMES.index('E')


def test_grain_dominant_pc_edge_cases():
    zeros = np.zeros((10, 12))
    assert grain_dominant_pc(zeros, 100, 0, 500) == -1

    chroma = zeros.copy()
    chroma[3, 5] = 1
    chroma[0, 2] = 1
    chroma[-1, 8] = 1
    assert grain_dominant_pc(chroma, 100, 310, 10) == 5
    assert grain_dominant_pc(chroma, 100, -1000, 10) == 2
    assert grain_dominant_pc(chroma, 100, 10000, 10) == 8
