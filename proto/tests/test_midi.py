"""Contract tests for MIDI-controlled diatonic transposition."""
from __future__ import annotations

import hashlib

import numpy as np
import pytest

from gss.measure import out_of_key_ratio, pitch_class_profile
from gss.scale import midi_to_freq, parse_key
from gss.snap import (
    SnapConfig,
    snap_to_key,
    snap_to_key_stereo,
    snapped_signal,
)
from gss.transpose import (
    midi_to_scale_steps,
    transpose_chromatic,
    transpose_diatonic,
)
from midi_helpers import (
    KEY,
    KEY_CM,
    N_PAD,
    SR,
    freq_near,
    middle_spectrum,
    rms,
    sines,
)


def digest(a) -> str:
    a = np.ascontiguousarray(a)
    return hashlib.sha256(f'{a.dtype}{a.shape}'.encode() + a.tobytes()).hexdigest()


def tones(freqs, dur, amps):
    t = np.arange(int(dur * SR)) / SR
    return sum(a * np.sin(2 * np.pi * f * t) for f, a in zip(freqs, amps))


def mono_input():
    n = int(2.0 * SR)
    t = np.arange(n) / SR
    x = tones([110.0, 233.0, 450.0, 1500.0, 7040.0], 2.0, [0.2, 0.15, 0.2, 0.05, 0.03])
    x += 0.1 * np.sin(2 * np.pi * np.cumsum(300.0 + 50.0 * t) / SR)
    x += 0.02 * np.random.default_rng(21).standard_normal(n)
    x[int(1.0 * SR):int(1.2 * SR)] = 0.0
    return x


def stereo_input():
    n = int(1.5 * SR)
    rng = np.random.default_rng(22)
    left = tones([220.0, 450.0, 3000.0], 1.5, [0.2, 0.1, 0.03]) + 0.01 * rng.standard_normal(n)
    right = tones([277.18, 480.0, 9000.0], 1.5, [0.2, 0.1, 0.03]) + 0.01 * rng.standard_normal(n)
    return np.column_stack([left, right])


CONFIGS = {
    'default': (KEY, SnapConfig()),
    'custom': (KEY_CM, SnapConfig(n_fft=4096, hop=1024, fmin=80.0, fmax=3000.0,
                                  strength=0.5, tie_cents=30.0)),
    'wide': (KEY, SnapConfig(fmin=30.0, fmax=0.45 * SR, strength=0.0)),
}


EXPECTED = {
    'mono.custom.band': (
        '41c0dfc52f6c6d7df3093adfc934947919e76c1953b38b24831bad32f3724997'),
    'mono.custom.labels': (
        'a8070ef407aa8ed0521c75908006decae3744068103c245c1ce2ec348f9ff0e2'),
    'mono.custom.out_of_band': (
        'bbedc8b6472fd8f7794a900a51b055e6c312034053542a3a44ff9488c1c73398'),
    'mono.custom.stats': (
        '294fc305d28d4bfe687c34503f4eb88f56e0b7e757130a353da7e73164884c88'),
    'mono.default.band': (
        '61a64dc1fa8278cc1aa93dfde76ed5fd94607cb91b3755526d7dad4b5d75ab22'),
    'mono.default.labels': (
        '7064c669b9ab08047b676b0ffa229b2fe70fdeca091ff2d577401003fbcdf3f4'),
    'mono.default.out_of_band': (
        '97472d1775e1d34f4a08e597cc057dd9ea92aa0bd4dfaa5d43f22f1e1f22d986'),
    'mono.default.stats': (
        'f322a559728953a56bc63d4587909dcea4f038d4dad1e5fbf10fdfaf1cc0dce0'),
    'mono.wide.band': (
        '5984a7228d80970e8f384617569307c9e1d062d4656b9395854344b771553b82'),
    'mono.wide.labels': (
        'e06fd4c700b5ee911c3443ef918e93c4e7785d0e83900a2f6429ac0c80631381'),
    'mono.wide.out_of_band': (
        'a02c778b5ecb0b9be909b16d93bfccd4742c13b11ae0b35c4e02ab79936546d5'),
    'mono.wide.stats': (
        '4391f5c118d8b92ac892def7db63f2b509504e151d16018701e9df6c7d522fb2'),
    'stereo.custom.band': (
        '2349bc5f2c8d5a28c49cfb5e878b1bec82c555914c95c51c348ac5ead2f5cfc7'),
    'stereo.custom.labels': (
        'dd61e389b5198583f3edaedd1c046ac20222409bb977400eaa2a125777a3e892'),
    'stereo.custom.out_of_band': (
        'cc9987bf850cf5d20a0874688e5842ea66dba6890998c65d26f5adbd0cad23b4'),
    'stereo.custom.stats': (
        '0200676848c5815028b90b2d45496c7d14b9dc90a20105062080f9c430277c37'),
    'stereo.default.band': (
        'b70d2d89e172cde5cbd2eb3ff5901709ad497293e461bb4ad3fb1de4b9fe9238'),
    'stereo.default.labels': (
        '317dc5e01e1c5dd4978d18b11a572ecf43b2982290d57445a9908ef530e483a7'),
    'stereo.default.out_of_band': (
        'f2ce0cdb72c7d9f16dfd9e98fa7492845f74218c0bf48c262bce4149146e3e53'),
    'stereo.default.stats': (
        '828205a270d946370e9a8511b36c404276c7f4cce1ed6fa60e115b3892b9b0fc'),
    'stereo.wide.band': (
        '78f2528d2115c3df13f9c81ef1383823e7057cee5900726ea4e6fcd29a93461d'),
    'stereo.wide.labels': (
        'fcd1e19d7bea502374ff535fd1146a897f23d9ea9704246ea6d4006b434db4d4'),
    'stereo.wide.out_of_band': (
        '0904abf06e84672ed4b68471f0aec01d3fdc049d962890b2a4a5d215c9459ef0'),
    'stereo.wide.stats': (
        '73ff2f6179e7e9d0b50a9e19257b45c6bebc1ef70573e04f994694123c40c6d5'),
}


def result_hashes(result) -> dict[str, str]:
    """Hash all snap result payloads."""
    return {
        'band': digest(result.band),
        'out_of_band': digest(result.out_of_band),
        'labels': digest(result.labels),
        'stats': hashlib.sha256(
            repr(sorted(result.stats.items())).encode()
        ).hexdigest(),
    }


def assert_snap_equal(first, second) -> None:
    """Assert bit identity of every snap result payload."""
    assert np.array_equal(first.band, second.band)
    assert np.array_equal(first.out_of_band, second.out_of_band)
    assert np.array_equal(first.labels, second.labels)
    assert first.stats == second.stats


@pytest.fixture(scope='module')
def chord_signal() -> np.ndarray:
    """Two-second A-major triad."""
    return sines((220.0, 277.18, 329.63), amps=(0.2, 0.2, 0.2))


@pytest.mark.parametrize('channel', ['mono', 'stereo'])
@pytest.mark.parametrize('config_name', ['default', 'custom', 'wide'])
def test_snap_none_fingerprints(channel: str, config_name: str) -> None:
    key, cfg = CONFIGS[config_name]
    if channel == 'mono':
        result = snap_to_key(mono_input(), SR, key, cfg)
    else:
        result = snap_to_key_stereo(stereo_input(), SR, key, cfg)
    actual = result_hashes(result)
    for field, value in actual.items():
        assert value == EXPECTED[f'{channel}.{config_name}.{field}']


def test_explicit_none_matches_default_hashes() -> None:
    key, cfg = CONFIGS['default']
    x = mono_input()
    default = snap_to_key(x, SR, key, cfg)
    explicit = snap_to_key(x, SR, key, cfg, extra_semitones_fn=None)
    assert result_hashes(default) == result_hashes(explicit)


@pytest.mark.parametrize('channel', ['mono', 'stereo'])
@pytest.mark.parametrize('config_name', ['wide', 'default'])
def test_zero_extra_semitones_is_bit_identical(
    channel: str, config_name: str
) -> None:
    key, cfg = CONFIGS[config_name]
    x = mono_input() if channel == 'mono' else stereo_input()
    renderer = snap_to_key if channel == 'mono' else snap_to_key_stereo
    baseline = renderer(x, SR, key, cfg)
    zeroed = renderer(
        x,
        SR,
        key,
        cfg,
        extra_semitones_fn=lambda target: np.zeros_like(target),
    )
    assert_snap_equal(baseline, zeroed)


def test_extra_semitones_moves_audio_and_labels() -> None:
    x = sines((440.0,))
    cfg = SnapConfig(strength=0.0, fmin=30.0, fmax=0.45 * SR)
    result = snap_to_key(
        x,
        SR,
        KEY,
        cfg,
        extra_semitones_fn=lambda target: np.full_like(target, 2),
    )
    y = snapped_signal(result)
    assert freq_near(y, 493.88) == pytest.approx(493.88, abs=1.0)
    frame = result.band.shape[1] // 2
    lo = round(480.0 * cfg.n_fft / SR)
    hi = round(510.0 * cfg.n_fft / SR)
    peak = lo + int(np.argmax(np.abs(result.band[lo:hi, frame])))
    assert np.all(result.labels[peak - 2:peak + 3, frame] == 11)


def test_extra_semitones_rejects_wrong_shape() -> None:
    x = sines((440.0,))
    cfg = SnapConfig(strength=0.0, fmin=30.0, fmax=0.45 * SR)
    with pytest.raises(ValueError):
        snap_to_key(
            x,
            SR,
            KEY,
            cfg,
            extra_semitones_fn=lambda target: np.zeros(len(target) + 1),
        )


@pytest.mark.parametrize(
    'key,root,note,expected',
    [
        (KEY, 57, 57, 0),
        (KEY, 57, 61, 2),
        (KEY, 57, 64, 4),
        (KEY, 57, 69, 7),
        (KEY, 57, 56, -1),
        (KEY, 57, 60, 2),
        (KEY, 57, 58, 0),
        (parse_key('C'), 60, 62, 1),
        (parse_key('C'), 60, 59, -1),
        (parse_key('C'), 60, 72, 7),
        (parse_key('A', 'minor'), 57, 60, 2),
        (parse_key('A', 'minor'), 57, 64, 4),
        (parse_key('A', 'minor'), 57, 55, -1),
    ],
)
def test_midi_to_scale_steps(key, root: int, note: int, expected: int) -> None:
    assert midi_to_scale_steps(note, root, key) == expected


def test_transpose_diatonic_triad_two_steps(chord_signal: np.ndarray) -> None:
    y = transpose_diatonic(chord_signal, SR, KEY, 2)
    for target in (277.18, 329.63, 415.30):
        assert freq_near(y, target) == pytest.approx(target, abs=1.5)
    spec = middle_spectrum(y)
    frequency = np.arange(len(spec)) * SR / N_PAD
    old = spec[np.abs(frequency - 220.0) <= 5.0].sum()
    band = spec[(frequency >= 200.0) & (frequency <= 500.0)].sum()
    assert old < 0.01 * band


def test_transpose_diatonic_octave(chord_signal: np.ndarray) -> None:
    y = transpose_diatonic(chord_signal, SR, KEY, 7)
    for target in (440.0, 554.36, 659.26):
        assert freq_near(y, target) == pytest.approx(target, rel=0.003)


def test_transpose_diatonic_zero_has_high_snr(chord_signal: np.ndarray) -> None:
    rng = np.random.default_rng(30)
    x = chord_signal + 0.01 * rng.standard_normal(len(chord_signal))
    y = transpose_diatonic(x, SR, KEY, 0)
    mid = slice(len(x) // 4, 3 * len(x) // 4)
    error = x[mid] - y[mid]
    snr = 10.0 * np.log10(
        np.sum(x[mid] ** 2) / (np.sum(error ** 2) + 1e-300)
    )
    assert snr > 40.0


@pytest.mark.parametrize(
    'frequency,steps,target,tolerance',
    [
        (7040.0, 1, 7902.13, 10.0),
        (440.0, -2, 369.99, 1.5),
        (440.0, 1, 493.88, 1.5),
        (440.0, 2, 554.37, 1.5),
    ],
)
def test_transpose_diatonic_single_tones(
    frequency: float, steps: int, target: float, tolerance: float
) -> None:
    y = transpose_diatonic(sines((frequency,)), SR, KEY, steps)
    assert freq_near(y, target, max(5.0, tolerance * 2.0)) == pytest.approx(
        target, abs=tolerance
    )


def test_transpose_diatonic_linked_stereo(chord_signal: np.ndarray) -> None:
    silent_right = np.column_stack([chord_signal, np.zeros_like(chord_signal)])
    shifted = transpose_diatonic(silent_right, SR, KEY, 2)
    separation_db = 10.0 * np.log10(
        (np.sum(shifted[:, 1] ** 2) + 1e-300)
        / (np.sum(shifted[:, 0] ** 2) + 1e-300)
    )
    assert separation_db < -40.0
    for target in (277.18, 329.63, 415.30):
        assert freq_near(shifted[:, 0], target) == pytest.approx(target, abs=1.5)

    scaled_right = np.column_stack([chord_signal, 0.5 * chord_signal])
    shifted = transpose_diatonic(scaled_right, SR, KEY, 2)
    assert np.corrcoef(shifted[:, 0], shifted[:, 1])[0, 1] > 0.99
    ratio = rms(shifted[:, 1]) / rms(shifted[:, 0])
    assert ratio == pytest.approx(0.5, rel=0.05)


def test_transpose_chromatic_four_semitones(chord_signal: np.ndarray) -> None:
    y = transpose_chromatic(chord_signal, SR, 4)
    for target in (277.18, 349.23, 415.30):
        assert freq_near(y, target) == pytest.approx(target, abs=1.5)


def test_transpose_shape_dtype_and_invalid_shape() -> None:
    mono = sines((440.0,), dur=0.5).astype(np.float32)
    stereo = np.column_stack([mono, 0.5 * mono])
    for signal in (mono, stereo):
        y = transpose_diatonic(signal, SR, KEY, 1)
        assert y.shape == signal.shape
        assert y.dtype == np.float64
    for bad in (np.zeros((100, 1)), np.zeros((100, 3)), np.zeros((2, 10, 2))):
        with pytest.raises(ValueError):
            transpose_diatonic(bad, SR, KEY, 1)


@pytest.mark.parametrize('seed', [0, 1, 2])
def test_transpose_diatonic_keeps_random_partials_in_key(seed: int) -> None:
    rng = np.random.default_rng(seed)
    candidates = np.array(
        [note for note in range(52, 85) if note % 12 in KEY.pcs]
    )
    notes = rng.choice(candidates, size=6, replace=False)
    amplitudes = rng.uniform(0.1, 0.3, size=6)
    x = sines(tuple(midi_to_freq(notes)), 1.5, tuple(amplitudes))
    for steps in range(-7, 8):
        y = transpose_diatonic(x, SR, KEY, steps)
        profile, _ = pitch_class_profile(y, SR)
        assert out_of_key_ratio(profile, KEY) < 0.01, (seed, steps)
