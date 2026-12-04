"""Per-cell transient detection and transient / harmonic / noise splitting.

Every STFT cell (one frame x one bin) gets a transientness in [0, 1] from two cues:

1. Sudden rise: the cell's level, smoothed over a few neighbouring bins, against the mean
   level of the same bins over the previous frames (silence before the first frame).
   Sustained sound does not jump.
2. Vertical shape: a median comparison. A cell about as loud as its neighbours above and
   below (across frequency) belongs to a broadband event; one about as loud as its
   neighbours before and after (across time) belongs to a sustained sound.
3. Not a spectral peak: a cell standing well above its neighbours across frequency is a
   partial, even when the note is short (plucks, fast arpeggios), so it stays pitched.

Their product is spread one frame back and a few frames forward, so the whole attack and
its first decay move together. Stereo input uses one mask from the combined power of both
channels (linked), and the parts always sum back to the input.

All sizes are in samples and frames tuned at 44.1 kHz; at other rates the times scale.
"""
from __future__ import annotations

from dataclasses import dataclass

import numpy as np
from scipy.ndimage import median_filter, uniform_filter1d

from .stft import istft, stft

_TINY = 1e-20


@dataclass(frozen=True)
class TransientParams:
    """Detector and split settings."""

    n_fft: int = 2048
    hop: int = 512
    rise_db: float = 9.0  # rise over the previous frames that counts as fully transient
    rise_frames: int = 4  # frames averaged as the level before the cell
    freq_smooth: int = 5  # bins averaged before measuring the rise (one bin is too noisy)
    kernel: int = 17  # median length for the vertical / horizontal comparison
    vert_lo: float = 0.3  # vertical share at and below which a cell is not transient
    vert_hi: float = 0.8  # vertical share at and above which the shape cue is full
    # Cells this far below the loudest cell are never transient. A tonal peak bin sits far
    # above broadband sound of the same power, so a small floor would hide quiet clicks.
    floor_db: float = 100.0
    hold: tuple[float, ...] = (0.5, 1.0, 1.0, 0.7, 0.4)  # weights for frames t-1 .. t+3
    # A cell this far (dB) above the median of its frequency neighbourhood starts to count as
    # a partial and is fully one at tonal_hi_db; broadband clicks sit around 0 dB.
    tonal_kernel: int = 9
    tonal_lo_db: float = 4.0
    tonal_hi_db: float = 12.0
    # Harmonic / noise split of what is left, at a finer frequency resolution so low notes
    # resolve into separate partials. A cell is harmonic when its level held over time stands
    # this far (dB) above its neighbourhood across frequency; flat noise sits near 0 dB.
    hn_fft: int = 8192
    hn_hop: int = 1024
    hn_time_kernel: int = 5  # about 0.12 s, so short notes still count as pitched
    hn_freq_kernel: int = 31
    peak_lo_db: float = 3.0
    peak_hi_db: float = 12.0

    def __post_init__(self) -> None:
        if self.n_fft <= 0 or self.hop <= 0 or self.hn_fft <= 0 or self.hn_hop <= 0:
            raise ValueError('FFT sizes and hops must be positive')
        if self.rise_db <= 0.0 or self.rise_frames < 1:
            raise ValueError('rise_db must be positive and rise_frames at least 1')
        if not self.vert_hi > self.vert_lo:
            raise ValueError('vert_hi must be above vert_lo')
        if not self.peak_hi_db > self.peak_lo_db:
            raise ValueError('peak_hi_db must be above peak_lo_db')
        if not self.tonal_hi_db > self.tonal_lo_db:
            raise ValueError('tonal_hi_db must be above tonal_lo_db')


def transient_mask(power: np.ndarray, params: TransientParams = TransientParams()) -> np.ndarray:
    """Return per-cell transientness in [0, 1] for a (bins, frames) power spectrogram."""
    p = np.asarray(power, dtype=np.float64)
    if p.ndim != 2:
        raise ValueError('power must have shape (bins, frames)')
    n_bins, n_frames = p.shape
    if n_bins == 0 or n_frames == 0:
        return np.zeros_like(p)
    smooth = uniform_filter1d(p, size=max(1, params.freq_smooth), axis=0, mode='nearest')
    # The running-sum filter can leave tiny negative values next to silent bins.
    level = 10.0 * np.log10(np.maximum(smooth, 0.0) + _TINY)
    floor = level.max() - params.floor_db
    k = params.rise_frames
    # Treat the signal as starting from silence, so an attack on the first frame counts.
    padded = np.concatenate([np.full((n_bins, k), floor), level], axis=1)
    before = np.zeros_like(level)
    for lag in range(1, k + 1):
        before += padded[:, k - lag:k - lag + n_frames]
    before /= k
    rise = np.clip((level - before) / params.rise_db, 0.0, 1.0)

    mag = np.sqrt(p)
    horizontal = median_filter(mag, size=(1, params.kernel), mode='reflect')
    vertical = median_filter(mag, size=(params.kernel, 1), mode='reflect')
    v2 = vertical * vertical
    share = v2 / (v2 + horizontal * horizontal + _TINY)
    shape = np.clip(
        (share - params.vert_lo) / (params.vert_hi - params.vert_lo), 0.0, 1.0
    )

    around = median_filter(mag, size=(params.tonal_kernel, 1), mode='reflect')
    peak_db = 20.0 * np.log10((mag + 1e-12) / (around + 1e-12))
    tonal = np.clip(
        (peak_db - params.tonal_lo_db) / (params.tonal_hi_db - params.tonal_lo_db), 0.0, 1.0
    )

    raw = rise * shape * (1.0 - tonal)
    raw[level < floor] = 0.0

    held = np.zeros_like(raw)
    for offset, weight in zip(range(-1, len(params.hold) - 1), params.hold):
        if offset < 0:
            np.maximum(held[:, :offset], weight * raw[:, -offset:], out=held[:, :offset])
        elif offset == 0:
            np.maximum(held, weight * raw, out=held)
        elif offset < n_frames:
            np.maximum(held[:, offset:], weight * raw[:, :-offset], out=held[:, offset:])
    return np.clip(held, 0.0, 1.0)


def harmonic_mask(power: np.ndarray, params: TransientParams = TransientParams()) -> np.ndarray:
    """Return per-cell harmonic share in [0, 1] for a (bins, frames) power spectrogram.

    Unlike a plain h / (h + v) soft mask, flat noise gets close to 0 here, so the noise
    part really holds the noise and the parts stay nearly uncorrelated (levels add up).
    """
    mag = np.sqrt(np.asarray(power, dtype=np.float64))
    if mag.size == 0:
        return np.zeros_like(mag)
    held = median_filter(mag, size=(1, params.hn_time_kernel), mode='reflect')
    around = median_filter(mag, size=(params.hn_freq_kernel, 1), mode='reflect')
    peak_db = 20.0 * np.log10((held + 1e-12) / (around + 1e-12))
    return np.clip(
        (peak_db - params.peak_lo_db) / (params.peak_hi_db - params.peak_lo_db), 0.0, 1.0
    )


def _channels(x: np.ndarray) -> tuple[np.ndarray, bool]:
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim == 1:
        return signal[:, None], False
    if signal.ndim == 2 and signal.shape[1] == 2:
        return signal, True
    raise ValueError('x must have shape (n,) or (n, 2)')


def _analyse(
    signal: np.ndarray, n_fft: int, hop: int
) -> tuple[list[np.ndarray], np.ndarray]:
    spectra = [stft(signal[:, c], n_fft, hop) for c in range(signal.shape[1])]
    power = np.zeros(spectra[0].shape, dtype=np.float64)
    for X in spectra:
        power += np.abs(X).astype(np.float64) ** 2
    return spectra, power


def _resynth(
    spectra: list[np.ndarray], mask: np.ndarray, n_fft: int, hop: int, length: int
) -> np.ndarray:
    m = mask.astype(np.float32)
    return np.column_stack([istft(X * m, n_fft, hop, length) for X in spectra])


def _transient_part(signal: np.ndarray, params: TransientParams) -> np.ndarray:
    spectra, power = _analyse(signal, params.n_fft, params.hop)
    return _resynth(
        spectra, transient_mask(power, params), params.n_fft, params.hop, len(signal)
    )


def split_transients(
    x: np.ndarray, sr: int, params: TransientParams = TransientParams()
) -> tuple[np.ndarray, np.ndarray]:
    """Split x into (transient, rest) with transient + rest == x (linked for stereo)."""
    del sr
    signal, stereo = _channels(x)
    if len(signal) == 0:
        empty = np.zeros_like(np.asarray(x, dtype=np.float64))
        return empty, empty.copy()
    transient = _transient_part(signal, params)
    rest = signal - transient
    if not stereo:
        return transient[:, 0], rest[:, 0]
    return transient, rest


def split_three(
    x: np.ndarray, sr: int, params: TransientParams = TransientParams()
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Split x into (transient, harmonic, noise) that sum to x (linked for stereo).

    Transients come out first; the rest is split into harmonic and noise parts with
    `harmonic_mask` at the finer `hn_fft` resolution.
    """
    del sr
    signal, stereo = _channels(x)
    if len(signal) == 0:
        empty = np.zeros_like(np.asarray(x, dtype=np.float64))
        return empty, empty.copy(), empty.copy()
    transient = _transient_part(signal, params)
    rest = signal - transient
    spectra, power = _analyse(rest, params.hn_fft, params.hn_hop)
    harmonic = _resynth(
        spectra, harmonic_mask(power, params), params.hn_fft, params.hn_hop, len(signal)
    )
    noise = rest - harmonic
    if not stereo:
        return transient[:, 0], harmonic[:, 0], noise[:, 0]
    return transient, harmonic, noise
