"""Snap spectral partials to a musical key (Laroche-Dolson peak-locked phase vocoder)."""
from __future__ import annotations

import math
from collections.abc import Callable
from dataclasses import dataclass

import numpy as np

from .scale import Key, freq_to_midi, snap_midi_array
from .stft import istft, stft

_TWO_PI = 2.0 * math.pi


@dataclass(frozen=True)
class SnapConfig:
    n_fft: int = 16384
    hop: int = 2048
    fmin: float = 50.0
    fmax: float = 5000.0
    peak_rel_db: float = -50.0
    abs_floor: float = 1e-7
    tie_cents: float = 20.0
    strength: float = 1.0
    a4: float = 440.0
    track_tol_bins: int = 3
    # Retune speed (like Auto-Tune): 0 = instant (hard snap, flattens vibrato). Above 0 the
    # applied correction follows the needed one with this time constant, so fast movement
    # such as vibrato passes through while slow drift is still pulled into key.
    retune_ms: float = 0.0
    # Time constant of the pitch centre a partial is snapped from when retune_ms > 0, so
    # vibrato around a note does not flip the target at the halfway point.
    centre_ms: float = 150.0
    # A tracked partial whose pitch moves this far from its centre in one frame is a new
    # note (legato leap, glide), not vibrato: its centre and correction start over.
    centre_jump_semitones: float = 1.0
    # A partial keeps its target note until its centre is this much closer to another
    # note, so a centre hovering at a halfway point does not flip between two notes. It only
    # holds while the centre has settled: after a glide the centre comes down from the old
    # note, and holding then kept the new note on the old side for 0.6 s.
    hysteresis_cents: float = 50.0

    def __post_init__(self) -> None:
        for name in ('retune_ms', 'hysteresis_cents'):
            value = getattr(self, name)
            if not (math.isfinite(value) and value >= 0.0):
                raise ValueError(f'{name} must be finite and non-negative')
        for name in ('centre_ms', 'centre_jump_semitones'):
            value = getattr(self, name)
            if not (math.isfinite(value) and value > 0.0):
                raise ValueError(f'{name} must be finite and positive')


@dataclass
class SnapResult:
    band: np.ndarray
    out_of_band: np.ndarray
    labels: np.ndarray
    n_fft: int
    hop: int
    length: int
    stats: dict


@dataclass
class SnapResultStereo:
    band: np.ndarray
    out_of_band: np.ndarray
    labels: np.ndarray
    n_fft: int
    hop: int
    length: int
    stats: dict


def _match_prev(kp: np.ndarray, kp_prev: np.ndarray, tol: int) -> np.ndarray:
    """Index of the nearest previous peak within tol bins, else -1.

    Matching ignores the snap target so a partial that crosses a tie boundary keeps its phase.
    """
    n = len(kp)
    best = np.full(n, -1, dtype=np.int64)
    best_d = np.full(n, tol + 1, dtype=np.int64)
    lo = np.searchsorted(kp_prev, kp - tol, side='left')
    hi = np.searchsorted(kp_prev, kp + tol, side='right')
    last = len(kp_prev) - 1
    for j in range(2 * tol + 1):
        cand = lo + j
        valid = cand < hi
        if not valid.any():
            break
        ci = np.minimum(cand, last)
        d = np.abs(kp_prev[ci] - kp)
        ok = valid & (d < best_d)
        best = np.where(ok, ci, best)
        best_d = np.where(ok, d, best_d)
    return best


def _region_bounds(mb: np.ndarray, pk: np.ndarray, width: int) -> np.ndarray:
    """Region boundaries (len n+1) in band-local bins; each boundary bin belongs to the right region."""
    n = len(pk)
    if n == 1:
        return np.array([0, width], dtype=np.int64)
    mins = np.minimum.reduceat(mb, pk + 1)[:-1]
    lens = pk[1:] - pk[:-1]
    seg_id = np.repeat(np.arange(n - 1), lens)
    vals = mb[pk[0] + 1:pk[-1] + 1]
    hit = np.flatnonzero(vals == mins[seg_id])
    first = np.searchsorted(seg_id[hit], np.arange(n - 1))
    v = hit[first] + pk[0] + 1
    return np.concatenate(([0], v, [width])).astype(np.int64)


RetuneState = tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray, np.ndarray, np.ndarray]
# A centre whose smoothed lag behind the measured pitch is larger than this is still
# converging (after a glide or leap), so the target is not held by the hysteresis.
_SETTLED_SEMITONES = 0.25


def _retune_step(
    pk: np.ndarray,
    midi_p: np.ndarray,
    in_rng: np.ndarray,
    slow: RetuneState | None,
    key: Key,
    cfg: SnapConfig,
    a_r: float,
    a_c: float,
) -> tuple[np.ndarray, np.ndarray, RetuneState]:
    """One frame of the retune smoother.

    `slow` holds the previous frame's peaks: (bins, pitch centre, applied correction,
    target note, in range, smoothed lag of the pitch behind the centre). Returns (target
    notes, correction in semitones, new state).
    A peak continues a track only if both it and the matched peak are in range and its
    pitch did not jump by more than `centre_jump_semitones`; otherwise it starts over
    with its own pitch as centre and no correction (pulled in at the retune speed).
    """
    n = len(pk)
    centre = midi_p.astype(np.float64).copy()
    corr_prev = np.zeros(n)
    target_prev = np.full(n, np.nan)
    lag_prev = np.zeros(n)
    if slow is not None and n:
        j = _match_prev(pk, slow[0], cfg.track_tol_bins)
        hit = j >= 0
        hit[hit] = slow[4][j[hit]]
        hit &= in_rng
        old = slow[1][j[hit]]
        jump = np.abs(midi_p[hit] - old) > cfg.centre_jump_semitones
        centre[hit] = np.where(jump, midi_p[hit], old + a_c * (midi_p[hit] - old))
        corr_prev[hit] = np.where(jump, 0.0, slow[2][j[hit]])
        target_prev[hit] = np.where(jump, np.nan, slow[3][j[hit]])
        lag_prev[hit] = np.where(jump, 0.0, slow[5][j[hit]])
    # Vibrato averages out of the lag; a centre still coming down from a glide does not.
    lag = lag_prev + a_c * ((midi_p - centre) - lag_prev)
    t_new = snap_midi_array(centre, key, cfg.tie_cents)
    h = cfg.hysteresis_cents / 100.0
    switch = np.abs(centre - t_new) + h < np.abs(centre - target_prev)
    keep = np.isfinite(target_prev) & (np.abs(lag) < _SETTLED_SEMITONES) & ~switch
    t_in = np.where(keep, np.nan_to_num(target_prev), t_new).astype(np.int64)
    correction = corr_prev + a_r * ((t_in - midi_p) - corr_prev)
    state = (pk, centre, correction, t_in.astype(np.float64), in_rng.copy(), lag)
    return t_in, correction, state


def _snap_core(
    spectra: list[np.ndarray],
    sr: int,
    key: Key,
    cfg: SnapConfig,
    extra_semitones_fn: Callable[[np.ndarray], np.ndarray] | None = None,
    want_labels: bool = True,
) -> tuple[list[np.ndarray], list[np.ndarray], np.ndarray, dict]:
    """Snap linked spectral channels using one shared set of decisions.

    With `want_labels=False` the label pass is skipped and `labels` is all -1;
    bands, out-of-band data and stats are unchanged.
    """
    if not spectra:
        raise ValueError('spectra must contain at least one channel')
    N, hop = cfg.n_fft, cfg.hop
    K, M = spectra[0].shape
    if any(X.shape != (K, M) for X in spectra):
        raise ValueError('all spectra must have the same shape')
    k_lo = max(1, math.ceil(cfg.fmin * N / sr))
    k_hi = min(K - 1, math.floor(cfg.fmax * N / sr))
    B = k_hi - k_lo + 1
    if B < 3:
        raise ValueError('analysis band is too narrow')

    band_x = [np.ascontiguousarray(X[k_lo:k_hi + 1].T) for X in spectra]
    out_of_bands = [X.copy() for X in spectra]
    for out_of_band in out_of_bands:
        out_of_band[k_lo:k_hi + 1] = 0
    bands = [np.zeros_like(X) for X in spectra]
    labels = np.full((K, M), -1, dtype=np.int8)

    bins = np.arange(k_lo, k_hi + 1)
    center_t = snap_midi_array(freq_to_midi(bins * sr / N, cfg.a4), key, cfg.tie_cents)
    if want_labels:
        center_pc = (center_t % 12).astype(np.int8)
    thr_rel = 10.0 ** (cfg.peak_rel_db / 20.0)
    omega = _TWO_PI * bins / N
    idx_all = np.arange(B)

    prev: tuple[np.ndarray, np.ndarray] | None = None
    # Retune state per tracked peak, see `_retune_step`.
    slow: RetuneState | None = None
    frame_s = hop / sr
    retune = cfg.retune_ms > 0.0
    a_r = 1.0 - math.exp(-frame_s / (cfg.retune_ms / 1000.0)) if retune else 1.0
    a_c = 1.0 - math.exp(-frame_s / (cfg.centre_ms / 1000.0))
    n_peaks = 0
    w_tot = w_abs = w_sgn = w_chg = 0.0

    for m in range(M):
        xbs = [channel[m] for channel in band_x]
        if len(xbs) == 1:
            mb = np.abs(xbs[0])
        else:
            power = np.zeros(B, dtype=np.float32)
            for xb in xbs:
                magnitude = np.abs(xb)
                power += magnitude * magnitude
            mb = np.sqrt(power)
        thr = max(cfg.abs_floor, float(mb.max()) * thr_rel)
        c = mb[1:-1]
        pk = np.flatnonzero((c > mb[:-2]) & (c >= mb[2:]) & (c >= thr)) + 1
        if pk.size == 0:
            for band, xb in zip(bands, xbs):
                band[k_lo:k_hi + 1, m] = xb
            if want_labels:
                labels[k_lo:k_hi + 1, m] = center_pc
            prev = None
            slow = None
            continue

        n = pk.size
        n_peaks += n
        if m == 0:
            fp = bins[pk] * sr / N
        elif len(xbs) == 1:
            ph1 = np.angle(xbs[0][pk].astype(np.complex128))
            ph0 = np.angle(band_x[0][m - 1, pk].astype(np.complex128))
            om = omega[pk]
            dphi = ph1 - ph0 - om * hop
            dphi -= _TWO_PI * np.rint(dphi / _TWO_PI)
            fp = (om + dphi / hop) * sr / _TWO_PI
        else:
            peak_magnitudes = np.stack([np.abs(xb[pk]) for xb in xbs])
            selected = np.argmax(peak_magnitudes, axis=0)
            ph1 = np.empty(pk.size, dtype=np.float64)
            ph0 = np.empty(pk.size, dtype=np.float64)
            for channel_index, channel in enumerate(band_x):
                use = selected == channel_index
                if np.any(use):
                    channel_peaks = pk[use]
                    ph1[use] = np.angle(
                        channel[m, channel_peaks].astype(np.complex128)
                    )
                    ph0[use] = np.angle(
                        channel[m - 1, channel_peaks].astype(np.complex128)
                    )
            om = omega[pk]
            dphi = ph1 - ph0 - om * hop
            dphi -= _TWO_PI * np.rint(dphi / _TWO_PI)
            fp = (om + dphi / hop) * sr / _TWO_PI

        in_rng = (fp >= cfg.fmin) & (fp <= cfg.fmax)
        fp_safe = np.where(in_rng, fp, 1.0)
        midi_p = freq_to_midi(fp_safe, cfg.a4)
        if retune:
            # Snap from the smoothed pitch centre; apply a smoothed correction.
            t_in, correction, slow = _retune_step(pk, midi_p, in_rng, slow, key, cfg, a_r, a_c)
        else:
            t_in = snap_midi_array(midi_p, key, cfg.tie_cents)
            correction = t_in - midi_p
        if extra_semitones_fn is None:
            t = np.where(in_rng, t_in, center_t[pk])
            ft = fp_safe * 2.0 ** (correction * cfg.strength / 12.0)
        else:
            extra = np.asarray(extra_semitones_fn(t_in), dtype=np.float64)
            if extra.shape != t_in.shape:
                raise ValueError('extra semitones must match the peak array shape')
            extra = np.where(in_rng, extra, 0.0)
            # Labels need whole notes; the frequency follows a fractional shift exactly
            # (for whole-number shifts both are the same as before).
            t = np.where(in_rng, t_in + np.rint(extra).astype(np.int64), center_t[pk])
            ft = fp_safe * 2.0 ** ((correction * cfg.strength + extra) / 12.0)
        shift = np.where(in_rng, ft - fp_safe, 0.0)
        delta = np.rint(shift * N / sr).astype(np.int64)
        dtheta = _TWO_PI * shift * hop / sr

        theta = dtheta
        if prev is not None:
            kp_prev, th_prev = prev
            j = _match_prev(pk, kp_prev, cfg.track_tol_bins)
            th_base = np.where(j >= 0, th_prev[np.maximum(j, 0)], 0.0)
            theta = np.where(in_rng, th_base + dtheta, 0.0)
        theta = (theta + math.pi) % _TWO_PI - math.pi
        prev = (pk, theta)

        w = mb[pk].astype(np.float64) ** 2
        w_in = np.where(in_rng, w, 0.0)
        cents = 1200.0 * np.log2(ft / fp_safe)
        changed = in_rng & ((np.rint(midi_p).astype(np.int64) % 12) != (t % 12))
        w_tot += float(w_in.sum())
        w_abs += float((w_in * np.abs(cents)).sum())
        w_sgn += float((w_in * cents).sum())
        w_chg += float(w_in[changed].sum())

        bounds = _region_bounds(mb, pk, B)
        starts, ends = bounds[:-1], bounds[1:]
        # Frames start at the window edge, so bin k carries a (-1)**k term; a shift of delta bins
        # must flip the sign for odd delta or the track jumps by pi whenever delta changes.
        rot = np.exp(1j * (theta + math.pi * delta))

        reg_len = ends - starts
        dest = idx_all + np.repeat(delta, reg_len)
        ok = (dest >= 0) & (dest < B)
        dest_ok = dest[ok]
        rot_bin = np.repeat(rot.astype(np.complex64), reg_len)[ok]
        for band, xb in zip(bands, xbs):
            yf = np.zeros(B, dtype=np.complex64)
            np.add.at(yf, dest_ok, xb[ok] * rot_bin)
            band[k_lo:k_hi + 1, m] = yf

        if want_labels:
            dest_v = dest[ok]
            e_v = mb[ok]
            pc_v = np.repeat((t % 12).astype(np.int8), reg_len)[ok]
            order = np.lexsort((e_v, dest_v))
            ds = dest_v[order]
            last = np.ones(len(ds), dtype=bool)
            last[:-1] = ds[1:] != ds[:-1]
            lab = center_pc.copy()
            lab[ds[last]] = pc_v[order][last]
            labels[k_lo:k_hi + 1, m] = lab

    stats = {
        'mean_shift_cents': w_abs / w_tot if w_tot > 0 else 0.0,
        'mean_signed_shift_cents': w_sgn / w_tot if w_tot > 0 else 0.0,
        'changed_pc_energy_ratio': w_chg / w_tot if w_tot > 0 else 0.0,
        'peaks_per_frame': n_peaks / M if M else 0.0,
        'n_frames': M,
    }
    del band_x
    return bands, out_of_bands, labels, stats


def snap_to_key(
    x: np.ndarray,
    sr: int,
    key: Key,
    cfg: SnapConfig = SnapConfig(),
    extra_semitones_fn: Callable[[np.ndarray], np.ndarray] | None = None,
    want_labels: bool = True,
) -> SnapResult:
    """Snap every spectral peak in [fmin, fmax] to the nearest in-key note."""
    x = np.asarray(x, dtype=np.float64)
    X = stft(x, cfg.n_fft, cfg.hop)
    bands, out_of_bands, labels, stats = _snap_core(
        [X], sr, key, cfg, extra_semitones_fn, want_labels
    )
    return SnapResult(
        bands[0], out_of_bands[0], labels, cfg.n_fft, cfg.hop, len(x), stats
    )


def snap_to_key_stereo(
    x: np.ndarray,
    sr: int,
    key: Key,
    cfg: SnapConfig = SnapConfig(),
    extra_semitones_fn: Callable[[np.ndarray], np.ndarray] | None = None,
    want_labels: bool = True,
) -> SnapResultStereo:
    """Snap a stereo signal with linked decisions and per-channel data."""
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim != 2 or signal.shape[1] != 2:
        raise ValueError('x must have shape (n, 2)')
    length = len(signal)
    spectra = [stft(signal[:, channel], cfg.n_fft, cfg.hop) for channel in range(2)]
    del signal
    bands, out_of_bands, labels, stats = _snap_core(
        spectra, sr, key, cfg, extra_semitones_fn, want_labels
    )
    del spectra
    band = np.stack(bands)
    del bands
    out_of_band = np.stack(out_of_bands)
    del out_of_bands
    return SnapResultStereo(
        band, out_of_band, labels, cfg.n_fft, cfg.hop, length, stats
    )


def snapped_signal(res: SnapResult) -> np.ndarray:
    """Time-domain signal of the snapped band plus the untouched out-of-band content."""
    return istft(res.band + res.out_of_band, res.n_fft, res.hop, res.length)


def snapped_signal_stereo(res: SnapResultStereo) -> np.ndarray:
    """Return the time-domain linked stereo snapped signal."""
    out = np.empty((res.length, 2), dtype=np.float64)
    for channel in range(2):
        spectrum = res.band[channel] + res.out_of_band[channel]
        out[:, channel] = istft(
            spectrum, res.n_fft, res.hop, res.length
        )
        del spectrum
    return out
