"""Spectral tile granular synthesis."""
from __future__ import annotations

import math
from dataclasses import dataclass
from functools import lru_cache
from typing import Callable

import numpy as np

from .granular import _octave
from .scale import Key, diatonic_shift_semitones
from .snap import _region_bounds
from .stft import istft, stft

_TWO_PI = 2.0 * math.pi
_DEN_FLOOR = 1e-6


@dataclass(frozen=True)
class TileParams:
    """Parameters for a spectral tile cloud."""

    n_fft: int = 8192
    hop: int = 1024
    fmin: float = 40.0
    band_semitones: int = 1
    tile_ms: float = 250.0
    tile_jitter: float = 0.3
    overlap: float = 2.0
    time_spread_s: float = 0.3
    scan_start: float = 0.0
    scan_end: float = 1.0
    degree_jitter: int = 0
    octave_prob: float = 0.0
    gate: str = 'all'
    threshold_db: float = -30.0
    knee_db: float = 6.0
    phase: str = 'locked'
    stereo: bool = True
    stereo_mode: str = 'linked'


@dataclass(frozen=True, eq=False)
class TileAlt:
    """A second source for probability morphing.

    Each tile reads from `signal` instead of the main source with probability
    `prob(t, centre_hz)`, where t is the tile's centre in output seconds. `signal` has its
    own normalized scan range, so both sources can be followed at the same percentage.
    """

    signal: np.ndarray
    scan_start: float
    scan_end: float
    prob: Callable[[float, float], float]


@dataclass
class _AltData:
    srcs: list[np.ndarray]
    inst_freqs: list[np.ndarray]
    psis: list[np.ndarray]
    n_src_frames: int
    scan_start: float
    scan_end: float
    prob: Callable[[float, float], float]


def band_layout(
    n_fft: int,
    sr: int,
    key: Key,
    fmin: float,
    band_semitones: int,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Return band centers, MIDI notes, and log-frequency crossfade weights."""
    if fmin <= 0 or band_semitones <= 0:
        raise ValueError('fmin and band_semitones must be positive')
    midi_lo = 69.0 + 12.0 * math.log2(fmin / 440.0)
    midi_hi = 69.0 + 12.0 * math.log2((sr / 2.0) / 440.0)
    step = int(band_semitones)
    n_lo = key.root_pc + math.floor((midi_lo - key.root_pc) / step) * step
    n_hi = key.root_pc + math.ceil((midi_hi - key.root_pc) / step) * step
    notes = np.arange(n_lo, n_hi + 1, step, dtype=np.int64)
    centers = 440.0 * 2.0 ** ((notes.astype(np.float64) - 69.0) / 12.0)

    freqs = np.arange(n_fft // 2 + 1, dtype=np.float64) * sr / n_fft
    weights = np.zeros((len(notes), len(freqs)), dtype=np.float64)
    cols = np.flatnonzero((freqs >= fmin) & (freqs > 0.0))
    if cols.size == 0:
        return centers, notes, weights
    pos = np.searchsorted(centers, freqs[cols], side='right') - 1
    below = pos < 0
    above = pos >= len(centers) - 1
    weights[0, cols[below]] = 1.0
    weights[-1, cols[above]] = 1.0
    mid = ~(below | above)
    i = pos[mid]
    j = cols[mid]
    x = np.log(freqs[j] / centers[i]) / np.log(centers[i + 1] / centers[i])
    weights[i, j] = np.cos(math.pi * x / 2.0) ** 2
    weights[i + 1, j] = np.sin(math.pi * x / 2.0) ** 2
    return centers, notes, weights


def gate_mask(M: np.ndarray, threshold_db: float, knee_db: float) -> np.ndarray:
    """Return a frame-relative soft or hard spectral gate mask."""
    mag = np.asarray(M, dtype=np.float64)
    frame_max = mag.max(axis=0, keepdims=True)
    ratio = np.zeros_like(mag)
    np.divide(mag, frame_max, out=ratio, where=frame_max > 0.0)
    rel = np.full_like(mag, -np.inf)
    np.log10(ratio, out=rel, where=ratio > 0.0)
    rel *= 20.0
    if knee_db <= 0.0:
        out = (rel >= threshold_db).astype(np.float64)
    else:
        lo = threshold_db - knee_db / 2.0
        out = np.clip((rel - lo) / knee_db, 0.0, 1.0)
    out[mag == 0.0] = 0.0
    return out


@lru_cache(maxsize=None)
def _tile_window(length: int) -> np.ndarray:
    return np.hanning(length + 2)[1:-1]


def _tile_length(params: TileParams, sr: int, rng: np.random.Generator, limit: int) -> int:
    scale = 1.0 + rng.uniform(-params.tile_jitter, params.tile_jitter)
    length = max(2, round(params.tile_ms / 1000.0 * sr / params.hop * scale))
    return min(length, limit)


def _analyze_channel(
    signal: np.ndarray, sr: int, n_fft: int, hop: int
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """Return STFT, magnitude, instantaneous frequency, and phase-locking phase."""
    X = stft(signal, n_fft, hop)
    magnitude = np.abs(X).astype(np.float64)
    phase = np.angle(X).astype(np.float64)
    n_bins, n_frames = X.shape
    omega = _TWO_PI * np.arange(n_bins, dtype=np.float64) / n_fft
    inst_freq = np.empty_like(magnitude)
    inst_freq[:, 0] = np.arange(n_bins, dtype=np.float64) * sr / n_fft
    if n_frames > 1:
        dphase = phase[:, 1:] - phase[:, :-1] - omega[:, None] * hop
        dphase = (dphase + math.pi) % _TWO_PI - math.pi
        inst_freq[:, 1:] = (
            omega[:, None] + dphase / hop
        ) * sr / _TWO_PI
    psi = phase + math.pi * np.arange(n_bins, dtype=np.float64)[:, None]
    return X, magnitude, inst_freq, psi


def _render_tiles(
    srcs: list[np.ndarray],
    inst_freqs: list[np.ndarray],
    psis: list[np.ndarray],
    weights: np.ndarray,
    notes: np.ndarray,
    supports: list[tuple[int, int] | None],
    sr: int,
    key: Key,
    params: TileParams,
    seed: int,
    stream: int,
    phase_streams: tuple[int, ...],
    n_out_frames: int,
    kmin: int,
    band_programs: list[tuple[float, float, float, float] | None] | None = None,
    alt: _AltData | None = None,
    centers: np.ndarray | None = None,
) -> list[np.ndarray]:
    """Render channels with one shared tile schedule and winning-tile map.

    With `alt`, each tile first draws whether it reads from the alternative source.
    """
    if not srcs or not (
        len(srcs) == len(inst_freqs) == len(psis) == len(phase_streams)
    ):
        raise ValueError('channel data and phase streams must have the same length')
    n_bins, n_src_frames = srcs[0].shape
    shape = (n_bins, n_out_frames)
    nums: list[np.ndarray | None] = [
        np.zeros(shape, dtype=np.float64) for _ in srcs
    ]
    den = np.zeros(shape, dtype=np.float64)
    best_c = np.full(shape, -1.0, dtype=np.float64)
    best_ifs: list[np.ndarray | None] = [
        np.zeros(shape, dtype=np.float64) for _ in srcs
    ]
    best_psis: list[np.ndarray | None] = [
        np.zeros(shape, dtype=np.float64) for _ in srcs
    ]
    best_id = np.full(shape, -1, dtype=np.int32)
    best_loud = np.zeros(shape, dtype=bool) if len(srcs) > 1 else None
    tile_id = 0
    in_key = frozenset(key.pcs)
    spread_f = params.time_spread_s * sr / params.hop

    for band, support in enumerate(supports):
        if support is None:
            continue
        lo, hi = support
        program = None if band_programs is None else band_programs[band]
        if program is not None:
            offset_f = program[0] * sr / params.hop
            speed_mult, spray_mult, gain = program[1:]
            gain_power = gain * gain
        rng = np.random.default_rng([seed, stream, band])
        pos = 0.0
        start = 0
        while start < n_out_frames:
            length = _tile_length(params, sr, rng, n_out_frames)
            t_srcs, t_ifs, t_psis, t_frames = srcs, inst_freqs, psis, n_src_frames
            scan0, scan1 = params.scan_start, params.scan_end
            if alt is not None:
                if centers is None:
                    raise ValueError('band centres are needed with an alternative source')
                t_mid = (start + 0.5 * length) * params.hop / sr
                if rng.random() < alt.prob(t_mid, float(centers[band])):
                    t_srcs, t_ifs, t_psis = alt.srcs, alt.inst_freqs, alt.psis
                    t_frames = alt.n_src_frames
                    scan0, scan1 = alt.scan_start, alt.scan_end
            n = min(length, n_out_frames - start, t_frames)
            envelope = _tile_window(length)[:n]

            if params.time_spread_s < 0.0:
                last = max(t_frames - length, 0)
                source_start = int(rng.integers(0, last + 1))
            elif program is None:
                scan = scan0 + (
                    (scan1 - scan0)
                    * start
                    / max(n_out_frames - 1, 1)
                )
                source_start = round(
                    scan * (t_frames - 1) + rng.uniform(-spread_f, spread_f)
                )
            else:
                scan = scan0 + (
                    (scan1 - scan0)
                    * start
                    / max(n_out_frames - 1, 1)
                    * speed_mult
                )
                source_start = round(
                    scan * (t_frames - 1)
                    + offset_f
                    + rng.uniform(-spread_f * spray_mult, spread_f * spray_mult)
                )
            source_start = min(max(int(source_start), 0), t_frames - n)

            semis = 0
            if (
                params.band_semitones == 1
                and int(notes[band]) % 12 in in_key
                and params.degree_jitter > 0
            ):
                steps = int(
                    rng.integers(-params.degree_jitter, params.degree_jitter + 1)
                )
                semis = diatonic_shift_semitones(int(notes[band]) % 12, steps, key)
            if params.octave_prob > 0.0:
                semis += _octave(rng, params.octave_prob)
            ratio = 2.0 ** (semis / 12.0)
            if semis != 0:
                first = max(kmin, math.ceil(lo * ratio - 1e-9))
                last = min(n_bins - 1, math.floor(hi * ratio + 1e-9))
                if first > last:
                    # A narrow low band can map between two bins; keep it in place rather than drop it.
                    semis, ratio = 0, 1.0

            if semis == 0:
                row_start, row_stop = lo, hi + 1
                band_weight = weights[band, row_start:row_stop]
                source_slice = slice(source_start, source_start + n)
                mags = [src[row_start:row_stop, source_slice] for src in t_srcs]
                freqs = [
                    inst_freq[row_start:row_stop, source_slice]
                    for inst_freq in t_ifs
                ]
                phases = [psi[row_start:row_stop, source_slice] for psi in t_psis]
            else:
                target_bins = np.arange(first, last + 1)
                source_pos = np.clip(target_bins / ratio, lo, hi)
                i0 = np.floor(source_pos).astype(np.int64)
                i1 = np.minimum(i0 + 1, n_bins - 1)
                frac = (source_pos - i0)[:, None]
                source_slice = slice(source_start, source_start + n)
                mags = [
                    src[i0, source_slice] * (1.0 - frac)
                    + src[i1, source_slice] * frac
                    for src in t_srcs
                ]
                band_weight = (
                    weights[band, i0] * (1.0 - frac[:, 0])
                    + weights[band, i1] * frac[:, 0]
                )
                freqs = [
                    inst_freq[i0, source_slice] * (1.0 - frac)
                    + inst_freq[i1, source_slice] * frac
                    for inst_freq in t_ifs
                ]
                nearest = np.rint(source_pos).astype(np.int64)
                phases = [psi[nearest, source_slice] for psi in t_psis]
                row_start, row_stop = first, last + 1

            contributions = [
                envelope[None, :] * band_weight[:, None] * mag * mag
                for mag in mags
            ]
            if program is not None and gain_power != 1.0:
                contributions = [c * gain_power for c in contributions]
            block = np.s_[row_start:row_stop, start:start + n]
            for channel, contribution in enumerate(contributions):
                num = nums[channel]
                assert num is not None
                num[block] += contribution
            den[block] += envelope[None, :] * band_weight[:, None]
            best_block = best_c[block]
            total_contribution = contributions[0]
            if len(contributions) > 1:
                total_contribution = total_contribution + contributions[1]
            take = total_contribution > best_block
            np.copyto(best_block, total_contribution, where=take)
            for channel, (freq, phase) in enumerate(zip(freqs, phases)):
                best_if = best_ifs[channel]
                best_psi = best_psis[channel]
                assert best_if is not None and best_psi is not None
                np.copyto(best_if[block], freq * ratio, where=take)
                np.copyto(best_psi[block], phase, where=take)
            np.copyto(best_id[block], tile_id, where=take)
            if best_loud is not None:
                np.copyto(best_loud[block], contributions[1] > contributions[0], where=take)
            tile_id += 1

            interval = np.clip(
                length / params.overlap * rng.uniform(0.8, 1.2),
                1.0,
                length,
            )
            pos += float(interval)
            start = round(pos)

    del best_c
    if best_loud is not None:
        return _rebuild_linked(nums, den, best_ifs, best_psis, best_id, best_loud,
                               params, sr, seed, n_out_frames)
    rendered = []
    for channel, phase_stream in enumerate(phase_streams):
        num = nums[channel]
        best_if = best_ifs[channel]
        best_psi = best_psis[channel]
        assert num is not None and best_if is not None and best_psi is not None
        power = np.zeros_like(num)
        np.divide(num, den, out=power, where=den > _DEN_FLOOR)
        tiled_mag = np.sqrt(power, out=power)
        nums[channel] = None
        del num
        if params.phase == 'random':
            # Random-phase frames add incoherently in overlap-add: Hann OLA then keeps only
            # hop/n_fft of the power, so restore it.
            tiled_mag *= math.sqrt(params.n_fft / params.hop)
            phase_rng = np.random.default_rng([seed, phase_stream, 1_000_000])
            phase_out = phase_rng.uniform(
                -math.pi, math.pi, (n_bins, n_out_frames)
            )
        else:
            psi_out = np.empty_like(tiled_mag)
            for frame in range(n_out_frames):
                mb = np.ascontiguousarray(tiled_mag[:, frame], dtype=np.float64)
                center = mb[1:-1]
                peaks = np.flatnonzero(
                    (center > mb[:-2]) & (center >= mb[2:]) & (center > 0.0)
                ) + 1
                if peaks.size == 0:
                    psi_out[:, frame] = best_psi[:, frame]
                    continue
                if frame == 0:
                    peak_phase = best_psi[peaks, frame]
                else:
                    peak_phase = (
                        psi_out[peaks, frame - 1]
                        + _TWO_PI * best_if[peaks, frame] * params.hop / sr
                    )
                bounds = _region_bounds(mb, peaks, n_bins)
                region = np.repeat(np.arange(len(peaks)), np.diff(bounds))
                locked = peak_phase[region] + (
                    best_psi[:, frame] - best_psi[peaks, frame][region]
                )
                # Lock a bin to its peak only if both came from the same tile; bins won by
                # another tile carry an unrelated source phase and advance on their own IF.
                same = best_id[:, frame] == best_id[peaks, frame][region]
                if frame == 0:
                    free = best_psi[:, frame]
                else:
                    free = (
                        psi_out[:, frame - 1]
                        + _TWO_PI * best_if[:, frame] * params.hop / sr
                    )
                psi_out[:, frame] = np.where(same, locked, free)
                psi_out[:, frame] = (
                    (psi_out[:, frame] + math.pi) % _TWO_PI - math.pi
                )
            bins = np.arange(n_bins, dtype=np.float64)[:, None]
            phase_out = psi_out - math.pi * bins
        best_ifs[channel] = None
        best_psis[channel] = None
        del best_if, best_psi
        out = np.empty(tiled_mag.shape, dtype=np.complex128)
        np.cos(phase_out, out=out.real)
        np.sin(phase_out, out=out.imag)
        out *= tiled_mag
        rendered.append(out)
    return rendered


def _rebuild_linked(nums, den, best_ifs, best_psis, best_id, best_loud, params, sr, seed, n_out_frames):
    """One phase rebuild for both channels: psi_c = offset + psi_src_c, with a shared offset field.

    The offset is propagated on the louder channel of the winning tile (its IF and its previous
    output phase), so the output inter-channel phase difference equals that of the winning tile's
    source at every bin and frame, and cannot drift as two independent IF integrators would.
    """
    n_bins = den.shape[0]
    mags = []
    for k in range(len(nums)):
        power = np.zeros_like(nums[k])
        np.divide(nums[k], den, out=power, where=den > _DEN_FLOOR)
        nums[k] = None
        mags.append(np.sqrt(power, out=power))
    if params.phase == 'random':
        for m in mags:
            m *= math.sqrt(params.n_fft / params.hop)
        offset = np.random.default_rng([seed, 0, 1_000_000]).uniform(
            -math.pi, math.pi, (n_bins, n_out_frames))
        for p in best_psis:
            p += offset
        psi = best_psis
    else:
        combined = np.sqrt(mags[0] * mags[0] + mags[1] * mags[1])
        psi = best_psis
        for frame in range(n_out_frames):
            src = [p[:, frame].copy() for p in best_psis]
            mb = np.ascontiguousarray(combined[:, frame])
            peaks = np.flatnonzero((mb[1:-1] > mb[:-2]) & (mb[1:-1] >= mb[2:]) & (mb[1:-1] > 0.0)) + 1
            if frame == 0 or peaks.size == 0:
                for k in range(2):
                    psi[k][:, frame] = src[k]
                continue
            loud = best_loud[:, frame]
            src_loud = np.where(loud, src[1], src[0])
            if_loud = np.where(loud, best_ifs[1][:, frame], best_ifs[0][:, frame])
            prev_loud = np.where(loud, psi[1][:, frame - 1], psi[0][:, frame - 1])
            advanced = prev_loud + _TWO_PI * if_loud * params.hop / sr
            bounds = _region_bounds(mb, peaks, n_bins)
            region = np.repeat(np.arange(len(peaks)), np.diff(bounds))
            same = best_id[:, frame] == best_id[peaks, frame][region]
            offset = np.where(same, (advanced[peaks] - src_loud[peaks])[region], advanced - src_loud)
            offset = np.where(mb > 0.0, offset, 0.0)  # silent bins: loud channel is a tie, keep L/R symmetric
            for k in range(2):
                psi[k][:, frame] = (offset + src[k] + math.pi) % _TWO_PI - math.pi
    bins = np.arange(n_bins, dtype=np.float64)[:, None]
    rendered = []
    for k in range(2):
        phase_out = psi[k] - math.pi * bins
        out = np.empty(phase_out.shape, dtype=np.complex128)
        np.cos(phase_out, out=out.real)
        np.sin(phase_out, out=out.imag)
        out *= mags[k]
        rendered.append(out)
    return rendered


def _split_sources(
    spectra: list[np.ndarray],
    magnitudes: list[np.ndarray],
    decision_magnitude: np.ndarray,
    params: TileParams,
    kmin: int,
) -> tuple[list[np.ndarray], list[np.ndarray]]:
    """Apply one gate decision to per-channel magnitudes and complex spectra."""
    gate = gate_mask(
        decision_magnitude, params.threshold_db, params.knee_db
    )
    if params.gate == 'all':
        srcs = list(magnitudes)
        inplaces = [np.zeros_like(X) for X in spectra]
    elif params.gate == 'strong':
        srcs = [magnitude * gate for magnitude in magnitudes]
        inplaces = [X * (1.0 - gate) for X in spectra]
    else:
        srcs = [magnitude * (1.0 - gate) for magnitude in magnitudes]
        inplaces = [X * gate for X in spectra]
    del gate
    for src, inplace, X in zip(srcs, inplaces, spectra):
        src[:kmin] = 0.0
        inplace[:kmin] = X[:kmin]
    return srcs, inplaces


def _add_inplace(
    tiled: np.ndarray,
    inplace: np.ndarray,
    alt_inplaces: list[np.ndarray] | None,
    channel: int,
    alt: TileAlt | None,
    n_out_frames: int,
    hop: int,
    sr: int,
    fmin: float,
) -> None:
    """Add the untiled part (bins below fmin, gated-out cells) of one or both sources.

    The two sources are unrelated, so they are mixed with power weights sqrt(1-p), sqrt(p).
    """
    shared = min(n_out_frames, inplace.shape[1])
    if alt is None or alt_inplaces is None:
        tiled[:, :shared] += inplace[:, :shared]
        return
    other = alt_inplaces[channel]
    frames = min(n_out_frames, max(shared, other.shape[1]))
    times = np.arange(frames) * hop / sr
    p = np.clip(np.array([alt.prob(float(t), fmin) for t in times]), 0.0, 1.0)
    tiled[:, :shared] += inplace[:, :shared] * np.sqrt(1.0 - p[:shared])
    alt_shared = min(frames, other.shape[1])
    tiled[:, :alt_shared] += other[:, :alt_shared] * np.sqrt(p[:alt_shared])


def tile_cloud(
    x: np.ndarray,
    sr: int,
    key: Key,
    params: TileParams,
    seed: int,
    out_len: int | None = None,
    band_program: Callable[[float], tuple[float, float, float, float]] | None = None,
    alt: TileAlt | None = None,
) -> np.ndarray:
    """Render a deterministic spectral tile cloud.

    Linked stereo ignores ``params.stereo`` and always returns the two source channels.
    ``band_program`` maps each band centre in Hz to source offset seconds, scan speed,
    spray multiplier, and amplitude gain. A speed of zero freezes the band. Position
    controls have no effect when ``params.time_spread_s < 0``. ``alt`` lets each tile
    come from a second source instead (see `TileAlt`); it must have the same channel
    layout as ``x``.
    """
    if params.gate not in {'all', 'strong', 'weak'}:
        raise ValueError("gate must be 'all', 'strong', or 'weak'")
    if params.phase not in {'locked', 'random'}:
        raise ValueError("phase must be 'locked' or 'random'")
    if params.stereo_mode not in {'linked', 'mono_wide'}:
        raise ValueError("stereo_mode must be 'linked' or 'mono_wide'")
    if params.overlap <= 0.0 or params.tile_ms <= 0.0:
        raise ValueError('overlap and tile_ms must be positive')

    signal = np.asarray(x, dtype=np.float64)
    linked = (
        signal.ndim == 2
        and signal.shape[1] == 2
        and params.stereo_mode == 'linked'
    )
    if signal.ndim == 2 and not linked:
        signal = signal.mean(axis=1)
    if signal.ndim != 1 and not linked:
        raise ValueError('x must be mono or two-dimensional audio')
    length = len(signal) if out_len is None else int(out_len)
    if length < 0:
        raise ValueError('out_len must be non-negative')

    n_fft, hop = params.n_fft, params.hop
    channel_signals = [signal[:, 0], signal[:, 1]] if linked else [signal]
    analyses = [
        _analyze_channel(channel_signal, sr, n_fft, hop)
        for channel_signal in channel_signals
    ]
    spectra = [analysis[0] for analysis in analyses]
    magnitudes = [analysis[1] for analysis in analyses]
    inst_freqs = [analysis[2] for analysis in analyses]
    psis = [analysis[3] for analysis in analyses]
    del analyses
    n_bins, n_src_frames = spectra[0].shape
    if linked:
        decision_magnitude = magnitudes[0] * magnitudes[0]
        decision_magnitude += magnitudes[1] * magnitudes[1]
        np.sqrt(decision_magnitude, out=decision_magnitude)
    else:
        decision_magnitude = magnitudes[0]
    kmin = min(n_bins, max(0, math.ceil(params.fmin * n_fft / sr)))
    srcs, inplaces = _split_sources(
        spectra, magnitudes, decision_magnitude, params, kmin
    )
    del decision_magnitude, spectra, magnitudes

    alt_data = None
    alt_inplaces = None
    if alt is not None:
        alt_signal = np.asarray(alt.signal, dtype=np.float64)
        if alt_signal.ndim == 2 and not linked:
            alt_signal = alt_signal.mean(axis=1)
        if alt_signal.ndim != signal.ndim:
            raise ValueError('alt.signal must have the same channel layout as x')
        alt_channels = [alt_signal[:, 0], alt_signal[:, 1]] if linked else [alt_signal]
        alt_analyses = [
            _analyze_channel(channel_signal, sr, n_fft, hop) for channel_signal in alt_channels
        ]
        alt_mags = [analysis[1] for analysis in alt_analyses]
        alt_decision = alt_mags[0] * alt_mags[0]
        if linked:
            alt_decision = alt_decision + alt_mags[1] * alt_mags[1]
        alt_srcs, alt_inplaces = _split_sources(
            [analysis[0] for analysis in alt_analyses], alt_mags, np.sqrt(alt_decision),
            params, kmin,
        )
        alt_data = _AltData(
            alt_srcs,
            [analysis[2] for analysis in alt_analyses],
            [analysis[3] for analysis in alt_analyses],
            alt_srcs[0].shape[1],
            alt.scan_start,
            alt.scan_end,
            alt.prob,
        )
        del alt_analyses, alt_mags, alt_decision

    centers, notes, weights = band_layout(
        n_fft, sr, key, params.fmin, params.band_semitones
    )
    supports: list[tuple[int, int] | None] = []
    for band_weight in weights:
        nonzero = np.flatnonzero(band_weight > 0.0)
        supports.append(
            None if nonzero.size == 0 else (int(nonzero[0]), int(nonzero[-1]))
        )
    programs: list[tuple[float, float, float, float] | None] | None = None
    if band_program is not None:
        programs = []
        for center, support in zip(centers, supports):
            if support is None:
                programs.append(None)
                continue
            try:
                program = tuple(float(v) for v in band_program(float(center)))
            except (TypeError, ValueError) as exc:
                raise ValueError(
                    'band_program must return four finite numeric values'
                ) from exc
            if (
                len(program) != 4
                or not all(math.isfinite(v) for v in program)
                or program[1] < 0.0
                or program[2] < 0.0
                or program[3] < 0.0
            ):
                raise ValueError(
                    'band_program must return four finite values with non-negative '
                    'speed, spray, and gain'
                )
            programs.append(program)

    n_out_frames = math.ceil(length / hop) + 1
    if linked:
        tiled_channels = _render_tiles(
            srcs,
            inst_freqs,
            psis,
            weights,
            notes,
            supports,
            sr,
            key,
            params,
            seed,
            0,
            (0, 1),
            n_out_frames,
            kmin,
            band_programs=programs,
            alt=alt_data,
            centers=centers,
        )
        del srcs, inst_freqs, psis
        rendered = []
        for channel, (tiled, inplace) in enumerate(zip(tiled_channels, inplaces)):
            _add_inplace(tiled, inplace, alt_inplaces, channel, alt, n_out_frames, hop, sr,
                         params.fmin)
            rendered.append(istft(tiled, n_fft, hop, length))
    else:
        channels = 2 if params.stereo else 1
        rendered = []
        for channel in range(channels):
            tiled = _render_tiles(
                [srcs[0]],
                [inst_freqs[0]],
                [psis[0]],
                weights,
                notes,
                supports,
                sr,
                key,
                params,
                seed,
                channel,
                (channel,),
                n_out_frames,
                kmin,
                band_programs=programs,
                alt=alt_data,
                centers=centers,
            )[0]
            _add_inplace(tiled, inplaces[0], alt_inplaces, 0, alt, n_out_frames, hop, sr,
                         params.fmin)
            rendered.append(istft(tiled, n_fft, hop, length))
        if not params.stereo:
            rendered.append(rendered[0].copy())
    return np.column_stack(rendered).astype(np.float64, copy=False)
