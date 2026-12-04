"""Median-filter harmonic / noise separation."""
from __future__ import annotations

import numpy as np
from scipy.ndimage import median_filter

from .stft import istft, stft


def _hpss_core(
    channels: list[np.ndarray],
    sr: int,
    n_fft: int,
    hop: int,
    kernel_time: int,
    kernel_freq: int,
    power: float,
) -> list[np.ndarray]:
    """Apply one linked harmonic mask to one or more audio channels."""
    del sr
    signals = [np.asarray(channel, dtype=np.float64) for channel in channels]
    spectra = [stft(channel, n_fft, hop) for channel in signals]
    if len(spectra) == 1:
        S = np.abs(spectra[0])
    else:
        S = np.zeros(spectra[0].shape, dtype=np.float32)
        for X in spectra:
            S += np.abs(X) ** 2
        np.sqrt(S, out=S)
    H = median_filter(S, size=(1, kernel_time), mode='reflect').astype(np.float64)
    P = median_filter(S, size=(kernel_freq, 1), mode='reflect').astype(np.float64)
    Hp = H ** power
    Mh = Hp / (Hp + P ** power + 1e-12)
    mask = Mh.astype(np.float32)
    del S, H, P, Hp, Mh
    return [
        istft(X * mask, n_fft, hop, len(channel))
        for X, channel in zip(spectra, signals)
    ]


def hpss(
    x: np.ndarray,
    sr: int,
    n_fft: int = 2048,
    hop: int = 512,
    kernel_time: int = 31,
    kernel_freq: int = 31,
    power: float = 2.0,
) -> tuple[np.ndarray, np.ndarray]:
    """Split x into (harmonic, noise) with harmonic + noise == x."""
    x = np.asarray(x, dtype=np.float64)
    harmonic = _hpss_core(
        [x], sr, n_fft, hop, kernel_time, kernel_freq, power
    )[0]
    return harmonic, x - harmonic


def hpss_stereo(
    x: np.ndarray,
    sr: int,
    n_fft: int = 2048,
    hop: int = 512,
    kernel_time: int = 31,
    kernel_freq: int = 31,
    power: float = 2.0,
) -> tuple[np.ndarray, np.ndarray]:
    """Split stereo audio with one power-linked harmonic mask."""
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim != 2 or signal.shape[1] != 2:
        raise ValueError('x must have shape (n, 2)')
    channels = [signal[:, 0], signal[:, 1]]
    harmonic_channels = _hpss_core(
        channels, sr, n_fft, hop, kernel_time, kernel_freq, power
    )
    harmonic = np.column_stack(harmonic_channels)
    noise = np.column_stack([
        channel - harmonic_channel
        for channel, harmonic_channel in zip(channels, harmonic_channels)
    ])
    return harmonic, noise
