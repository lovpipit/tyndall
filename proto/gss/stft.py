"""STFT / ISTFT with a periodic Hann window and centered framing."""
from __future__ import annotations

import numpy as np
from numpy.lib.stride_tricks import sliding_window_view
from scipy.signal import get_window

_CHUNK = 64


def stft(x: np.ndarray, n_fft: int, hop: int) -> np.ndarray:
    """Return complex64 STFT of shape (n_fft//2+1, n_frames)."""
    x = np.asarray(x, dtype=np.float64)
    half = n_fft // 2
    n_frames = -(-len(x) // hop) + 1
    total = (n_frames - 1) * hop + n_fft
    xp = np.zeros(total, dtype=np.float64)
    xp[half:half + len(x)] = x
    win = get_window('hann', n_fft)
    frames = sliding_window_view(xp, n_fft)[::hop]
    out = np.empty((half + 1, n_frames), dtype=np.complex64)
    for i0 in range(0, n_frames, _CHUNK):
        seg = frames[i0:i0 + _CHUNK] * win
        out[:, i0:i0 + len(seg)] = np.fft.rfft(seg, axis=1).T
    return out


def istft(X: np.ndarray, n_fft: int, hop: int, length: int) -> np.ndarray:
    """Inverse of stft; returns float64 of the given length."""
    n_frames = X.shape[1]
    half = n_fft // 2
    total = (n_frames - 1) * hop + n_fft
    win = get_window('hann', n_fft)
    w2 = win * win
    y = np.zeros(total, dtype=np.float64)
    wsum = np.zeros(total, dtype=np.float64)
    for i0 in range(0, n_frames, _CHUNK):
        blk = np.asarray(X[:, i0:i0 + _CHUNK], dtype=np.complex128).T
        fr = np.fft.irfft(blk, n=n_fft, axis=1) * win
        for j in range(fr.shape[0]):
            s = (i0 + j) * hop
            y[s:s + n_fft] += fr[j]
    for m in range(n_frames):
        s = m * hop
        wsum[s:s + n_fft] += w2
    ok = wsum > 1e-8
    y = np.where(ok, y / np.where(ok, wsum, 1.0), 0.0)
    out = y[half:half + length]
    if len(out) < length:
        out = np.concatenate([out, np.zeros(length - len(out))])
    return out
