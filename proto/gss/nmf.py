"""KL-divergence NMF for spectral timbre layers."""
from __future__ import annotations

import numpy as np

from .stft import istft, stft


def spectral_centroids(W: np.ndarray, sr: int, n_fft: int) -> np.ndarray:
    """Log-frequency (geometric) centroid in Hz of each column of W, ignoring bins below 50 Hz.

    A linear centroid is dominated by weak broadband tails, so a tonal body with a noise floor
    would rank above a genuinely brighter component.
    """
    W = np.asarray(W, dtype=np.float64)
    f = np.arange(W.shape[0], dtype=np.float64) * sr / n_fft
    m = f >= 50.0
    w = W[m]
    return np.exp((np.log(f[m]) @ w) / np.maximum(w.sum(axis=0), 1e-300))


def _fit_nmf(
    V: np.ndarray,
    sr: int,
    k: int,
    n_fft: int,
    n_iter: int,
    seed: int,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Fit and centroid-sort KL NMF, retaining the final unsorted total."""
    rng = np.random.default_rng(seed)
    W = rng.random((V.shape[0], k)) + 0.1
    H = rng.random((k, V.shape[1])) + 0.1
    WH = W @ H
    scale = np.sqrt(V.mean() / WH.mean())
    W *= scale
    H *= scale
    WH *= scale * scale
    eps = 1e-12
    for _ in range(n_iter):
        np.maximum(WH, eps, out=WH)
        np.divide(V, WH, out=WH)
        # (WH.T @ W).T equals W.T @ WH but hits a much faster BLAS path in numpy
        H *= (WH.T @ W).T / W.sum(axis=0)[:, None]
        np.matmul(W, H, out=WH)
        np.maximum(WH, eps, out=WH)
        np.divide(V, WH, out=WH)
        W *= (WH @ H.T) / H.sum(axis=1)[None, :]
        column_sums = W.sum(axis=0)
        W /= column_sums
        H *= column_sums[:, None]
        np.matmul(W, H, out=WH)
    order = np.argsort(spectral_centroids(W, sr, n_fft))
    return W[:, order], H[order], WH


def _resynthesize_layers(
    spectra: list[np.ndarray],
    lengths: list[int],
    W: np.ndarray,
    H: np.ndarray,
    total: np.ndarray,
    n_fft: int,
    hop: int,
) -> list[np.ndarray]:
    """Apply one component mask at a time to every channel spectrum."""
    layers: list[np.ndarray] = []
    eps = 1e-12
    for j in range(H.shape[0]):
        mask = W[:, j, None] * H[j, None, :] / (total + eps)
        if len(spectra) == 1:
            layers.append(istft(
                spectra[0] * mask, n_fft, hop, lengths[0]
            ))
        else:
            layer = np.empty((lengths[0], len(spectra)), dtype=np.float64)
            for channel, (X, length) in enumerate(zip(spectra, lengths)):
                layer[:, channel] = istft(X * mask, n_fft, hop, length)
            layers.append(layer)
        del mask
    return layers


def nmf_layers(
    x: np.ndarray,
    sr: int,
    k: int = 6,
    n_fft: int = 4096,
    hop: int = 1024,
    n_iter: int = 200,
    seed: int = 0,
) -> tuple[list[np.ndarray], np.ndarray, np.ndarray]:
    """Split a mono signal into centroid-sorted NMF timbre layers."""
    x = np.asarray(x, dtype=np.float64)
    X = stft(x, n_fft, hop)
    V = np.abs(X).astype(np.float64) + 1e-10
    W, H, total = _fit_nmf(V, sr, k, n_fft, n_iter, seed)
    del V
    layers = _resynthesize_layers(
        [X], [len(x)], W, H, total, n_fft, hop
    )
    return layers, W, H


def nmf_layers_stereo(
    x: np.ndarray,
    sr: int,
    k: int = 6,
    n_fft: int = 4096,
    hop: int = 1024,
    n_iter: int = 200,
    seed: int = 0,
) -> tuple[list[np.ndarray], np.ndarray, np.ndarray]:
    """Split stereo audio with one NMF fitted to linked channel power."""
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim != 2 or signal.shape[1] != 2:
        raise ValueError('x must have shape (n, 2)')
    spectra = [stft(signal[:, channel], n_fft, hop) for channel in range(2)]
    combined = np.abs(spectra[0]) ** 2
    combined += np.abs(spectra[1]) ** 2
    np.sqrt(combined, out=combined)
    V = combined.astype(np.float64) + 1e-10
    del combined
    W, H, total = _fit_nmf(V, sr, k, n_fft, n_iter, seed)
    del V
    layers = _resynthesize_layers(
        spectra, [len(signal), len(signal)], W, H, total, n_fft, hop
    )
    return layers, W, H
