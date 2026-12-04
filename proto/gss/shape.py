"""Grain-shape interpolation across time and spectral cloud engines."""
from __future__ import annotations

import math
from collections.abc import Callable, Iterator, Sequence
from dataclasses import dataclass, replace

import numpy as np
from scipy.fft import irfft
from scipy.signal import get_window

from . import tiles
from .curves import (
    CURVE_FMAX_HZ,
    CURVE_FMIN_HZ,
    PlayheadCurves,
    band_controls,
    curves_are_flat,
    freq_to_x,
    layer_program,
    sample_positions,
)
from .granular import GrainParams, granulate
from .scale import Key
from .stft import stft
from .tiles import TileAlt, TileParams, tile_cloud
from .transient import split_transients

DUR_MIN_MS = 30.0
DUR_MAX_MS = 800.0
BW_MAX_SEMITONES = 120.0
BW_MIN_SEMITONES = 1.0
T_MAX = 0.4
S_MIN = 0.6
FULL_BAND_SEMITONES = 120.0
_CROP_MARGIN_S = 1.5
_ISTFT_CHUNK = 64
_FULL_BAND_X = 0.5  # 800 Hz


@dataclass(frozen=True)
class ShapeProgram:
    """Playback parameters, with optional onset pre-roll for the time engine.

    `transient_protect` in [0, 1] takes that share of the position spray away from the
    transient part of each layer (attacks keep their timing while the rest stays a cloud).
    Values above 1 count as 1; 0, negative or NaN switch it off, and so does spray <= 0.
    """

    start_s: float = 4.0
    speed: float = 1.0
    spray_s: float = 0.15
    overlap: float = 2.0
    grain_jitter: float = 0.2
    onset_preroll: bool = False
    transient_protect: float = 0.0


# prob(t, x): t = output seconds (array), x = band position on the curve axis in [0, 1].
MorphProb = Callable[[np.ndarray, float], np.ndarray]


@dataclass(frozen=True, eq=False)
class Morph:
    """A second source (slot B) for probability morphing.

    Each grain or tile reads from `source` with probability `prob(t, x)` and from the main
    layer otherwise; it is not a volume crossfade. The playhead sits at the same percentage
    of both sources and moves through both in the same time.
    """

    source: np.ndarray
    prob: MorphProb


@dataclass(frozen=True, eq=False)
class _Alt:
    """Morph source with its own program (start and speed in its own seconds)."""

    signal: np.ndarray
    prog: 'ShapeProgram'
    prob: MorphProb


def _alt_for(signal: np.ndarray, morph: Morph, prog: 'ShapeProgram') -> _Alt:
    """Follow the main playhead by percentage in the morph source."""
    other = _as_stereo(morph.source)
    ratio = len(other) / len(signal) if len(signal) else 1.0
    return _Alt(other, replace(prog, start_s=prog.start_s * ratio, speed=prog.speed * ratio),
                morph.prob)


def _prob_values(prob: MorphProb, t: np.ndarray, x: float) -> np.ndarray:
    """Evaluate prob on a 1-D array of times (pre-roll times count as 0), clipped to [0, 1]."""
    times = np.maximum(np.atleast_1d(np.asarray(t, dtype=np.float64)), 0.0)
    values = np.asarray(prob(times, float(x)), dtype=np.float64)
    return np.clip(np.broadcast_to(values, times.shape), 0.0, 1.0)


_PROB_T = 65
_PROB_X = 33
_SHARE_BANDS = 24


def _prob_grid(prob: MorphProb, sr: int, out_len: int, xs: np.ndarray) -> np.ndarray:
    """prob sampled over the render (columns) for each band position (rows)."""
    t = np.linspace(0.0, out_len / sr, _PROB_T)
    return np.array([_prob_values(prob, t, x) for x in xs])


def _band_shares(signal: np.ndarray, sr: int, prog: 'ShapeProgram', out_len: int) -> np.ndarray:
    """Power share of each band on the curve axis over the span the playhead reads."""
    lo, hi = _span_bounds(len(signal), sr, prog, out_len)
    span = signal[lo:hi]
    shares = np.zeros(_SHARE_BANDS)
    if len(span) < 2:
        return np.full(_SHARE_BANDS, 1.0 / _SHARE_BANDS)
    power = np.zeros(len(span) // 2 + 1)
    for channel in range(span.shape[1]):
        power += np.abs(np.fft.rfft(span[:, channel])) ** 2
    x = np.asarray(freq_to_x(np.fft.rfftfreq(len(span), 1.0 / sr)), dtype=np.float64)
    band = np.minimum((x * _SHARE_BANDS).astype(np.int64), _SHARE_BANDS - 1)
    shares = np.bincount(band, weights=power, minlength=_SHARE_BANDS)
    total = shares.sum()
    return shares / total if total > 0.0 else np.full(_SHARE_BANDS, 1.0 / _SHARE_BANDS)


def _morph_target(signal: np.ndarray, prog: 'ShapeProgram', alt: _Alt, sr: int,
                  out_len: int) -> float:
    """Expected RMS when each grain is A or B by its probability.

    Each source's power is spread over bands on the curve axis, and each band takes the
    time-averaged probability of its position, so a frequency-dependent A<->B curve
    picks the power it really picks (with a constant probability this is
    sqrt((1 - p) tA^2 + p tB^2)).
    """
    xs = (np.arange(_SHARE_BANDS) + 0.5) / _SHARE_BANDS
    p_band = _prob_grid(alt.prob, sr, out_len, xs).mean(axis=1)
    t_a = _span_rms(signal, sr, prog, out_len)
    t_b = _span_rms(alt.signal, sr, alt.prog, out_len)
    a_share = _band_shares(signal, sr, prog, out_len)
    b_share = _band_shares(alt.signal, sr, alt.prog, out_len)
    power = (t_a * t_a * float(np.sum((1.0 - p_band) * a_share))
             + t_b * t_b * float(np.sum(p_band * b_share)))
    return math.sqrt(max(power, 0.0))


def shape_dims(s: float) -> tuple[float, float]:
    """Map a clamped shape value to grain duration and bandwidth."""
    value = min(max(float(s), 0.0), 1.0)
    dur_ms = DUR_MIN_MS ** (1.0 - value) * DUR_MAX_MS ** value
    bw_semitones = BW_MAX_SEMITONES ** (1.0 - value) * BW_MIN_SEMITONES ** value
    return float(dur_ms), float(bw_semitones)


def _band_layout(
    sr: int, bw_semitones: float, fmin: float, n_fft: int
) -> tuple[np.ndarray, np.ndarray]:
    """Return geometric band centers and unity-sum bin weights."""
    extent = 12.0 * math.log2((sr / 2.0) / fmin) / bw_semitones
    n_bands = max(2, math.ceil(extent) + 1)
    steps = np.arange(n_bands, dtype=np.float64) * bw_semitones / 12.0
    centers = fmin * np.exp2(steps)
    freqs = np.arange(n_fft // 2 + 1, dtype=np.float64) * sr / n_fft
    weights = np.zeros((n_bands, len(freqs)), dtype=np.float64)
    below = freqs < fmin
    weights[0, below] = 1.0
    cols = np.flatnonzero(~below)
    pos = np.searchsorted(centers, freqs[cols], side='right') - 1
    above = pos >= n_bands - 1
    weights[-1, cols[above]] = 1.0
    mid = ~above
    i = pos[mid]
    j = cols[mid]
    u = np.log(freqs[j] / centers[i]) / np.log(centers[i + 1] / centers[i])
    left = np.cos(math.pi * u / 2.0) ** 2
    right = np.sin(math.pi * u / 2.0) ** 2
    left /= left + right
    weights[i, j] = left
    weights[i + 1, j] = 1.0 - left
    return centers, weights


def _centroid_x(
    centers: np.ndarray, weights: np.ndarray, sr: int, n_fft: int
) -> np.ndarray:
    """Return each band's curve position from its log-frequency centroid."""
    center_values = np.asarray(centers, dtype=np.float64)
    xs = np.asarray(freq_to_x(center_values), dtype=np.float64).copy()
    freqs = np.arange(n_fft // 2 + 1, dtype=np.float64) * sr / n_fft
    selected = (freqs >= CURVE_FMIN_HZ) & (freqs <= CURVE_FMAX_HZ)
    if not np.any(selected):
        return xs
    band_weights = np.asarray(weights[:, selected], dtype=np.float64)
    mass = band_weights.sum(axis=1)
    valid = mass > 0.0
    if np.any(valid):
        com = band_weights[valid] @ np.log(freqs[selected]) / mass[valid]
        xs[valid] = np.asarray(freq_to_x(np.exp(com)), dtype=np.float64)
    return xs


def _time_band_x(sr: int, bw_semitones: float) -> np.ndarray:
    """Return curve positions for the time engine's bands."""
    if bw_semitones >= FULL_BAND_SEMITONES:
        return np.asarray([_FULL_BAND_X], dtype=np.float64)
    centers, weights = _band_layout(sr, bw_semitones, 40.0, 4096)
    return _centroid_x(centers, weights, sr, 4096)


def _spectral_band_x(
    sr: int, key: Key, band_semitones: int
) -> tuple[np.ndarray, np.ndarray]:
    """Return spectral band centers and their curve positions."""
    centers, _, weights = tiles.band_layout(
        4096, sr, key, 40.0, band_semitones
    )
    return centers, _centroid_x(centers, weights, sr, 4096)


def effective_band_values(
    values_at_x: Callable[[float], float],
    s: float,
    sr: int,
    key: Key,
    freqs: np.ndarray,
) -> np.ndarray:
    """Return curve values seen by the shape engines at each frequency."""
    if sr <= 0:
        raise ValueError('sr must be positive')
    frequencies = np.asarray(freqs, dtype=np.float64)
    clipped = np.clip(frequencies, 40.0, sr / 2.0)
    bins = np.rint(clipped * 4096 / sr).astype(np.intp).reshape(-1)
    np.clip(bins, 0, 4096 // 2, out=bins)
    value = min(max(float(s), 0.0), 1.0)
    _, bw_semitones = shape_dims(value)

    def weighted_values(weights: np.ndarray, xs: np.ndarray) -> np.ndarray:
        band_values = np.asarray(
            [values_at_x(float(x)) for x in xs], dtype=np.float64
        )
        return np.asarray(
            band_values @ weights[:, bins], dtype=np.float64
        ).reshape(frequencies.shape)

    def time_values() -> np.ndarray:
        xs = _time_band_x(sr, bw_semitones)
        if bw_semitones >= FULL_BAND_SEMITONES:
            return np.full(
                frequencies.shape,
                float(values_at_x(_FULL_BAND_X)),
                dtype=np.float64,
            )
        _, weights = _band_layout(sr, bw_semitones, 40.0, 4096)
        return weighted_values(weights, xs)

    def spectral_values() -> np.ndarray:
        band_semitones = max(1, round(bw_semitones))
        _, xs = _spectral_band_x(sr, key, band_semitones)
        _, _, weights = tiles.band_layout(
            4096, sr, key, 40.0, band_semitones
        )
        return weighted_values(weights, xs)

    if value <= T_MAX:
        return time_values()
    if value >= S_MIN:
        return spectral_values()
    weight = (value - T_MAX) / (S_MIN - T_MAX)
    time_gain = math.cos(weight * math.pi / 2.0) ** 2
    spectral_gain = math.sin(weight * math.pi / 2.0) ** 2
    return time_gain * time_values() + spectral_gain * spectral_values()


def _istft_setup(
    n_fft: int, hop: int, n_frames: int
) -> tuple[np.ndarray, np.ndarray]:
    """Return the synthesis window and its overlap-add normalization."""
    total = (n_frames - 1) * hop + n_fft
    window = get_window('hann', n_fft)
    squared = window * window
    wsum = np.zeros(total, dtype=np.float64)
    if n_fft % hop == 0:
        phases = n_fft // hop
        blocks = wsum.reshape(-1, hop)
        squared_blocks = squared.reshape(phases, hop)
        for phase in range(phases):
            blocks[phase:phase + n_frames] += squared_blocks[phase]
    else:
        for frame in range(n_frames):
            start = frame * hop
            wsum[start:start + n_fft] += squared
    return window, wsum


def _istft_fast(
    spectrum: np.ndarray,
    n_fft: int,
    hop: int,
    length: int,
    window: np.ndarray,
    wsum: np.ndarray,
) -> np.ndarray:
    """Invert an STFT using a shared overlap-add normalization."""
    n_frames = spectrum.shape[1]
    total = (n_frames - 1) * hop + n_fft
    y = np.zeros(total, dtype=np.float64)
    if n_fft % hop == 0:
        phases = n_fft // hop
        blocks = y.reshape(-1, hop)
        for first in range(0, n_frames, _ISTFT_CHUNK):
            values = np.asarray(
                spectrum[:, first:first + _ISTFT_CHUNK], dtype=np.complex128
            ).T
            frames = irfft(values, n=n_fft, axis=1, workers=-1) * window
            frame_blocks = frames.reshape(len(frames), phases, hop)
            for phase in range(phases):
                rows = slice(first + phase, first + phase + len(frames))
                blocks[rows] += frame_blocks[:, phase]
    else:
        for first in range(0, n_frames, _ISTFT_CHUNK):
            values = np.asarray(
                spectrum[:, first:first + _ISTFT_CHUNK], dtype=np.complex128
            ).T
            frames = irfft(values, n=n_fft, axis=1, workers=-1) * window
            for offset, frame in enumerate(frames):
                start = (first + offset) * hop
                y[start:start + n_fft] += frame
    ok = wsum > 1e-8
    np.divide(y, wsum, out=y, where=ok)
    y[~ok] = 0.0
    half = n_fft // 2
    out = y[half:half + length]
    if len(out) < length:
        out = np.concatenate((out, np.zeros(length - len(out))))
    return out


def _iter_subbands_indexed(
    x: np.ndarray,
    sr: int,
    bw_semitones: float,
    fmin: float = 40.0,
    n_fft: int = 8192,
    hop: int = 1024,
    power_complementary: bool = False,
) -> Iterator[tuple[int, float, np.ndarray]]:
    """Yield indexed linked-stereo subbands one reconstructed band at a time.

    With `power_complementary` the bands use sqrt(weight): their powers (not amplitudes)
    sum to the input, which is what independently granulated bands need to stay flat.
    """
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim != 2 or signal.shape[1] != 2:
        raise ValueError('x must have shape (n, 2)')
    if sr <= 0 or fmin <= 0.0 or bw_semitones <= 0.0:
        raise ValueError('sr, fmin, and bw_semitones must be positive')
    if n_fft <= 0 or hop <= 0:
        raise ValueError('n_fft and hop must be positive')
    if bw_semitones >= FULL_BAND_SEMITONES:
        yield 0, math.sqrt(fmin * sr / 2.0), signal
        return

    centers, weights = _band_layout(sr, bw_semitones, fmin, n_fft)
    spectra = [stft(signal[:, channel], n_fft, hop) for channel in range(2)]
    window, wsum = _istft_setup(n_fft, hop, spectra[0].shape[1])
    power = np.zeros(n_fft // 2 + 1, dtype=np.float64)
    for spectrum in spectra:
        real = spectrum.real.astype(np.float64)
        imag = spectrum.imag.astype(np.float64)
        power += np.sum(real * real + imag * imag, axis=1)
        del real, imag
    total = float(power.sum())
    if total == 0.0:
        return
    if power_complementary:
        weights = np.sqrt(weights)
    ratios = (weights * weights) @ power / total
    work = np.zeros(spectra[0].shape, dtype=np.complex128)
    for index, (center, weight, ratio) in enumerate(
        zip(centers, weights, ratios)
    ):
        if ratio < 1e-6:
            continue
        support = np.flatnonzero(weight > 0.0)
        band = np.empty(signal.shape, dtype=np.float64)
        for channel, spectrum in enumerate(spectra):
            work[support] = spectrum[support] * weight[support, None]
            band[:, channel] = _istft_fast(
                work, n_fft, hop, len(signal), window, wsum
            )
            work[support] = 0.0
        yield index, float(center), band
        del band


def iter_subbands(
    x: np.ndarray,
    sr: int,
    bw_semitones: float,
    fmin: float = 40.0,
    n_fft: int = 8192,
    hop: int = 1024,
) -> Iterator[tuple[float, np.ndarray]]:
    """Yield linked-stereo subbands one reconstructed band at a time."""
    for _, center, band in _iter_subbands_indexed(
        x, sr, bw_semitones, fmin, n_fft, hop
    ):
        yield center, band


def _as_stereo(layer: np.ndarray) -> np.ndarray:
    """Return float64 stereo audio, duplicating mono input."""
    signal = np.asarray(layer, dtype=np.float64)
    if signal.ndim == 1:
        return np.column_stack((signal, signal))
    if signal.ndim == 2 and signal.shape[1] == 1:
        return np.repeat(signal, 2, axis=1)
    if signal.ndim == 2 and signal.shape[1] == 2:
        return signal
    raise ValueError('layer must have shape (n,), (n, 1), or (n, 2)')


def _scan_range(
    prog: ShapeProgram, sr: int, n: int, out_len: int, dur_ms: float = 0.0
) -> tuple[float, float]:
    """Return normalized source scan endpoints for a render.

    A grain reads [scan, scan + dur] but sounds over [t, t + dur], so its content centre runs
    (1 - speed) * dur / 2 ahead of the playhead; shift the scan back so the playhead marks the
    content centre (a frozen playhead then stays put when the shape changes).
    """
    if sr <= 0:
        raise ValueError('sr must be positive')
    if n == 0:
        return 0.0, 0.0
    start_s = prog.start_s - (1.0 - prog.speed) * dur_ms / 2000.0
    start = start_s * sr / n
    end = (start_s + prog.speed * out_len / sr) * sr / n
    return float(start), float(end)


def _empty_output(out_len: int) -> np.ndarray:
    """Allocate a validated float64 stereo output."""
    if out_len < 0:
        raise ValueError('out_len must be non-negative')
    return np.zeros((out_len, 2), dtype=np.float64)


def shape_cloud_time(
    layer: np.ndarray,
    sr: int,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    curves: PlayheadCurves | None = None,
    t0_s: float = 0.0,
    keep: MorphProb | None = None,
) -> np.ndarray:
    """Render the time-domain grain-shape engine.

    `keep(t, x)` optionally gives each grain a chance to sound (used for morphing).
    """
    signal = _as_stereo(layer)
    out = _empty_output(out_len)
    if out_len == 0:
        return out
    flat = curves_are_flat(curves)
    if flat and t0_s:
        prog = replace(prog, start_s=prog.start_s + prog.speed * t0_s)
    dur_ms, bw_semitones = shape_dims(s)
    scan_start, scan_end = _scan_range(prog, sr, len(signal), out_len, dur_ms)
    params = GrainParams(
        grain_ms=dur_ms,
        grain_jitter=prog.grain_jitter,
        density=prog.overlap / (dur_ms / 1000.0),
        scan_start=scan_start,
        scan_end=scan_end,
        pos_jitter_s=prog.spray_s,
        degree_jitter=0,
        octave_prob=0.0,
        harmony_steps=(),
        pan_spread=0.0,
        gain=1.0,
        preroll_ms=dur_ms * (1.0 + prog.grain_jitter) if prog.onset_preroll else 0.0,
    )
    xs = None if flat and keep is None else _time_band_x(sr, bw_semitones)
    for index, center, band in _iter_subbands_indexed(
        signal, sr, bw_semitones, power_complementary=True
    ):
        band_params = params
        if keep is not None:
            assert xs is not None
            band_x = float(xs[min(index, len(xs) - 1)])
            band_params = replace(
                params, keep=lambda t, band_x=band_x: _prob_values(keep, t, band_x)
            )
        if not flat:
            assert xs is not None
            eff, gain = layer_program(prog, curves, float(xs[index]))
            if t0_s:
                eff = replace(eff, start_s=eff.start_s + eff.speed * t0_s)
            lo, hi = _scan_range(eff, sr, len(signal), out_len, dur_ms)
            band_params = replace(
                band_params,
                scan_start=lo,
                scan_end=hi,
                pos_jitter_s=eff.spray_s,
                gain=gain,
            )
        cloud = granulate(
            band,
            sr,
            out_len,
            lambda r: [0],
            band_params,
            np.random.default_rng([seed, 0, index]),
        )
        out += cloud
        del band, cloud
    return out


def _band_program(
    prog: ShapeProgram,
    curves: PlayheadCurves,
    dur_ms: float,
    t0_s: float,
    band_x: Callable[[float], float],
) -> Callable[[float], tuple[float, float, float, float]]:
    """Return spectral-tile controls aligned to band playhead centres.

    A tile reads ahead while it sounds, so the main scan already compensates by half
    a tile. The speed difference term supplies the corresponding per-band correction.
    """
    lead = dur_ms / 2000.0 + t0_s

    def program(center_hz: float) -> tuple[float, float, float, float]:
        offset, speed_mult, spray_mult, gain = band_controls(
            curves, band_x(center_hz)
        )
        return (
            offset + (prog.speed * speed_mult - prog.speed) * lead,
            speed_mult,
            spray_mult,
            gain,
        )

    return program


def shape_cloud_spectral(
    layer: np.ndarray,
    sr: int,
    key: Key,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    curves: PlayheadCurves | None = None,
    t0_s: float = 0.0,
    alt: _Alt | None = None,
) -> np.ndarray:
    """Render the spectral tile grain-shape engine (`alt`: morph source per tile)."""
    signal = _as_stereo(layer)
    if out_len <= 0:
        return _empty_output(out_len)
    main = replace(prog, start_s=prog.start_s + prog.speed * t0_s) if t0_s else prog
    dur_ms, bw_semitones = shape_dims(s)
    scan_start, scan_end = _scan_range(main, sr, len(signal), out_len, shape_dims(s)[0])
    n_fft, hop = (8192, 1024) if dur_ms >= 300.0 else (4096, 512)
    params = TileParams(
        n_fft=n_fft,
        hop=hop,
        band_semitones=max(1, round(bw_semitones)),
        tile_ms=dur_ms,
        time_spread_s=prog.spray_s,
        scan_start=scan_start,
        scan_end=scan_end,
        overlap=prog.overlap,
        tile_jitter=prog.grain_jitter,
        stereo_mode='linked',
    )
    band_program = None
    if not curves_are_flat(curves):
        band_semitones = max(1, round(bw_semitones))
        centers, xs = _spectral_band_x(sr, key, band_semitones)

        def band_x(center_hz: float) -> float:
            index = int(np.argmin(np.abs(centers - center_hz)))
            return float(xs[index])

        band_program = _band_program(prog, curves, dur_ms, t0_s, band_x)
    tile_alt = None
    if alt is not None:
        other = _as_stereo(alt.signal)
        alt_start, alt_end = _scan_range(alt.prog, sr, len(other), out_len, dur_ms)
        prob = alt.prob
        # Same band positions as the playhead curves (band centroid on the curve axis).
        centers_x, xs_x = _spectral_band_x(sr, key, max(1, round(bw_semitones)))

        def tile_prob(t: float, hz: float) -> float:
            x = float(xs_x[int(np.argmin(np.abs(centers_x - hz)))])
            return float(_prob_values(prob, t, x)[0])

        tile_alt = TileAlt(other, alt_start, alt_end, tile_prob)
    return tile_cloud(signal, sr, key, params, seed, out_len, band_program=band_program,
                      alt=tile_alt)


def _rms(x: np.ndarray) -> float:
    """Return joint-channel RMS, with zero for empty arrays."""
    if x.size == 0:
        return 0.0
    return float(np.sqrt(np.mean(x * x)))


def _span_bounds(
    n: int, sr: int, prog: ShapeProgram, out_len: int
) -> tuple[int, int]:
    """Return a local, non-degenerate source span for level matching."""
    if sr <= 0:
        raise ValueError('sr must be positive')
    if n == 0:
        return 0, 0
    if prog.spray_s < 0.0:
        return 0, n
    a = prog.start_s
    b = prog.start_s + prog.speed * out_len / sr
    spray = abs(prog.spray_s)
    lo = max(0, math.floor((min(a, b) - spray) * sr))
    hi = min(n, math.ceil((max(a, b) + spray) * sr))
    if hi <= 0:
        # Playhead and spray entirely before the source: use its first second.
        return 0, min(n, sr)
    if lo >= n - 1024:
        # Playhead entirely past the end: grains clamp onto the last ~second of the source.
        return max(0, n - sr), n
    if hi - lo < 1024:
        c = int(round(0.5 * (a + b) * sr))
        lo, hi = max(0, c - 2048), min(n, c + 2048)
        if hi - lo < 1024:
            return 0, n
    return lo, hi


def _span_rms(
    layer: np.ndarray, sr: int, prog: ShapeProgram, out_len: int
) -> float:
    """Return RMS around the source span read by the playhead."""
    signal = _as_stereo(layer)
    lo, hi = _span_bounds(len(signal), sr, prog, out_len)
    return _rms(signal[lo:hi])


@dataclass(frozen=True)
class _Targets:
    """RMS targets for the time and spectral engines."""

    time: float
    spectral: float


class _BandPower:
    """Cumulative per-bin stereo STFT power over source frames."""

    _HOP = 2048

    def __init__(self, signal: np.ndarray) -> None:
        spectra = [stft(signal[:, channel], 4096, self._HOP) for channel in range(2)]
        power = np.zeros(spectra[0].shape, dtype=np.float64)
        for spectrum in spectra:
            real = spectrum.real.astype(np.float64)
            imag = spectrum.imag.astype(np.float64)
            power += real * real + imag * imag
        self._mean_total = float(np.mean(np.sum(power, axis=0)))
        self._cumulative = np.empty(
            (power.shape[0], power.shape[1] + 1), dtype=np.float64
        )
        self._cumulative[:, 0] = 0.0
        np.cumsum(power, axis=1, out=self._cumulative[:, 1:])
        self._n_frames = power.shape[1]

    @property
    def mean_total(self) -> float:
        """Return mean total stereo power per STFT frame."""
        return self._mean_total

    def mean_power(self, lo: int, hi: int) -> np.ndarray:
        """Return mean bin power for frames centred in a half-open span."""
        first = max(0, min(self._n_frames, -(-lo // self._HOP)))
        stop = max(0, min(self._n_frames, -(-hi // self._HOP)))
        if first < stop:
            return (
                self._cumulative[:, stop] - self._cumulative[:, first]
            ) / (stop - first)

        centers = np.arange(self._n_frames, dtype=np.int64) * self._HOP
        distances = np.where(
            centers < lo,
            lo - centers,
            np.where(centers >= hi, centers - hi, 0),
        )
        nearest = int(np.argmin(distances))
        return self._cumulative[:, nearest + 1] - self._cumulative[:, nearest]


def _layout_curve_target(
    signal: np.ndarray,
    sr: int,
    prog: ShapeProgram,
    curves: PlayheadCurves,
    out_len: int,
    t0_s: float,
    xs: np.ndarray,
    weights: np.ndarray,
    bp: _BandPower,
    pbar_main: np.ndarray,
    rms_main: float,
) -> float:
    """Return a curve-aware RMS target for one engine's band layout."""
    e_main = float(weights.sum(axis=0) @ pbar_main)
    e_curves = 0.0
    for x, weight in zip(xs, weights):
        if not np.any(weight):
            continue
        eff, gain = layer_program(prog, curves, float(x))
        if t0_s:
            eff = replace(eff, start_s=eff.start_s + eff.speed * t0_s)
        lo, hi = _span_bounds(len(signal), sr, eff, out_len)
        e_curves += gain ** 2 * float(weight @ bp.mean_power(lo, hi))

    e_curves = max(0.0, e_curves)
    if e_main > 1e-6 * bp.mean_total:
        target = rms_main * math.sqrt(e_curves / e_main)
    elif len(signal) > 0 and bp.mean_total > 0.0:
        source_power = float(np.sum(signal * signal)) / (2 * len(signal))
        target = math.sqrt(max(0.0, source_power / bp.mean_total * e_curves))
    else:
        target = 0.0
    return float(target) if math.isfinite(target) else 0.0


def _curve_targets(
    layer: np.ndarray,
    sr: int,
    key: Key,
    s: float,
    prog: ShapeProgram,
    curves: PlayheadCurves,
    out_len: int,
    t0_s: float,
) -> _Targets:
    """Return engine-specific RMS targets from each curved band playhead."""
    signal = _as_stereo(layer)
    main = prog
    if t0_s:
        main = replace(prog, start_s=prog.start_s + prog.speed * t0_s)
    rms_main = _span_rms(signal, sr, main, out_len)
    bp = _BandPower(signal)
    main_lo, main_hi = _span_bounds(len(signal), sr, main, out_len)
    pbar_main = bp.mean_power(main_lo, main_hi)
    value = min(max(float(s), 0.0), 1.0)
    _, bw_semitones = shape_dims(value)
    time_target = 0.0
    spectral_target = 0.0

    if value < S_MIN:
        if bw_semitones >= FULL_BAND_SEMITONES:
            xs = np.asarray([_FULL_BAND_X], dtype=np.float64)
            weights = np.ones((1, 4096 // 2 + 1), dtype=np.float64)
        else:
            _, weights = _band_layout(sr, bw_semitones, 40.0, 4096)
            xs = _time_band_x(sr, bw_semitones)
        time_target = _layout_curve_target(
            signal,
            sr,
            prog,
            curves,
            out_len,
            t0_s,
            xs,
            weights,
            bp,
            pbar_main,
            rms_main,
        )

    if value > T_MAX:
        centers, _, weights = tiles.band_layout(
            4096, sr, key, 40.0, max(1, round(bw_semitones))
        )
        xs = _centroid_x(centers, weights, sr, 4096)
        spectral_target = _layout_curve_target(
            signal,
            sr,
            prog,
            curves,
            out_len,
            t0_s,
            xs,
            weights,
            bp,
            pbar_main,
            rms_main,
        )

    return _Targets(time=time_target, spectral=spectral_target)


def _match_rms(y: np.ndarray, target: float) -> np.ndarray:
    """Scale both output channels together to a target joint RMS."""
    level = _rms(y)
    if level == 0.0 or target == 0.0:
        return y
    y *= target / level
    return y


def _sub_seed(seed: int, tag: int) -> int:
    """Derive a deterministic integer seed from a seed and stream tag."""
    return int(np.random.SeedSequence([seed, tag]).generate_state(1)[0])


def _crop_to_span(
    layer: np.ndarray,
    sr: int,
    prog: ShapeProgram,
    out_len: int,
    curves: PlayheadCurves | None = None,
    t0_s: float = 0.0,
) -> tuple[np.ndarray, ShapeProgram]:
    """Crop a layer to the source span reachable by the playhead."""
    if curves_are_flat(curves):
        if prog.spray_s < 0.0:
            return layer, prog
        a = prog.start_s
        b = prog.start_s + prog.speed * out_len / sr
        spray = abs(prog.spray_s)
    else:
        assert curves is not None
        programs = [
            layer_program(prog, curves, float(x))[0]
            for x in sample_positions(curves)
        ]
        if any(eff.spray_s < 0.0 for eff in programs):
            return layer, prog
        starts = [eff.start_s + eff.speed * t0_s for eff in programs]
        ends = [start + eff.speed * out_len / sr for start, eff in zip(starts, programs)]
        a = min(starts + ends)
        b = max(starts + ends)
        spray = max(abs(eff.spray_s) for eff in programs)
    pad = spray + _CROP_MARGIN_S
    lo = max(0, math.floor((min(a, b) - pad) * sr))
    hi = min(len(layer), math.ceil((max(a, b) + pad) * sr))
    if hi <= lo or hi - lo < 4096 or hi - lo >= 0.9 * len(layer):
        return layer, prog
    cropped_prog = replace(prog, start_s=prog.start_s - lo / sr)
    return layer[lo:hi], cropped_prog


def _render_cloud(
    layer: np.ndarray,
    sr: int,
    key: Key,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    target: float | _Targets,
    curves: PlayheadCurves | None = None,
    t0_s: float = 0.0,
    alt: _Alt | None = None,
) -> np.ndarray:
    """Render a cropped hybrid cloud and match its full-span RMS target.

    Flat curves take a float target; otherwise `target` carries one RMS per engine.
    With `alt` (flat curves only) each grain or tile comes from it with its probability.
    """
    if curves_are_flat(curves):
        curves, extra = None, {}
        if t0_s:
            prog = replace(prog, start_s=prog.start_s + prog.speed * t0_s)
            t0_s = 0.0
        time_target = spectral_target = target
    else:
        extra = {'curves': curves, 't0_s': t0_s}
        time_target, spectral_target = target.time, target.spectral
    signal = _as_stereo(layer)
    if out_len <= 0:
        return _empty_output(out_len)
    value = min(max(float(s), 0.0), 1.0)
    if alt is not None and (t0_s or not curves_are_flat(curves)):
        raise NotImplementedError('morphing needs flat playhead curves and no time origin')
    signal, render_prog = _crop_to_span(signal, sr, prog, out_len, curves, t0_s)
    if alt is not None:
        other, other_prog = _crop_to_span(_as_stereo(alt.signal), sr, alt.prog, out_len)
        alt = _Alt(other, other_prog, alt.prob)

    def time_engine() -> np.ndarray:
        if alt is None:
            return shape_cloud_time(signal, sr, value, render_prog, seed, out_len, **extra)
        prob = alt.prob
        out = shape_cloud_time(signal, sr, value, render_prog, seed, out_len,
                               keep=lambda t, x: 1.0 - _prob_values(prob, t, x))
        out += shape_cloud_time(alt.signal, sr, value, alt.prog, _sub_seed(seed, 3), out_len,
                                keep=prob)
        return out

    if value <= T_MAX:
        return _match_rms(time_engine(), time_target)
    if value >= S_MIN:
        # Same sub-seed as in the crossfade zone, so automating s across S_MIN does not re-roll.
        return _match_rms(
            shape_cloud_spectral(
                signal, sr, key, value, render_prog, _sub_seed(seed, 1), out_len, **extra,
                alt=alt,
            ),
            spectral_target,
        )

    time_cloud = _match_rms(time_engine(), time_target)
    spectral_cloud = _match_rms(
        shape_cloud_spectral(
            signal,
            sr,
            key,
            value,
            render_prog,
            _sub_seed(seed, 1),
            out_len,
            **extra,
            alt=alt,
        ),
        spectral_target,
    )
    weight = (value - T_MAX) / (S_MIN - T_MAX)
    time_cloud *= math.cos(weight * math.pi / 2.0)
    spectral_cloud *= math.sin(weight * math.pi / 2.0)
    time_cloud += spectral_cloud
    del spectral_cloud
    return time_cloud


def shape_cloud(
    layer: np.ndarray,
    sr: int,
    key: Key,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    curves: PlayheadCurves | None = None,
    morph: Morph | None = None,
) -> np.ndarray:
    """Render the RMS-matched hybrid grain-shape cloud (optionally morphing towards B)."""
    signal = _as_stereo(layer)
    if out_len <= 0:
        return _empty_output(out_len)
    alt = None
    if morph is not None:
        if not curves_are_flat(curves):
            raise NotImplementedError('morphing with playhead curves is not supported yet')
        alt = _alt_for(signal, morph, prog)
    return _shape_cloud(signal, sr, key, s, prog, seed, out_len, curves, alt)


def _shape_cloud(
    signal: np.ndarray,
    sr: int,
    key: Key,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    curves: PlayheadCurves | None,
    alt: _Alt | None,
) -> np.ndarray:
    if alt is not None:
        # A probability that is 0 (or 1) everywhere needs only one source.
        grid = _prob_grid(alt.prob, sr, out_len, np.linspace(0.0, 1.0, _PROB_X))
        if grid.max() <= 0.0:
            alt = None
        elif grid.min() >= 1.0:
            return _shape_cloud(alt.signal, sr, key, s, alt.prog, seed, out_len, curves, None)
    if _protects(prog):
        return _protected_cloud(signal, sr, key, s, prog, seed, out_len, curves, alt)
    if alt is not None:
        target = _morph_target(signal, prog, alt, sr, out_len)
        return _render_cloud(signal, sr, key, s, prog, seed, out_len, target, alt=alt)
    if curves_are_flat(curves):
        target = _span_rms(signal, sr, prog, out_len)
        return _render_cloud(signal, sr, key, s, prog, seed, out_len, target)
    assert curves is not None
    target = _curve_targets(signal, sr, key, s, prog, curves, out_len, 0.0)
    return _render_cloud(
        signal, sr, key, s, prog, seed, out_len, target, curves
    )


def _protects(prog: ShapeProgram) -> bool:
    """True when transient protection has anything to do (it only reduces spray)."""
    return prog.transient_protect > 0.0 and prog.spray_s > 0.0


def _protected_programs(prog: ShapeProgram) -> tuple[ShapeProgram, ShapeProgram]:
    """Return (program for the rest, program for the transient part)."""
    amount = min(prog.transient_protect, 1.0)
    base = replace(prog, transient_protect=0.0)
    return base, replace(base, spray_s=base.spray_s * (1.0 - amount))


def _protected_cloud(
    signal: np.ndarray,
    sr: int,
    key: Key,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    curves: PlayheadCurves | None,
    alt: _Alt | None = None,
) -> np.ndarray:
    """Render the transient part with reduced spray and the rest as usual, then sum.

    Each part is RMS-matched to its own source span; a morph source is split the same way
    and each of its parts follows the matching part of the main layer.
    """
    base, _ = _protected_programs(prog)
    # Split only what the playhead can reach; the crop keeps the same span.
    signal, base = _crop_to_span(signal, sr, base, out_len, curves)
    transient, rest = split_transients(signal, sr)
    _, steady = _protected_programs(replace(base, transient_protect=prog.transient_protect))
    alt_rest = alt_transient = None
    if alt is not None:
        other_base, _ = _protected_programs(alt.prog)
        other, other_base = _crop_to_span(_as_stereo(alt.signal), sr, other_base, out_len)
        other_transient, other_rest = split_transients(other, sr)
        _, other_steady = _protected_programs(
            replace(other_base, transient_protect=prog.transient_protect)
        )
        alt_rest = _Alt(other_rest, other_base, alt.prob)
        alt_transient = _Alt(other_transient, other_steady, alt.prob)
    out = _shape_cloud(rest, sr, key, s, base, seed, out_len, curves, alt_rest)
    out += _shape_cloud(transient, sr, key, s, steady, _sub_seed(seed, 2), out_len, curves,
                        alt_transient)
    return out


def shape_render(
    layers: Sequence[np.ndarray],
    sr: int,
    key: Key,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    curves: PlayheadCurves | None = None,
    layer_curves: PlayheadCurves | None = None,
    morph_layers: Sequence[np.ndarray] | None = None,
    morph_prob: MorphProb | Sequence[MorphProb] | None = None,
) -> np.ndarray:
    """Sum independently seeded shape clouds for all timbre layers.

    `curves` bends the playhead over frequency inside each layer (Classic); `layer_curves`
    gives each layer its own playhead over the layer index (Modern). `morph_layers` pairs
    each layer with slot B's layer of the same index; `morph_prob` is one `prob(t, x)` for
    all layers or one per layer (Modern per-layer A<->B).
    """
    out = _empty_output(out_len)
    n_layers = len(layers)
    if morph_layers is not None:
        if len(morph_layers) != n_layers:
            raise ValueError('morph_layers must pair every layer')
        if callable(morph_prob):
            morph_prob = [morph_prob] * n_layers
        elif not (isinstance(morph_prob, Sequence) and len(morph_prob) == n_layers
                  and all(callable(p) for p in morph_prob)):
            raise ValueError('morph_prob must be one callable or one per layer')
    flat_layers = curves_are_flat(layer_curves)
    for index, layer in enumerate(layers):
        layer_prog, gain = prog, 1.0
        if not flat_layers:
            x = index / (n_layers - 1) if n_layers > 1 else 0.0
            layer_prog, gain = layer_program(prog, layer_curves, float(x))
        morph = None
        if morph_layers is not None:
            morph = Morph(morph_layers[index], morph_prob[index])
        cloud = shape_cloud(
            layer, sr, key, s, layer_prog, _sub_seed(seed, index), out_len, curves, morph
        )
        if gain != 1.0:
            cloud *= gain
        out += cloud
        del cloud
    return out


def _sweep_weight(
    points: np.ndarray,
    index: int,
    upper: np.ndarray,
    tau: np.ndarray,
) -> np.ndarray:
    """Return one point's piecewise equal-power sweep weight."""
    weight = np.zeros(len(tau), dtype=np.float64)
    below = upper == 0
    above = upper == len(points)
    if index == 0:
        weight[below] = 1.0
    if index == len(points) - 1:
        weight[above] = 1.0
    mid_cols = np.flatnonzero(~(below | above))
    if mid_cols.size == 0:
        return weight
    high = upper[mid_cols]
    low = high - 1
    span = points[high] - points[low]
    u = np.zeros(len(mid_cols), dtype=np.float64)
    np.divide(
        tau[mid_cols] - points[low],
        span,
        out=u,
        where=span > 0.0,
    )
    left = low == index
    right = high == index
    weight[mid_cols[left]] = np.cos(u[left] * math.pi / 2.0)
    weight[mid_cols[right]] = np.sin(u[right] * math.pi / 2.0)
    return weight


def shape_sweep(
    layers: Sequence[np.ndarray],
    sr: int,
    key: Key,
    s_points: Sequence[float] | np.ndarray,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    curves: PlayheadCurves | None = None,
    layer_curves: PlayheadCurves | None = None,
) -> np.ndarray:
    """Crossfade per-point renders, each rendered only where its weight is non-zero."""
    if _protects(prog):
        base, steady = _protected_programs(prog)
        parts = [split_transients(_as_stereo(layer), sr) for layer in layers]
        out = shape_sweep([rest for _, rest in parts], sr, key, s_points, base, seed,
                          out_len, curves, layer_curves)
        out += shape_sweep([transient for transient, _ in parts], sr, key, s_points, steady,
                           _sub_seed(seed, 2), out_len, curves, layer_curves)
        return out
    points = np.unique(np.clip(np.asarray(s_points, dtype=np.float64).reshape(-1), 0.0, 1.0))
    if len(points) == 0:
        raise ValueError('s_points must contain at least one point')
    np.clip(points, 0.0, 1.0, out=points)
    out = _empty_output(out_len)
    if out_len == 0:
        return out
    if len(layers) == 0:
        return out
    flat_curves = curves_are_flat(curves)
    flat_layers = curves_are_flat(layer_curves)
    n_layers = len(layers)
    margin = round(0.5 * sr)
    for index, point in enumerate(points):
        lo_t = 0.0 if index == 0 else points[index - 1]
        hi_t = 1.0 if index == len(points) - 1 else points[index + 1]
        a = max(0, math.floor(lo_t * out_len) - margin)
        b = min(out_len, math.ceil(hi_t * out_len) + margin)
        if b <= a:
            continue
        tau = np.arange(a, b, dtype=np.float64) / out_len
        upper = np.searchsorted(points, tau, side='right')
        weight = _sweep_weight(points, index, upper, tau)
        if not np.any(weight):
            del tau, upper, weight
            continue
        point_seed = _sub_seed(seed, 10_000 + index)
        cloud = np.zeros((b - a, 2), dtype=np.float64)
        for layer_index, layer in enumerate(layers):
            signal = _as_stereo(layer)
            layer_prog, gain = prog, 1.0
            if not flat_layers:
                x = layer_index / (n_layers - 1) if n_layers > 1 else 0.0
                layer_prog, gain = layer_program(prog, layer_curves, float(x))
            layer_seed = _sub_seed(point_seed, layer_index)
            if flat_curves:
                seg_prog = replace(
                    layer_prog,
                    start_s=layer_prog.start_s + layer_prog.speed * a / sr,
                )
                layer_cloud = _render_cloud(
                    signal,
                    sr,
                    key,
                    float(point),
                    seg_prog,
                    layer_seed,
                    b - a,
                    _span_rms(signal, sr, seg_prog, b - a),
                )
            else:
                # Bands move at their own speeds, so the window start is passed as a time origin.
                target = _curve_targets(
                    signal, sr, key, float(point), layer_prog, curves, b - a, a / sr
                )
                layer_cloud = _render_cloud(
                    signal,
                    sr,
                    key,
                    float(point),
                    layer_prog,
                    layer_seed,
                    b - a,
                    target,
                    curves,
                    a / sr,
                )
            if gain != 1.0:
                layer_cloud *= gain
            cloud += layer_cloud
            del layer_cloud
        cloud *= weight[:, None]
        out[a:b] += cloud
        del tau, upper, weight, cloud
    return out
