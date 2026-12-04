"""Key detection and aligning a second sample to the target key (slot B)."""
from __future__ import annotations

from dataclasses import dataclass

import numpy as np

from .measure import pitch_class_profile
from .scale import Key, snap_midi_array
from .snap import SnapConfig, snap_to_key, snap_to_key_stereo, snapped_signal, snapped_signal_stereo
from .transient import split_three

# Krumhansl-Kessler key profiles, tonic first.
_MAJOR = np.array([6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88])
_MINOR = np.array([6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17])

# Below this profile correlation, or this close to the best key with a different set of
# notes, the key counts as not detected (product: fall back to "no shift, snap directly"
# and tell the user).
CONFIDENT_R = 0.75
CONFIDENT_MARGIN = 0.05
_MAKEUP_MAX = 10.0 ** (3.0 / 20.0)


@dataclass(frozen=True)
class KeyGuess:
    """Best-matching key, its profile correlation, and the best key with other notes.

    The relative major / minor share the best key's notes, so the runner-up is the best
    key whose note set differs (that is what alignment would get wrong).
    """

    key: Key
    r: float
    runner_up: Key
    runner_up_r: float

    @property
    def confident(self) -> bool:
        return self.r >= CONFIDENT_R and self.r - self.runner_up_r >= CONFIDENT_MARGIN


def key_scores(profile: np.ndarray) -> list[tuple[float, Key]]:
    """Correlate a 12-bin pitch-class profile with all 24 major / minor keys, best first."""
    p = np.asarray(profile, dtype=np.float64)
    if p.shape != (12,) or np.any(p < 0) or not np.any(p > 0):
        raise ValueError('profile must be 12 non-negative values, not all zero')
    if np.ptp(p) == 0.0:
        # A flat profile matches every key equally (correlation undefined).
        return [(0.0, Key(root, mode)) for mode in ('major', 'minor') for root in range(12)]
    scores = []
    for root in range(12):
        scores.append((float(np.corrcoef(p, np.roll(_MAJOR, root))[0, 1]), Key(root, 'major')))
        scores.append((float(np.corrcoef(p, np.roll(_MINOR, root))[0, 1]), Key(root, 'minor')))
    scores.sort(key=lambda item: -item[0])
    return scores


_NO_KEY = KeyGuess(Key(0, 'major'), 0.0, Key(0, 'major'), 0.0)


def detect_key(x: np.ndarray, sr: int) -> KeyGuess:
    """Guess the key of mono or stereo audio from its peak-energy pitch-class profile.

    Silence or input without peaks gives a guess that is not confident.
    """
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim == 2 and signal.shape[1] == 1:
        signal = signal[:, 0]
    if len(signal) == 0:
        return _NO_KEY
    profile, _ = pitch_class_profile(signal, sr)
    if not np.any(profile > 0):
        return _NO_KEY
    scores = key_scores(profile)
    r1, k1 = scores[0]
    r2, k2 = next(((r, k) for r, k in scores[1:] if set(k.pcs) != set(k1.pcs)), (r1, k1))
    return KeyGuess(k1, r1, k2, r2)


def _signed(semitones: int) -> int:
    """Map a shift to the nearest equivalent in [-6, 5]."""
    return (semitones + 6) % 12 - 6


def align_shift(src: Key, dst: Key, mode: str = 'relative') -> int:
    """Semitones to move a sample in `src` before snapping it to `dst`.

    relative: the shift whose pitch set equals the target's (F minor -> C major: +4,
    which makes A minor, 0 notes changed); falls back to tonic when no shift does.
    tonic: tonic onto tonic (the major / minor colour may change).
    none: no shift; the sample is snapped as it is.
    """
    if mode == 'none':
        return 0
    if mode == 'relative':
        target = set(dst.pcs)
        for shift in sorted(range(-6, 6), key=abs):
            if {(pc + shift) % 12 for pc in src.pcs} == target:
                return shift
        mode = 'tonic'
    if mode == 'tonic':
        return _signed(dst.root_pc - src.root_pc)
    raise ValueError("mode must be 'relative', 'tonic' or 'none'")


# Retune speed needs frames short enough to follow vibrato (a 5-6 Hz vibrato lasts about
# 180 ms); the long default window turns vibrato into steady sidebands that get snapped flat
# whatever the speed. The hop is short too: the time constant only holds when it is well
# above one hop, and peaks move less between frames, so tracks do not break.
RETUNE_FFT = 4096
RETUNE_HOP_DIV = 16
# Transients are snapped with short frames: long ones would smear the attacks (measured on a
# fast arpeggio: 16384 points pulls it fully into key but halves the attack energy).
TRANSIENT_FFT = 2048


def _snap_part(part: np.ndarray, sr: int, key: Key, cfg: SnapConfig,
               extra=None) -> np.ndarray:
    """Snap one part (mono or linked stereo) and restore lost level (at most +3 dB)."""
    if part.ndim == 2:
        moved = snapped_signal_stereo(
            snap_to_key_stereo(part, sr, key, cfg, extra, want_labels=False)
        )
    else:
        moved = snapped_signal(snap_to_key(part, sr, key, cfg, extra, want_labels=False))
    rms_in = float(np.sqrt(np.mean(part ** 2)))
    rms_out = float(np.sqrt(np.mean(moved ** 2)))
    if rms_out > 0.0 and rms_in > 0.0:
        moved *= min(max(rms_in / rms_out, 1.0), _MAKEUP_MAX)
    return moved


def align_to_key(
    x: np.ndarray,
    sr: int,
    src: Key | None,
    dst: Key,
    mode: str = 'relative',
    strength: float = 1.0,
    noise_strength: float = 0.0,
    retune_ms: float = 0.0,
    snap_fft: int | None = None,
    transient_strength: float = 0.0,
) -> np.ndarray:
    """Prepare a slot: move the pitched part into `dst` (shift by `align_shift`, then snap).

    `src=None` means the key was not detected: no shift, snap directly. Noise is not
    shifted (no note names) and is snapped straight into the target key only by
    `noise_strength` (0-1; pitched, metallic or resonant noise); the faint pitched remains
    in the noise part therefore land on the nearest target notes rather than following
    the alignment shift. Transients are snapped only by `transient_strength` (short frames,
    so attacks stay fairly sharp). `retune_ms` is the retune speed for the pitched part
    (0 = instant); with it the snap uses `RETUNE_FFT`-point frames unless `snap_fft` says
    otherwise, so the fast end changes resolution between 0 and the smallest speed. The
    parts come from soft masks and overlap, so the sum is level-matched to the input once
    more at the end (at most +3 dB).
    """
    for name, value in (('strength', strength), ('noise_strength', noise_strength),
                        ('transient_strength', transient_strength)):
        if not 0.0 <= value <= 1.0:
            raise ValueError(f'{name} must be in [0, 1]')
    if not retune_ms >= 0.0:
        raise ValueError('retune_ms must be non-negative')
    if mode not in ('relative', 'tonic', 'none'):
        raise ValueError("mode must be 'relative', 'tonic' or 'none'")
    if snap_fft is not None and (snap_fft < 256 or snap_fft & (snap_fft - 1)):
        raise ValueError('snap_fft must be a power of two of at least 256')
    signal = np.asarray(x, dtype=np.float64)
    shape = signal.shape
    if signal.ndim == 2 and signal.shape[1] == 1:
        signal = signal[:, 0]
    if len(signal) == 0:
        return signal.reshape(shape).copy()
    transient, harmonic, noise = split_three(signal, sr)
    if src is None:
        src, mode = dst, 'none'
    shift = align_shift(src, dst, mode)

    def extra(t_in: np.ndarray) -> np.ndarray:
        # Snap in the source key, shift, then land on the nearest target-key note.
        return snap_midi_array(t_in + shift, dst) - t_in

    n_fft = snap_fft or (RETUNE_FFT if retune_ms > 0.0 else SnapConfig.n_fft)
    hop = n_fft // (RETUNE_HOP_DIV if retune_ms > 0.0 else 8)
    cfg = SnapConfig(n_fft=n_fft, hop=hop, fmin=30.0, fmax=0.45 * sr,
                     strength=strength, retune_ms=retune_ms)
    out = _snap_part(harmonic, sr, src, cfg, extra)
    if transient_strength > 0.0:
        transient_cfg = SnapConfig(n_fft=TRANSIENT_FFT, hop=TRANSIENT_FFT // 8, fmin=30.0,
                                   fmax=0.45 * sr, strength=transient_strength)
        transient = _snap_part(transient, sr, dst, transient_cfg)
    out += transient
    if noise_strength > 0.0:
        noise_cfg = SnapConfig(fmin=30.0, fmax=0.45 * sr, strength=noise_strength)
        noise = _snap_part(noise, sr, dst, noise_cfg)
    out += noise
    rms_in = float(np.sqrt(np.mean(signal ** 2)))
    rms_out = float(np.sqrt(np.mean(out ** 2)))
    if rms_out > 0.0 and rms_in > 0.0:
        out *= min(max(rms_in / rms_out, 1.0), _MAKEUP_MAX)
    return out.reshape(shape)
