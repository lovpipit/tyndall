"""Cache, crop-window, and makeup-gain tests for MIDI rendering."""
from __future__ import annotations

import warnings
from dataclasses import replace

import numpy as np
import pytest

import gss.midi as midi_module
from gss.curves import Curve, PlayheadCurves
from gss.midi import Note, VoiceParams, _fingerprint, render_midi
from gss.scale import parse_key
from gss.shape import ShapeProgram, shape_render
from gss.stft import stft
from gss.transpose import midi_to_scale_steps, transpose_diatonic
from midi_helpers import (
    KEY,
    KEY_CM,
    PROG,
    SR,
    make_midi_material,
    rms,
    sines,
    time_varying_stereo,
)


@pytest.fixture(scope='module')
def midi_material() -> np.ndarray:
    return make_midi_material()


def magnitude_error(a: np.ndarray, b: np.ndarray) -> float:
    """Return relative stereo STFT-magnitude error."""
    numerator = 0.0
    denominator = 0.0
    for channel in range(2):
        magnitude_a = np.abs(stft(a[:, channel], 4096, 1024))
        magnitude_b = np.abs(stft(b[:, channel], 4096, 1024))
        numerator += float(
            np.sum((magnitude_a - magnitude_b) ** 2, dtype=np.float64)
        )
        denominator += float(np.sum(magnitude_b ** 2, dtype=np.float64))
    return float(np.sqrt(numerator / denominator))


def test_fingerprint_changes_with_any_sample() -> None:
    a = 0.1 * np.random.default_rng(0).standard_normal((20 * SR, 2))
    assert _fingerprint(a) == _fingerprint(a.copy())

    random_indices = np.random.default_rng(1).integers(0, len(a), 20)
    indices = [
        0,
        1,
        300031,
        300100,
        300180,
        441000,
        len(a) - 1,
        *random_indices,
    ]
    for index in indices:
        b = a.copy()
        b[index, 0] += 1e-9
        assert _fingerprint(b) != _fingerprint(a)

    assert _fingerprint(a.astype(np.float32)) != _fingerprint(a)
    assert _fingerprint(a.reshape(-1, 4)) != _fingerprint(a)
    assert isinstance(_fingerprint(np.zeros((0, 2))), str)


def test_render_midi_transposition_cache(monkeypatch) -> None:
    source = sines((220.0, 277.18, 329.63), 12.0, (0.2, 0.2, 0.2))
    stereo = np.column_stack([source, 0.7 * source])
    layers = [stereo, 0.4 * stereo]
    notes = [
        Note(0.0, 0.1, 61),
        Note(0.0, 0.1, 61),
        Note(0.0, 0.1, 61),
        Note(0.0, 0.1, 64),
        Note(0.0, 0.1, 57),
    ]
    voice = VoiceParams(release_s=0.0)
    cache: dict = {}
    diatonic_calls: list[tuple[int, int]] = []
    chromatic_calls: list[tuple[int, int]] = []
    real_diatonic = midi_module.transpose_diatonic
    real_chromatic = midi_module.transpose_chromatic

    def counting_diatonic(x, sr, key, steps, *args, **kwargs):
        diatonic_calls.append((len(x), steps))
        return real_diatonic(x, sr, key, steps, *args, **kwargs)

    def counting_chromatic(x, sr, semitones, *args, **kwargs):
        chromatic_calls.append((len(x), semitones))
        return real_chromatic(x, sr, semitones, *args, **kwargs)

    monkeypatch.setattr(midi_module, 'transpose_diatonic', counting_diatonic)
    monkeypatch.setattr(midi_module, 'transpose_chromatic', counting_chromatic)
    common = (notes, layers, SR, KEY, 57, 0.0, PROG, 21, round(0.3 * SR))
    render_midi(*common, voice=voice, cache=cache)
    assert len(diatonic_calls) == len(layers) * 2
    assert all(length < len(stereo) for length, _ in diatonic_calls)
    assert all(steps != 0 for _, steps in diatonic_calls)
    render_midi(*common, voice=voice, cache=cache)
    assert len(diatonic_calls) == len(layers) * 2

    chromatic_voice = VoiceParams(release_s=0.0, mode='chromatic')
    render_midi(*common, voice=chromatic_voice, cache=cache)
    assert len(chromatic_calls) == len(layers) * 2
    assert all(length < len(stereo) for length, _ in chromatic_calls)
    assert all(semitones != 0 for _, semitones in chromatic_calls)
    render_midi(*common, voice=chromatic_voice, cache=cache)
    assert len(chromatic_calls) == len(layers) * 2


def test_render_midi_crop_follows_playhead_curves(monkeypatch) -> None:
    source = sines((220.0, 329.63), 20.0, (0.2, 0.2))
    prog = ShapeProgram(start_s=1.0, speed=1.0, spray_s=0.05)
    notes = [Note(0.0, 1.0, 61)]
    out_len = round(0.5 * SR)
    lengths: list[int] = []
    real = midi_module.transpose_diatonic

    def recording(x, *args, **kwargs):
        lengths.append(len(x))
        return real(x, *args, **kwargs)

    monkeypatch.setattr(midi_module, 'transpose_diatonic', recording)
    render_midi(notes, [source], SR, KEY, 57, 0.0, prog, 1, out_len)
    fast = PlayheadCurves(speed=Curve(tilt=1.0))
    render_midi(notes, [source], SR, KEY, 57, 0.0, prog, 1, out_len, curves=fast)
    flat_length, fast_length = lengths
    # Reach is start + speed * (dur + release) + spray, with a 2 s margin on both sides.
    assert abs(flat_length - round(4.55 * SR)) <= 2
    assert abs(fast_length - round(9.05 * SR)) <= 2


@pytest.mark.parametrize(
    'case',
    ('plain', 'speed_curve', 'layer_curve'),
)
def test_render_midi_crop_matches_uncropped_reference(monkeypatch, case: str) -> None:
    source = time_varying_stereo(20.0)
    layers = [source]
    curves = None
    layer_curves = None
    if case == 'speed_curve':
        curves = PlayheadCurves(speed=Curve(tilt=0.5))
    elif case == 'layer_curve':
        layers = [source, 0.7 * np.roll(source, round(0.25 * SR), axis=0)]
        layer_curves = PlayheadCurves(offset=Curve(tilt=0.75))

    note = Note(0.0, 0.8, 57)
    prog = ShapeProgram(start_s=4.0, speed=1.0, spray_s=0.05)
    voice = VoiceParams(attack_s=0.0, release_s=0.0, velocity_depth=0.0)
    out_len = round(0.8 * SR)
    seed = 3
    note_seed = int(np.random.SeedSequence([seed, 0]).generate_state(1)[0])
    passed_lengths: list[int] = []
    passed_progs: list[ShapeProgram] = []
    real_shape_render = midi_module.shape_render

    def recording_shape_render(received_layers, sr, key, s, received_prog, *args, **kwargs):
        passed_lengths.extend(len(layer) for layer in received_layers)
        passed_progs.append(received_prog)
        return real_shape_render(
            received_layers,
            sr,
            key,
            s,
            received_prog,
            *args,
            **kwargs,
        )

    monkeypatch.setattr(midi_module, 'shape_render', recording_shape_render)
    actual = render_midi(
        [note],
        layers,
        SR,
        KEY,
        57,
        0.0,
        prog,
        seed,
        out_len,
        voice,
        curves,
        layer_curves,
    )
    reference = shape_render(
        layers,
        SR,
        KEY,
        0.0,
        replace(prog, onset_preroll=True),
        note_seed,
        out_len,
        curves,
        layer_curves,
    )
    relative_error = rms(actual - reference) / rms(reference)
    assert passed_lengths
    assert all(length < len(source) for length in passed_lengths)
    assert len(passed_progs) == 1
    shift_s = prog.start_s - passed_progs[0].start_s
    assert shift_s > 0.0
    lo = round(shift_s * SR)
    assert lo > 0
    assert abs(shift_s * SR - lo) < 1e-6
    assert lo + passed_lengths[0] <= len(source)
    assert passed_progs[0].onset_preroll is True
    assert prog.onset_preroll is False
    assert prog.start_s == 4.0
    assert relative_error < 1e-3


@pytest.mark.parametrize('case', ('plain', 'speed_curve'))
@pytest.mark.parametrize('midi', (61, 52))
def test_render_midi_crop_matches_uncropped_reference_with_transposition(
    monkeypatch,
    case: str,
    midi: int,
) -> None:
    """Cropping keeps the read position of a transposed layer correct.

    Waveforms cannot be compared here: the phase vocoder behind
    transpose_diatonic starts its phase accumulation at the first sample of its
    input, so a cropped layer and the full layer carry the same partials with a
    different constant phase each (waveform error 0.11-0.34 even with exactly
    the right read positions). The STFT magnitude is blind to that phase, so the
    comparison uses magnitude spectrograms. The crop pads each side by two
    seconds plus spray, so the read region is at least two seconds away from
    both crop edges and edge effects do not enter.
    """
    source = time_varying_stereo(20.0)
    prog = ShapeProgram(start_s=4.0, speed=1.0, spray_s=0.05)
    voice = VoiceParams(attack_s=0.0, release_s=0.0, velocity_depth=0.0)
    curves = (
        PlayheadCurves(speed=Curve(tilt=0.5))
        if case == 'speed_curve'
        else None
    )
    note = Note(0.0, 0.8, midi)
    out_len = round(0.8 * SR)
    seed = 3
    note_seed = int(np.random.SeedSequence([seed, 0]).generate_state(1)[0])
    passed_lengths: list[int] = []
    passed_progs: list[ShapeProgram] = []
    real_shape_render = midi_module.shape_render

    def recording_shape_render(received_layers, sr, key, s, received_prog, *args, **kwargs):
        passed_lengths.extend(len(layer) for layer in received_layers)
        passed_progs.append(received_prog)
        return real_shape_render(
            received_layers,
            sr,
            key,
            s,
            received_prog,
            *args,
            **kwargs,
        )

    monkeypatch.setattr(midi_module, 'shape_render', recording_shape_render)
    actual = render_midi(
        [note],
        [source],
        SR,
        KEY,
        57,
        0.0,
        prog,
        seed,
        out_len,
        voice,
        curves,
    )
    steps = midi_to_scale_steps(midi, 57, KEY)
    full_transposed = transpose_diatonic(source, SR, KEY, steps)
    reference = shape_render(
        [full_transposed],
        SR,
        KEY,
        0.0,
        replace(prog, onset_preroll=True),
        note_seed,
        out_len,
        curves,
        None,
    )
    misaligned_reference = shape_render(
        [full_transposed],
        SR,
        KEY,
        0.0,
        replace(prog, start_s=prog.start_s + 0.05, onset_preroll=True),
        note_seed,
        out_len,
        curves,
        None,
    )

    assert len(passed_lengths) == 1
    assert passed_lengths[0] < len(source)
    assert len(passed_progs) == 1
    shift_s = prog.start_s - passed_progs[0].start_s
    assert shift_s > 0.0
    lo = round(shift_s * SR)
    assert abs(shift_s * SR - lo) < 1e-6
    assert lo + passed_lengths[0] <= len(source)
    aligned_error = magnitude_error(actual, reference)
    misaligned_error = magnitude_error(actual, misaligned_reference)
    # For MIDI 61/59/52, aligned errors measure 0.02-0.04, while a 0.05 s
    # reference offset measures 0.29-0.32.
    assert aligned_error < 0.1
    assert misaligned_error > 0.2


def test_render_midi_shared_cache_tracks_layer_key_and_sr(
    monkeypatch,
    midi_material: np.ndarray,
) -> None:
    def fake_transpose(x, sr, key, steps):
        factor = (
            1.0
            + 0.01 * key.root_pc
            + 0.001 * key.intervals[2]
            + sr / 1_000_000.0
            + steps / 100.0
        )
        return x * factor

    def fake_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        return np.asarray(layers[0][:out_len], dtype=np.float64).copy()

    monkeypatch.setattr(midi_module, 'transpose_diatonic', fake_transpose)
    monkeypatch.setattr(midi_module, 'shape_render', fake_shape_render)
    note = Note(0.0, 0.2, 61)
    voice = VoiceParams(attack_s=0.0, release_s=0.0, velocity_depth=0.0)

    def render(layer, sr=SR, key=KEY, cache=None):
        return render_midi(
            [note],
            [layer],
            sr,
            key,
            57,
            0.0,
            PROG,
            41,
            round(0.2 * sr),
            voice,
            cache=cache,
        )

    other = 0.5 * midi_material[::-1]
    shared: dict = {}
    first_shared = render(midi_material, cache=shared)
    second_shared = render(other, cache=shared)
    assert np.array_equal(first_shared, render(midi_material, cache={}))
    assert np.array_equal(second_shared, render(other, cache={}))
    assert not np.array_equal(first_shared, second_shared)

    for changed_sr, changed_key in (
        (SR, KEY_CM),
        (SR, parse_key('A', 'minor')),
        (SR // 2, KEY),
    ):
        shared_result = render(
            midi_material,
            changed_sr,
            changed_key,
            shared,
        )
        fresh_result = render(
            midi_material,
            changed_sr,
            changed_key,
            {},
        )
        assert np.array_equal(shared_result, fresh_result)


def test_render_midi_shared_cache_tracks_sr_for_identical_crop(
    monkeypatch,
    midi_material: np.ndarray,
) -> None:
    """A full-range crop is the same at any sr, so only the key's sr field separates entries."""
    def fake_transpose(x, sr, key, steps):
        return x * (1.0 + sr / 1_000_000.0)

    def fake_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        return np.asarray(layers[0][:out_len], dtype=np.float64).copy()

    monkeypatch.setattr(midi_module, 'transpose_diatonic', fake_transpose)
    monkeypatch.setattr(midi_module, 'shape_render', fake_shape_render)
    short = midi_material[:SR]
    voice = VoiceParams(attack_s=0.0, release_s=0.0, velocity_depth=0.0)

    def render(sr: int, cache: dict) -> np.ndarray:
        return render_midi(
            [Note(0.0, 0.2, 61)], [short], sr, KEY, 57, 0.0, PROG, 41,
            round(0.2 * sr), voice, cache=cache,
        )

    shared: dict = {}
    for sr in (SR, SR // 2):
        assert np.array_equal(render(sr, shared), render(sr, {}))
    assert len(shared) == 2
    assert {(cache_key.lo, cache_key.hi) for cache_key in shared} == {
        (0, len(short))
    }


def test_render_midi_shared_cache_sees_click_between_old_samples(
    monkeypatch,
) -> None:
    n = 20 * SR
    a = 0.1 * np.random.default_rng(0).standard_normal((n, 2))
    b = a.copy()
    b[300031:300181] += 0.5
    old_indices = np.linspace(0, n - 1, 4096).astype(np.int64)
    assert not np.any((old_indices >= 300031) & (old_indices < 300181))

    calls: list[int] = []
    received: list[np.ndarray] = []

    def counting_transpose(x, sr, key, steps):
        calls.append(len(x))
        return x.copy()

    def recording_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        received.append(np.array(layers[0], copy=True))
        return np.zeros((out_len, 2), dtype=np.float64)

    monkeypatch.setattr(midi_module, 'transpose_diatonic', counting_transpose)
    monkeypatch.setattr(midi_module, 'shape_render', recording_shape_render)
    prog = ShapeProgram(start_s=7.0, speed=1.0, spray_s=0.05)
    notes = [Note(0.0, 0.3, 61)]
    cache: dict = {}
    for layer in (a, b):
        render_midi(
            notes,
            [layer],
            SR,
            KEY,
            57,
            0.0,
            prog,
            1,
            SR,
            cache=cache,
        )

    assert len(calls) == 2
    assert len(cache) == 2
    cache_keys = list(cache)
    assert cache_keys[0].fingerprint != cache_keys[1].fingerprint
    assert len(received) == 2
    assert not np.array_equal(received[0], received[1])
    assert np.max(np.abs(received[1] - received[0])) >= 0.49


@pytest.mark.parametrize('scale', (0.95, 0.8, 1.5))
def test_render_midi_makeup_gain_is_bounded(
    monkeypatch,
    midi_material: np.ndarray,
    scale: float,
) -> None:
    def scaled_transpose(x, sr, key, steps):
        return scale * x

    def silent_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        return np.zeros((out_len, 2), dtype=np.float64)

    monkeypatch.setattr(midi_module, 'transpose_diatonic', scaled_transpose)
    monkeypatch.setattr(midi_module, 'shape_render', silent_shape_render)
    cache: dict = {}
    render_midi(
        [Note(0.0, 0.2, 61)],
        [midi_material],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        43,
        round(0.2 * SR),
        VoiceParams(release_s=0.0),
        cache=cache,
    )
    assert len(cache) == 1
    cache_key, cached = next(iter(cache.items()))
    lo, hi = cache_key.lo, cache_key.hi
    ratio = rms(cached) / rms(midi_material[lo:hi])
    expected = min(max(1.0 / scale, 1.0), 10.0 ** (1.0 / 20.0)) * scale
    assert ratio == pytest.approx(expected, rel=1e-9)


def test_render_midi_real_transposition_makeup_gain(
    monkeypatch,
    midi_material: np.ndarray,
) -> None:
    def silent_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        return np.zeros((out_len, 2), dtype=np.float64)

    monkeypatch.setattr(midi_module, 'shape_render', silent_shape_render)
    cache: dict = {}
    render_midi(
        [Note(0.0, 0.2, 61)],
        [midi_material],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        47,
        round(0.2 * SR),
        VoiceParams(release_s=0.0),
        cache=cache,
    )
    cache_key, cached = next(iter(cache.items()))
    lo, hi = cache_key.lo, cache_key.hi
    relative_db = 20.0 * np.log10(rms(cached) / rms(midi_material[lo:hi]))
    assert -0.15 <= relative_db <= 0.15


def test_makeup_gain_edge_cases_are_silent() -> None:
    empty = np.zeros((0, 2))
    ones = np.ones((8, 2))
    with warnings.catch_warnings():
        warnings.simplefilter('error')
        assert midi_module._makeup_gain(empty, empty) == 1.0
        assert midi_module._makeup_gain(empty, ones) == 1.0
        assert midi_module._makeup_gain(ones, np.zeros((8, 2))) == 1.0
        assert midi_module._makeup_gain(np.zeros((8, 2)), ones) == 1.0
        assert midi_module._makeup_gain(
            ones,
            np.full((8, 2), float('inf')),
        ) == 1.0
        assert midi_module._makeup_gain(
            np.full((8, 2), float('nan')),
            ones,
        ) == 1.0
        assert midi_module._makeup_gain(
            np.full((8, 2), 1e200),
            ones,
        ) == 1.0
        assert midi_module._makeup_gain(
            ones,
            np.full((8, 2), 1e-200),
        ) == 1.0

    assert midi_module._makeup_gain(
        np.ones(8),
        0.5 * np.ones(8),
    ) == pytest.approx(10 ** (1 / 20))
    assert midi_module._makeup_gain(np.ones(8), 2.0 * np.ones(8)) == 1.0
    assert midi_module._makeup_gain(
        np.ones(8),
        np.ones(8) / 1.05,
    ) == pytest.approx(1.05, rel=1e-12)


def test_render_midi_makeup_gain_scales_cached_array_in_place(
    monkeypatch,
    midi_material: np.ndarray,
) -> None:
    produced: list[np.ndarray] = []

    def scaled(x, sr, key, steps):
        out = 0.9 * x
        produced.append(out)
        return out

    def silent_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        return np.zeros((out_len, 2), dtype=np.float64)

    monkeypatch.setattr(midi_module, 'transpose_diatonic', scaled)
    monkeypatch.setattr(midi_module, 'shape_render', silent_shape_render)
    cache: dict = {}
    render_midi(
        [Note(0.0, 0.2, 61)],
        [midi_material],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        1,
        SR,
        VoiceParams(release_s=0.0),
        cache=cache,
    )

    assert len(cache) == 1
    cache_key, cached = next(iter(cache.items()))
    assert len(produced) == 1
    assert cached is produced[0]
    cropped = midi_material[cache_key.lo:cache_key.hi]
    assert rms(cached) == pytest.approx(rms(cropped), rel=1e-9)


def test_render_midi_makeup_gain_never_modifies_the_callers_layer(
    monkeypatch,
) -> None:
    layer = 0.1 * np.random.default_rng(2).standard_normal((SR, 2))
    layer[0] = (5.0, 5.0)
    original = layer.copy()

    def view_transpose(x, sr, key, steps):
        return x[1:]

    def silent_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        return np.zeros((out_len, 2), dtype=np.float64)

    monkeypatch.setattr(midi_module, 'transpose_diatonic', view_transpose)
    monkeypatch.setattr(midi_module, 'shape_render', silent_shape_render)
    cache: dict = {}
    render_midi(
        [Note(0.0, 0.2, 61)],
        [layer],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        1,
        SR,
        cache=cache,
    )

    assert np.array_equal(layer, original)
    assert len(cache) == 1
    cached = next(iter(cache.values()))
    assert not np.shares_memory(cached, layer)


@pytest.mark.parametrize(
    'crop_span_s',
    [float('nan'), float('inf'), float('-inf'), -0.001],
)
def test_render_midi_rejects_invalid_crop_span(crop_span_s: float) -> None:
    source = sines((220.0,), 1.0)
    args = ([source], SR, KEY, 57, 0.0, PROG, 1, round(0.1 * SR))
    with pytest.raises(ValueError):
        render_midi(
            [Note(0.0, 0.1, 57)],
            *args,
            crop_span_s=crop_span_s,
        )
    with pytest.raises(ValueError):
        render_midi([], *args, crop_span_s=crop_span_s)

    accepted = render_midi(
        [Note(0.0, 0.1, 57)],
        *args,
        crop_span_s=0.0,
    )
    assert accepted.shape == (round(0.1 * SR), 2)


def test_render_midi_crop_span_reuses_transpositions(monkeypatch) -> None:
    calls: list[int] = []

    def counting_transpose(x, sr, key, steps):
        calls.append(len(x))
        return x.copy()

    def silent_shape_render(layers, sr, key, s, prog, seed, out_len, *args):
        return np.zeros((out_len, 2), dtype=np.float64)

    monkeypatch.setattr(midi_module, 'transpose_diatonic', counting_transpose)
    monkeypatch.setattr(midi_module, 'shape_render', silent_shape_render)
    source = time_varying_stereo(12.0)
    voice = VoiceParams(release_s=0.0)
    short = [Note(0.0, 0.3, 61)]
    long = [Note(0.0, 1.2, 61)]

    cache: dict = {}
    render_midi(short, [source], SR, KEY, 57, 0.0, PROG, 1, SR, voice, cache=cache)
    render_midi(long, [source], SR, KEY, 57, 0.0, PROG, 1, SR, voice, cache=cache)
    assert len(calls) == 2

    calls.clear()
    cache.clear()
    render_midi(
        short,
        [source],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        1,
        SR,
        voice,
        cache=cache,
        crop_span_s=2.0,
    )
    render_midi(
        long,
        [source],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        1,
        SR,
        voice,
        cache=cache,
        crop_span_s=2.0,
    )
    assert len(calls) == 1

    needing_1_7 = [Note(0.0, 1.2, 61)]
    default_cache: dict = {}
    small_cache: dict = {}
    default = render_midi(
        needing_1_7,
        [source],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        1,
        round(1.7 * SR),
        cache=default_cache,
    )
    small = render_midi(
        needing_1_7,
        [source],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        1,
        round(1.7 * SR),
        cache=small_cache,
        crop_span_s=0.1,
    )
    assert np.array_equal(default, small)
    default_key = next(iter(default_cache))
    small_key = next(iter(small_cache))
    assert (default_key.lo, default_key.hi) == (small_key.lo, small_key.hi)

    wide_cache: dict = {}
    render_midi(
        needing_1_7,
        [source],
        SR,
        KEY,
        57,
        0.0,
        PROG,
        1,
        round(1.7 * SR),
        cache=wide_cache,
        crop_span_s=5.0,
    )
    wide_key = next(iter(wide_cache))
    assert wide_key.hi - wide_key.lo > default_key.hi - default_key.lo
