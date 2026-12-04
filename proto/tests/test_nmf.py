from __future__ import annotations

import numpy as np
from scipy.signal import butter, sosfiltfilt

from gss.nmf import nmf_layers, spectral_centroids

SR = 44100


def _mixed_tones(duration: float = 3.0) -> np.ndarray:
    """Return two tones with a little seeded noise."""
    rng = np.random.default_rng(12)
    t = np.arange(int(duration * SR)) / SR
    return (
        0.5 * np.sin(2 * np.pi * 220.0 * t)
        + 0.25 * np.sin(2 * np.pi * 1760.0 * t)
        + 0.01 * rng.standard_normal(len(t))
    )


def _separated_sources() -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Return a low harmonic source followed by high band-passed noise."""
    half = 2 * SR
    t = np.arange(half) / SR
    tone = sum(np.sin(2 * np.pi * 220.0 * h * t) / h for h in range(1, 7))
    sos = butter(6, [2000.0, 4000.0], btype='bandpass', fs=SR, output='sos')
    noise = sosfiltfilt(sos, np.random.default_rng(34).standard_normal(half))
    noise *= np.sqrt(np.sum(tone ** 2) / np.sum(noise ** 2))
    tone_src = np.concatenate([tone, np.zeros(half)])
    noise_src = np.concatenate([np.zeros(half), noise])
    return tone_src + noise_src, tone_src, noise_src


def test_seed_controls_results():
    x = _mixed_tones(0.5)
    first = nmf_layers(x, SR, k=2, n_fft=1024, hop=256, n_iter=20, seed=5)
    repeat = nmf_layers(x, SR, k=2, n_fft=1024, hop=256, n_iter=20, seed=5)
    different = nmf_layers(x, SR, k=2, n_fft=1024, hop=256, n_iter=20, seed=6)
    assert all(np.array_equal(a, b) for a, b in zip(first[0], repeat[0]))
    assert np.array_equal(first[1], repeat[1])
    assert np.array_equal(first[2], repeat[2])
    assert not np.array_equal(first[1], different[1])


def test_layer_count_and_centroid_order():
    layers, W, _ = nmf_layers(
        _mixed_tones(0.5), SR, k=3, n_fft=1024, hop=256, n_iter=20, seed=7
    )
    centroids = spectral_centroids(W, SR, 1024)
    assert len(layers) == 3
    assert np.all(np.diff(centroids) >= 0.0)


def test_centroid_ranks_tonal_body_with_noise_tail_below_midband():
    # A 220 Hz harmonic body over a weak flat floor must rank below a 1.5-3 kHz band; a linear
    # centroid gets this backwards because the floor's many high bins dominate it.
    n_fft = 4096
    f = np.arange(n_fft // 2 + 1) * SR / n_fft
    body = np.full(len(f), 0.8)
    for h in (1, 2, 3):
        body[np.argmin(np.abs(f - 220.0 * h)) + np.arange(-1, 2)] += 300.0
    band = np.where((f >= 1500.0) & (f <= 3000.0), 1.0, 0.0)
    W = np.stack([band, body], axis=1)
    linear = (f @ W) / W.sum(axis=0)
    assert linear[1] > linear[0]
    c = spectral_centroids(W, SR, n_fft)
    assert c[1] < c[0]


def test_layers_sum_to_input():
    x = _mixed_tones()
    layers, _, _ = nmf_layers(x, SR, k=3, seed=8)
    error = np.max(np.abs(np.sum(layers, axis=0) - x))
    assert error < 1e-5 * np.max(np.abs(x))


def test_separates_harmonic_tone_and_bandpassed_noise():
    x, tone_src, noise_src = _separated_sources()
    layers, _, _ = nmf_layers(x, SR, k=2)
    tone_error = np.sum((layers[0] - tone_src) ** 2) / np.sum(tone_src ** 2)
    noise_error = np.sum((layers[1] - noise_src) ** 2) / np.sum(noise_src ** 2)
    assert tone_error < 0.2
    assert noise_error < 0.2
