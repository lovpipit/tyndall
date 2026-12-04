import math

import numpy as np
import pytest

from gss.scale import parse_key
from gss.snap import SnapConfig, snap_to_key, snapped_signal

SR = 44100
KEY = parse_key('A')
N_PAD = 1 << 20


def sines(freqs, dur=2.0, amps=None):
    t = np.arange(int(dur * SR)) / SR
    amps = amps or [0.3] * len(freqs)
    return sum(a * np.sin(2 * np.pi * f * t) for f, a in zip(freqs, amps))


def middle_spectrum(y):
    seg = y[len(y) // 4: 3 * len(y) // 4]
    seg = seg * np.hanning(len(seg))
    return np.abs(np.fft.rfft(seg, n=N_PAD)) ** 2


def refine(spec, k):
    a, b, c = (math.log(spec[k - 1] + 1e-300), math.log(spec[k] + 1e-300),
               math.log(spec[k + 1] + 1e-300))
    d = 0.5 * (a - c) / (a - 2 * b + c)
    return (k + d) * SR / N_PAD


def dominant_freq(y):
    spec = middle_spectrum(y)
    return refine(spec, int(np.argmax(spec)))


def freq_near(y, f0, half_width=3.0):
    spec = middle_spectrum(y)
    lo = int((f0 - half_width) * N_PAD / SR)
    hi = int((f0 + half_width) * N_PAD / SR)
    return refine(spec, lo + int(np.argmax(spec[lo:hi])))


def energy_fraction(y, f0, half_width, lo=200.0, hi=800.0):
    spec = middle_spectrum(y)
    f = np.arange(len(spec)) * SR / N_PAD
    band = (f >= lo) & (f <= hi)
    near = (f >= f0 - half_width) & (f <= f0 + half_width)
    return spec[near].sum() / spec[band].sum()


def snap(x, **kw):
    return snapped_signal(snap_to_key(x, SR, KEY, SnapConfig(**kw)))


def test_450_to_440():
    y = snap(sines([450.0]))
    assert dominant_freq(y) == pytest.approx(440.0, abs=1.0)
    assert energy_fraction(y, 440.0, 10.0) >= 0.9


def test_tie_goes_to_triad_tone():
    y = snap(sines([466.16]))
    assert dominant_freq(y) == pytest.approx(440.0, abs=1.0)


def test_480_to_493():
    y = snap(sines([480.0]))
    assert dominant_freq(y) == pytest.approx(493.88, abs=1.0)


def test_c_major_triad_to_a_major_neighbours():
    y = snap(sines([261.63, 329.63, 392.00], amps=[0.2, 0.2, 0.2]))
    for target in (277.18, 329.63, 369.99):
        assert freq_near(y, target) == pytest.approx(target, abs=1.5)
    spec = middle_spectrum(y)
    f = np.arange(len(spec)) * SR / N_PAD
    near = np.zeros(len(f), dtype=bool)
    for target in (277.18, 329.63, 369.99):
        near |= np.abs(f - target) <= 10.0
    band = (f >= 200) & (f <= 800)
    assert spec[near & band].sum() / spec[band].sum() >= 0.9


def test_strength_zero_is_transparent():
    rng = np.random.default_rng(3)
    x = sines([450.0, 1234.5]) + 0.01 * rng.standard_normal(2 * SR)
    y = snap(x, strength=0.0)
    mid = slice(len(x) // 4, 3 * len(x) // 4)
    err = x[mid] - y[mid]
    snr = 10 * np.log10(np.sum(x[mid] ** 2) / (np.sum(err ** 2) + 1e-300))
    assert snr > 40


def test_labels_are_in_key():
    rng = np.random.default_rng(4)
    x = sines([450.0, 700.0, 1500.0]) + 0.05 * rng.standard_normal(2 * SR)
    cfg = SnapConfig()
    res = snap_to_key(x, SR, KEY, cfg)
    k_lo = math.ceil(cfg.fmin * cfg.n_fft / SR)
    k_hi = math.floor(cfg.fmax * cfg.n_fft / SR)
    inband = res.labels[k_lo:k_hi + 1]
    assert set(np.unique(inband).tolist()) <= set(KEY.pcs)
    assert np.all(res.labels[:k_lo] == -1)
    assert np.all(res.labels[k_hi + 1:] == -1)
    assert res.labels.dtype == np.int8
    assert res.band.dtype == np.complex64 and res.out_of_band.dtype == np.complex64
    assert not np.any(res.band[:k_lo]) and not np.any(res.band[k_hi + 1:])
    assert not np.any(res.out_of_band[k_lo:k_hi + 1])


def test_stats_present():
    res = snap_to_key(sines([466.16]), SR, KEY)
    s = res.stats
    assert s['n_frames'] == res.band.shape[1]
    assert s['changed_pc_energy_ratio'] > 0.5
    assert 50 < s['mean_shift_cents'] < 150
    assert s['mean_signed_shift_cents'] < 0
    assert s['peaks_per_frame'] >= 1


def test_silence_is_untouched():
    res = snap_to_key(np.zeros(SR), SR, KEY)
    assert np.all(snapped_signal(res) == 0)
    assert res.stats['peaks_per_frame'] == 0


def sliding_rms_db(x, win):
    n = len(x) // win
    return 10 * np.log10(np.mean(x[:n * win].reshape(n, win) ** 2, axis=1) + 1e-300)


def test_glide_keeps_level_when_bin_shift_changes():
    # 447 -> 457 Hz all snaps to 440 Hz, so the integer bin shift crosses several rounding
    # boundaries; each crossing must not cause an overlap-add dropout.
    dur = 6.0
    t = np.arange(int(dur * SR)) / SR
    f = 447.0 + 10.0 * t / dur
    x = 0.3 * np.sin(2 * np.pi * np.cumsum(f) / SR)
    y = snap(x)
    win = int(0.1 * SR)
    mid = slice(5, int(dur / 0.1) - 5)
    drop = sliding_rms_db(y, win)[mid] - sliding_rms_db(x, win)[mid]
    assert drop.min() > -1.5, drop.min()
    assert freq_near(y, 440.0) == pytest.approx(440.0, abs=1.0)
