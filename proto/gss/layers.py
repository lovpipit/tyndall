"""Split a snapped spectrum into per-pitch-class layers."""
from __future__ import annotations

import numpy as np

from .scale import NOTE_NAMES, Key
from .snap import SnapResult, SnapResultStereo
from .stft import istft


def layer_names(key: Key) -> list[tuple[int, int, str]]:
    """(1-based degree, pitch class, note name) in scale-degree order."""
    return [(i + 1, pc, NOTE_NAMES[pc]) for i, pc in enumerate(key.pcs)]


def layer_stft(res: SnapResult, pc: int) -> np.ndarray:
    """Band STFT restricted to bins labelled with the given pitch class."""
    return res.band * (res.labels == pc)


def render_layers(res: SnapResult, key: Key) -> dict[str, np.ndarray]:
    """Time-domain layers keyed by note name, plus 'residual'; one layer at a time."""
    out: dict[str, np.ndarray] = {}
    for _, pc, name in layer_names(key):
        out[name] = istft(layer_stft(res, pc), res.n_fft, res.hop, res.length)
    in_key = np.isin(res.labels, np.array(key.pcs))
    rest = res.out_of_band + res.band * ~in_key
    out['residual'] = istft(rest, res.n_fft, res.hop, res.length)
    return out


def render_layers_stereo(
    res: SnapResultStereo, key: Key
) -> dict[str, np.ndarray]:
    """Render linked stereo note layers and residual one layer at a time."""
    out: dict[str, np.ndarray] = {}
    for _, pc, name in layer_names(key):
        mask = res.labels == pc
        layer = np.empty((res.length, 2), dtype=np.float64)
        for channel in range(2):
            spectrum = res.band[channel] * mask
            layer[:, channel] = istft(
                spectrum, res.n_fft, res.hop, res.length
            )
            del spectrum
        out[name] = layer
    in_key = np.isin(res.labels, np.array(key.pcs))
    residual = np.empty((res.length, 2), dtype=np.float64)
    for channel in range(2):
        spectrum = res.out_of_band[channel] + res.band[channel] * ~in_key
        residual[:, channel] = istft(
            spectrum, res.n_fft, res.hop, res.length
        )
        del spectrum
    out['residual'] = residual
    return out


def chroma_per_frame(res: SnapResult | SnapResultStereo) -> np.ndarray:
    """Accumulate snapped-band energy by pitch class; stereo sums both channels' power."""
    if isinstance(res, SnapResultStereo):
        energy = np.abs(res.band[0]) ** 2
        energy += np.abs(res.band[1]) ** 2
    else:
        energy = np.abs(res.band) ** 2
    chroma = np.zeros((energy.shape[1], 12), dtype=np.float64)
    for pc in range(12):
        chroma[:, pc] = np.sum(
            energy * (res.labels == pc), axis=0, dtype=np.float64
        )
    return chroma


def grain_dominant_pc(
    chroma: np.ndarray, hop: int, start: float, length: float
) -> int:
    """Return the dominant pitch class across frame centres in a grain."""
    n_frames = chroma.shape[0]
    lo = max(int(np.ceil(start / hop)), 0)
    hi = min(int(np.floor((start + length) / hop)), n_frames - 1)
    if lo <= hi:
        energy = np.sum(chroma[lo:hi + 1], axis=0, dtype=np.float64)
    else:
        frame = int(np.clip(round((start + length / 2) / hop), 0, n_frames - 1))
        energy = chroma[frame]
    if np.sum(energy, dtype=np.float64) <= 0:
        return -1
    return int(np.argmax(energy))
