import math
import time

import numpy as np
import pytest

from gss.measure import out_of_key_ratio, pitch_class_profile
from gss.scale import parse_key
from gss.tiles import TileParams, band_layout, gate_mask, tile_cloud

SR = 44100
KEY = parse_key('A')
N_PAD = 1 << 20


def sines(freqs, dur=3.0, amps=None):
    t = np.arange(int(dur * SR)) / SR
    amps = amps or [0.3] * len(freqs)
    return sum(a * np.sin(2 * np.pi * f * t) for f, a in zip(freqs, amps))


def middle_spectrum(y):
    seg = y[len(y) // 4:3 * len(y) // 4]
    seg = seg * np.hanning(len(seg))
    return np.abs(np.fft.rfft(seg, n=N_PAD)) ** 2


def refine(spec, k):
    a, b, c = (
        math.log(spec[k - 1] + 1e-300),
        math.log(spec[k] + 1e-300),
        math.log(spec[k + 1] + 1e-300),
    )
    d = 0.5 * (a - c) / (a - 2 * b + c)
    return (k + d) * SR / N_PAD


def freq_near(y, f0, half_width=5.0):
    spec = middle_spectrum(y)
    lo = int((f0 - half_width) * N_PAD / SR)
    hi = int((f0 + half_width) * N_PAD / SR)
    return refine(spec, lo + int(np.argmax(spec[lo:hi])))


def tone_level(y, freq):
    seg = y[len(y) // 4:3 * len(y) // 4]
    window = np.hanning(len(seg))
    phase = np.exp(-2j * np.pi * freq * np.arange(len(seg)) / SR)
    return abs(np.sum(seg * window * phase)) / window.sum()


@pytest.mark.parametrize('band_semitones', [1, 12])
def test_band_layout_partition_of_unity(band_semitones):
    n_fft = 8192
    fmin = 40.0
    centers, notes, weights = band_layout(
        n_fft, SR, KEY, fmin, band_semitones
    )
    freq = np.arange(n_fft // 2 + 1) * SR / n_fft
    assert np.max(np.abs(weights[:, freq >= fmin].sum(axis=0) - 1.0)) < 1e-9
    assert np.all(weights[:, freq < fmin] == 0.0)
    assert centers.dtype == np.float64
    assert notes.dtype == np.int64
    assert weights.dtype == np.float64
    if band_semitones == 12:
        assert np.all(notes % 12 == KEY.root_pc)
        octave = (notes - 69) // 12
        np.testing.assert_allclose(centers, 440.0 * 2.0 ** octave)


def test_gate_mask_soft_knee_and_silence():
    db = np.array([0.0, -20.0, -27.0, -30.0, -33.0, -40.0, -80.0])
    mag = np.column_stack((10.0 ** (db / 20.0), np.zeros(len(db))))
    gate = gate_mask(mag, threshold_db=-30.0, knee_db=6.0)
    assert gate[0, 0] == 1.0
    assert gate[-1, 0] == 0.0
    inside = gate[2:5, 0]
    assert np.all(np.diff(inside) <= 0.0)
    assert np.all(gate[:, 1] == 0.0)
    assert np.all(np.isfinite(gate))
    hard = gate_mask(mag, threshold_db=-30.0, knee_db=0.0)
    assert np.array_equal(hard[:, 0], (db >= -30.0).astype(np.float64))


def test_transparency_preserves_frequencies_and_level():
    x = sines([440.0, 1000.0])
    params = TileParams(
        time_spread_s=0.0,
        tile_jitter=0.0,
        degree_jitter=0,
        octave_prob=0.0,
        gate='all',
        stereo=False,
    )
    y = tile_cloud(x, SR, KEY, params, seed=0)
    assert freq_near(y[:, 0], 440.0) == pytest.approx(440.0, abs=1.0)
    assert freq_near(y[:, 0], 1000.0) == pytest.approx(1000.0, abs=1.0)
    mid = slice(len(x) // 4, 3 * len(x) // 4)
    level_db = 20.0 * np.log10(
        np.sqrt(np.mean(y[mid, 0] ** 2)) / np.sqrt(np.mean(x[mid] ** 2))
    )
    assert abs(level_db) < 1.0
    assert np.array_equal(y[:, 0], y[:, 1])


def burst_energy(seed):
    x = np.zeros(3 * SR)
    length = int(0.05 * SR)
    t = np.arange(length) / SR
    x[SR:SR + length] = np.hanning(length) * np.sin(2 * np.pi * 1000.0 * t)
    y = tile_cloud(x, SR, KEY, TileParams(time_spread_s=0.3), seed=seed)
    energy = (y * y).sum(axis=1)
    return energy, energy.sum()


@pytest.mark.parametrize('seed', range(6))
def test_time_spread_has_no_far_leakage(seed):
    energy, total = burst_energy(seed)
    outside = energy[:int(0.6 * SR)].sum() + energy[int(1.4 * SR):].sum()
    assert outside / total < 0.05


def test_time_spread_moves_burst_earlier():
    # Only a few tiles per band carry the burst, so the early share varies by seed;
    # require it for a clear majority of seeds rather than pinning one.
    early = []
    for seed in range(8):
        energy, total = burst_energy(seed)
        early.append(energy[:int(0.95 * SR)].sum() / total)
    assert sum(e > 0.10 for e in early) >= 5, early


@pytest.mark.parametrize(
    'params',
    [
        TileParams(
            degree_jitter=2,
            octave_prob=0.2,
            time_spread_s=0.5,
            stereo=False,
        ),
        TileParams(
            band_semitones=12,
            octave_prob=0.3,
            time_spread_s=0.5,
            stereo=False,
        ),
    ],
)
def test_frequency_moves_stay_in_key(params):
    x = sines([220.0, 277.18, 329.63], amps=[0.2, 0.2, 0.2])
    y = tile_cloud(x, SR, KEY, params, seed=2)
    profile, _ = pitch_class_profile(y, SR)
    assert out_of_key_ratio(profile, KEY) < 0.03


def test_weak_gate_preserves_loud_tone_level():
    rng = np.random.default_rng(12)
    x = sines([440.0], amps=[0.5]) + 0.001 * rng.standard_normal(3 * SR)
    params = TileParams(gate='weak', time_spread_s=0.5, stereo=False)
    y = tile_cloud(x, SR, KEY, params, seed=3)[:, 0]
    level_db = 20.0 * np.log10(tone_level(y, 440.0) / tone_level(x, 440.0))
    assert abs(level_db) < 1.0


def test_determinism_stereo_random_phase_length_and_silence():
    x = sines([220.0, 440.0], dur=1.0)
    params = TileParams(stereo=True)
    a = tile_cloud(x, SR, KEY, params, seed=7)
    b = tile_cloud(x, SR, KEY, params, seed=7)
    c = tile_cloud(x, SR, KEY, params, seed=8)
    assert np.array_equal(a, b)
    assert not np.array_equal(a[:, 0], a[:, 1])
    assert not np.array_equal(a, c)
    assert a.shape == (len(x), 2)

    random_phase = tile_cloud(
        x, SR, KEY, TileParams(phase='random', stereo=False), seed=7
    )
    assert random_phase.shape == (len(x), 2)
    assert np.all(np.isfinite(random_phase))

    out_len = int(1.5 * len(x))
    longer = tile_cloud(
        x, SR, KEY, TileParams(stereo=False), seed=7, out_len=out_len
    )
    assert longer.shape == (out_len, 2)
    assert np.all(np.isfinite(longer))

    silence = tile_cloud(
        np.zeros_like(x), SR, KEY, TileParams(stereo=False), seed=7
    )
    assert silence.shape == (len(x), 2)
    assert np.all(np.isfinite(silence))
    assert np.all(silence == 0.0)


@pytest.mark.parametrize(
    'params',
    [
        TileParams(gate='invalid'),
        TileParams(phase='invalid'),
        TileParams(overlap=0.0),
        TileParams(tile_ms=0.0),
    ],
)
def test_parameter_validation(params):
    with pytest.raises(ValueError):
        tile_cloud(np.zeros(100), SR, KEY, params, seed=0)


def test_performance_10_seconds():
    rng = np.random.default_rng(4)
    x = sines([110.0, 220.0, 440.0], dur=10.0, amps=[0.15, 0.1, 0.05])
    x += 0.001 * rng.standard_normal(len(x))
    start = time.perf_counter()
    y = tile_cloud(x, SR, KEY, TileParams(), seed=5)
    elapsed = time.perf_counter() - start
    print(f'tile_cloud 10 s mono: {elapsed:.3f} s')
    assert y.shape == (len(x), 2)
    assert elapsed < 15.0


def snr_db(ref, y):
    mid = slice(len(ref) // 8, 7 * len(ref) // 8)
    err = ref[mid] - y[mid]
    return 10 * np.log10(np.sum(ref[mid] ** 2) / (np.sum(err ** 2) + 1e-300))


@pytest.mark.parametrize('gate', ['all', 'strong', 'weak'])
def test_identity_settings_reproduce_the_waveform(gate):
    t = np.arange(3 * SR) / SR
    glide = 0.2 * np.sin(2 * np.pi * np.cumsum(300.0 + 100.0 * t / 3.0) / SR)
    x = (sines([220.0]) + glide + 0.2 * np.sin(2 * np.pi * 30.0 * t)
         + 0.01 * np.random.default_rng(0).standard_normal(len(t)))
    p = TileParams(time_spread_s=0.0, tile_jitter=0.0, gate=gate, stereo=False)
    y = tile_cloud(x, SR, KEY, p, seed=1)
    assert snr_db(x, y[:, 0]) > 60


@pytest.mark.parametrize('semis', [12, -12, 4])
def test_forced_move_lands_on_the_scaled_frequency(monkeypatch, semis):
    monkeypatch.setattr('gss.tiles._octave', lambda rng, prob: semis)
    p = TileParams(time_spread_s=0.0, octave_prob=1.0, stereo=False)
    y = tile_cloud(sines([440.0]), SR, KEY, p, seed=2)
    target = 440.0 * 2 ** (semis / 12)
    assert freq_near(y[:, 0], target) == pytest.approx(target, abs=0.5)


@pytest.mark.parametrize('f0', [55.0, 82.41, 453.0])
def test_sustained_tone_does_not_warble(f0):
    # Low notes span several independently scheduled semitone bands and 453 Hz sits on a
    # band boundary; locking phases across different tiles made their level swing.
    y = tile_cloud(sines([f0], dur=4.0), SR, KEY, TileParams(stereo=False), seed=3)[:, 0]
    win = int(0.05 * SR)
    seg = y[SR:3 * SR]
    env = np.sqrt(np.mean(seg[:len(seg) // win * win].reshape(-1, win) ** 2, axis=1))
    assert env.std() / env.mean() < 0.05
