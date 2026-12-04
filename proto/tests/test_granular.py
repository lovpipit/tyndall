import hashlib

import numpy as np
import pytest

from gss.granular import (GrainParams, cloud_layered, cloud_naive,
                          cloud_pitch_aware, cloud_timbre_layers,
                          cloud_whole_octave, granulate, timbre_layer_params)
from gss.layers import chroma_per_frame
from gss.measure import (dominant_out_of_key_ratio, out_of_key_ratio,
                         pitch_class_profile)
from gss.scale import NOTE_NAMES, midi_to_freq, parse_key
from gss.snap import snap_to_key, snapped_signal

SR = 44100
KEY = parse_key('A')
DUR = 6.0
N = int(DUR * SR)


def tones(freqs, amp=0.3):
    t = np.arange(N) / SR
    return sum(amp * np.sin(2 * np.pi * f * t) for f in freqs)


def test_same_seed_is_identical_and_seeds_differ():
    layer = {NOTE_NAMES.index('A'): tones([220.0, 440.0])}
    p = GrainParams(harmony_steps=(2, 4))
    a = cloud_layered(layer, tones([300.0]), SR, KEY, N, p, seed=7)
    b = cloud_layered(layer, tones([300.0]), SR, KEY, N, p, seed=7)
    c = cloud_layered(layer, tones([300.0]), SR, KEY, N, p, seed=8)
    assert np.array_equal(a, b)
    assert not np.array_equal(a, c)
    n1 = cloud_naive(tones([220.0]), SR, KEY, N, p, seed=3)
    n2 = cloud_naive(tones([220.0]), SR, KEY, N, p, seed=3)
    assert np.array_equal(n1, n2)


def test_output_shape_and_finite():
    p = GrainParams(harmony_steps=(2, 4))
    src = tones([220.0, 277.18, 329.63])
    for out_len in (N, N // 2, 12345):
        for out in (
            cloud_naive(src, SR, KEY, out_len, p, seed=1),
            cloud_layered({9: src}, src, SR, KEY, out_len, p, seed=1),
        ):
            assert out.shape == (out_len, 2)
            assert np.all(np.isfinite(out))
            assert np.max(np.abs(out)) > 0


def test_a_only_layer_stays_in_key():
    p = GrainParams(degree_jitter=3, octave_prob=0.2)
    out = cloud_layered({NOTE_NAMES.index('A'): tones([220.0, 440.0])},
                        None, SR, KEY, N, p, seed=11)
    prof, _ = pitch_class_profile(out, SR)
    assert out_of_key_ratio(prof, KEY) < 0.03


def test_naive_chord_leaves_the_key():
    p = GrainParams(degree_jitter=2)
    out = cloud_naive(tones([220.0, 277.18, 329.63]), SR, KEY, N, p, seed=11)
    prof, _ = pitch_class_profile(out, SR)
    assert out_of_key_ratio(prof, KEY) > 0.10


def test_granulate_unity_transposition_keeps_pitch():
    p = GrainParams(density=40.0, pos_jitter_s=0.0, octave_prob=0.0)
    out = granulate(tones([440.0]), SR, N, lambda r: [0], p, np.random.default_rng(0))
    prof, _ = pitch_class_profile(out, SR)
    assert prof[NOTE_NAMES.index('A')] > 0.95


def test_harmony_adds_diatonic_triad():
    p = GrainParams(degree_jitter=0, octave_prob=0.0, harmony_steps=(2, 4), density=20.0)
    out = cloud_layered({NOTE_NAMES.index('A'): tones([220.0])}, None, SR, KEY, N, p, seed=2)
    prof, _ = pitch_class_profile(out, SR)
    assert prof[NOTE_NAMES.index('C#')] > 0.1 and prof[NOTE_NAMES.index('E')] > 0.1
    assert out_of_key_ratio(prof, KEY) < 0.08


def test_non_root_layer_stays_in_key():
    # For the root layer diatonic and scale-quantized shifts coincide; E and B tell them apart.
    p = GrainParams(degree_jitter=3, octave_prob=0.2)
    # Mid-register tones: 120 ms grain sidebands of low notes spill into neighbouring semitones.
    for name, freqs in (('E', [329.63, 659.26]), ('B', [493.88, 987.77])):
        out = cloud_layered({NOTE_NAMES.index(name): tones(freqs)}, None, SR, KEY, N, p, seed=11)
        prof, _ = pitch_class_profile(out, SR)
        assert out_of_key_ratio(prof, KEY) < 0.03, name


def test_non_root_layer_harmony_stays_in_key():
    p = GrainParams(harmony_steps=(2, 4))
    out = cloud_layered({NOTE_NAMES.index('B'): tones([493.88, 987.77])}, None, SR, KEY, N, p,
                        seed=11)
    prof, _ = pitch_class_profile(out, SR)
    assert out_of_key_ratio(prof, KEY) < 0.03


def test_short_source_does_not_hold_last_sample():
    src = np.sin(2 * np.pi * 440.0 * np.arange(500) / SR)
    p = GrainParams(degree_jitter=0, octave_prob=1.0, density=50.0)
    out = cloud_layered({NOTE_NAMES.index('A'): src}, None, SR, KEY, SR, p, seed=2)
    assert np.all(np.isfinite(out))
    assert abs(float(np.mean(out))) < 1e-3


def _digest(a: np.ndarray) -> str:
    return hashlib.sha256(np.ascontiguousarray(a).tobytes()).hexdigest()


def test_existing_clouds_are_bit_identical_to_pre_pos_semis_fn_outputs():
    n = 2 * SR
    layers = {9: tones([220.0, 440.0])[:n], 4: tones([329.63, 659.26])[:n],
              1: tones([277.18])[:n]}
    noise = tones([300.0])[:n]
    harm = GrainParams(harmony_steps=(2, 4))
    plain = GrainParams()
    src = tones([220.0, 277.18, 329.63])[:n]
    assert _digest(cloud_layered(layers, noise, SR, KEY, n, harm, 7)) == (
        '989154f4cf857b1026ead18c6a2c5da661fc2e44bbdf4f94f63dff67b135dfba')
    assert _digest(cloud_layered(layers, None, SR, KEY, n, plain, 3)) == (
        '4f48a396f76b5aa023c81c1aa1b99734b9c191b788166142ae116822745adeb1')
    assert _digest(cloud_naive(src, SR, KEY, n, harm, 5)) == (
        '4672addae6291775f0383caa186d734bfe055b36c1dfd954d8f33653e97ea5c0')
    assert _digest(cloud_naive(src, SR, KEY, 12345, plain, 11)) == (
        '93d4873db19bc804d63a09e025eef2dcf1ae8aa7f81b4249fc4619b38bbbdee7')


def test_whole_octave_stays_in_key_and_is_identical_for_same_seed():
    src = tones([220.0, 277.18, 329.63])
    params = GrainParams(octave_prob=0.5)
    a = cloud_whole_octave(src, SR, N, params, seed=5)
    b = cloud_whole_octave(src, SR, N, params, seed=5)
    profile, _ = pitch_class_profile(a, SR)
    assert out_of_key_ratio(profile, KEY) < 0.03
    assert np.array_equal(a, b)


def _harmonic_melody() -> np.ndarray:
    note_len = int(0.6 * SR)
    t = np.arange(note_len) / SR
    fade_len = int(0.01 * SR)
    envelope = np.ones(note_len)
    envelope[:fade_len] = np.linspace(0.0, 1.0, fade_len, endpoint=False)
    envelope[-fade_len:] = np.linspace(1.0, 0.0, fade_len, endpoint=False)
    notes = []
    for midi, n_harmonics in zip(
        (57, 61, 64, 59, 62, 66, 56), (1, 2, 3, 4, 2, 3, 1)
    ):
        freq = float(midi_to_freq(midi))
        note = sum(
            0.25 / h * np.sin(2.0 * np.pi * freq * h * t)
            for h in range(1, n_harmonics + 1)
        )
        notes.append(note * envelope)
    return np.concatenate(notes)


def test_pitch_aware_melody_stays_dominantly_in_key_while_naive_does_not():
    melody = _harmonic_melody()
    res = snap_to_key(melody, SR, KEY)
    src = snapped_signal(res)
    chroma = chroma_per_frame(res)
    params = GrainParams()
    aware = cloud_pitch_aware(
        src, chroma, res.hop, SR, KEY, len(src), params, seed=13
    )
    naive = cloud_naive(src, SR, KEY, len(src), params, seed=13)
    assert aware.shape == (len(src), 2)
    assert np.all(np.isfinite(aware))
    assert dominant_out_of_key_ratio(aware, SR, KEY) < 0.05
    assert dominant_out_of_key_ratio(naive, SR, KEY) > 0.15


def test_timbre_layers_shape_finite_non_silent_and_seeded():
    out_len = SR
    layers = [tones([220.0])[:out_len], tones([440.0])[:out_len],
              tones([880.0])[:out_len]]
    params = timbre_layer_params(3)
    a = cloud_timbre_layers(layers, SR, out_len, params, seed=7)
    b = cloud_timbre_layers(layers, SR, out_len, params, seed=7)
    c = cloud_timbre_layers(layers, SR, out_len, params, seed=8)
    assert a.shape == (out_len, 2)
    assert np.all(np.isfinite(a))
    assert np.max(np.abs(a)) > 0
    assert np.array_equal(a, b)
    assert not np.array_equal(a, c)
    with pytest.raises(ValueError):
        cloud_timbre_layers(layers, SR, out_len, params[:2], seed=7)


def test_timbre_layer_params_follow_centroid_order_and_preserve_base():
    base = GrainParams(gain=0.5, octave_prob=0.3)
    params = timbre_layer_params(6, base)
    grain_ms = [p.grain_ms for p in params]
    assert all(a > b for a, b in zip(grain_ms, grain_ms[1:]))
    assert grain_ms[0] == 200.0
    assert grain_ms[-1] == pytest.approx(60.0)
    for p in params:
        assert p.density == pytest.approx(1.5 / (p.grain_ms / 1000.0))
        for name in GrainParams.__dataclass_fields__:
            if name not in ('grain_ms', 'density'):
                assert getattr(p, name) == getattr(base, name)
    single = timbre_layer_params(1, base)
    assert len(single) == 1
    assert single[0].grain_ms == 200.0


def test_position_semis_callback_preserves_no_draw_path_and_gets_grain_data():
    src = tones([440.0])[:SR]
    params = GrainParams(density=12.0)
    plain_calls = []
    pos_calls = []

    def semis_fn(rng: np.random.Generator) -> list[int]:
        plain_calls.append(rng)
        return [0]

    def pos_semis_fn(
        rng: np.random.Generator, base: float, length: int
    ) -> list[int]:
        pos_calls.append((rng, base, length))
        return [0]

    plain = granulate(
        src, SR, SR, semis_fn, params, np.random.default_rng(23)
    )
    positioned = granulate(
        src, SR, SR, lambda r: [0], params, np.random.default_rng(23),
        pos_semis_fn
    )
    assert np.array_equal(plain, positioned)
    assert len(pos_calls) == len(plain_calls)
    assert len(pos_calls) > 0
    assert all(isinstance(rng, np.random.Generator) for rng, _, _ in pos_calls)
    assert all(isinstance(base, float) for _, base, _ in pos_calls)
    assert all(isinstance(length, int) and length >= 2 for _, _, length in pos_calls)
