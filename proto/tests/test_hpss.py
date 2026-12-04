import numpy as np

from gss.hpss import hpss

SR = 44100


def _energy(v):
    return float(np.sum(v ** 2))


def test_sum_reconstructs_input():
    rng = np.random.default_rng(1)
    t = np.arange(SR) / SR
    x = np.sin(2 * np.pi * 800 * t) + 0.1 * rng.standard_normal(SR)
    h, n = hpss(x, SR)
    assert h.shape == x.shape and n.shape == x.shape
    assert np.allclose(h + n, x, atol=1e-12)


def test_sine_is_harmonic():
    t = np.arange(2 * SR) / SR
    x = 0.5 * np.sin(2 * np.pi * 1000 * t)
    h, n = hpss(x, SR)
    assert _energy(h) / _energy(x) > 0.9


def test_pulse_train_is_noise():
    x = np.zeros(3 * SR)
    x[SR // 4::SR // 2] = 1.0
    h, n = hpss(x, SR)
    assert _energy(n) / _energy(x) > 0.9
