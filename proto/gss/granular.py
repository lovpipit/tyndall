"""Granular engine, in-key layered cloud and naive scale-quantized cloud."""
from __future__ import annotations

from dataclasses import dataclass, replace
from typing import Callable

import numpy as np

from .layers import grain_dominant_pc
from .scale import Key, diatonic_shift_semitones, quantized_scale_shift


@dataclass(frozen=True)
class GrainParams:
    grain_ms: float = 120.0
    grain_jitter: float = 0.3
    density: float = 10.0
    scan_start: float = 0.0
    scan_end: float = 1.0
    pos_jitter_s: float = 0.3
    degree_jitter: int = 2
    octave_prob: float = 0.15
    harmony_steps: tuple[int, ...] = ()
    harmony_gain: float = 0.6
    pan_spread: float = 0.8
    gain: float = 1.0
    onset_mode: str = 'poisson'
    preroll_ms: float = 0.0
    # Optional chance to keep each grain, given its onset time in seconds (array in, array
    # out). Thinning a Poisson stream by p and by 1 - p gives two independent streams, so
    # two thinned clouds sum to one cloud whose grains each come from one of two sources.
    # This holds for 'poisson' onsets only; thinned 'jittered' streams lose their regularity.
    keep: Callable[[np.ndarray], np.ndarray] | None = None


def _onsets(
    out_len: int,
    sr: int,
    density: float,
    rng: np.random.Generator,
    mode: str = 'poisson',
    preroll_ms: float = 0.0,
) -> np.ndarray:
    """Return Poisson or jittered grain onsets, including optional negative pre-roll."""
    dur = out_len / sr
    if density <= 0 or dur <= 0:
        return np.zeros(0, dtype=np.int64)
    preroll_s = max(0.0, preroll_ms) / 1000.0
    if mode == 'jittered':
        # Regular spacing with +-20% jitter keeps the overlap count steady, so the level
        # does not wobble the way Poisson gaps and clumps make it.
        period = 1.0 / density
        n = int((dur + preroll_s) / (0.8 * period)) + 2
        times = -preroll_s + rng.uniform(0.0, period) + np.concatenate(
            ([0.0], np.cumsum(period * rng.uniform(0.8, 1.2, n - 1)))
        )
        times = times[times < dur]
        return np.minimum(np.floor(times * sr).astype(np.int64), out_len - 1)
    chunks = []
    t = -preroll_s if preroll_s > 0.0 else 0.0
    while t < dur:
        n = int(density * (dur - t) * 1.2) + 16
        c = t + np.cumsum(rng.exponential(1.0 / density, n))
        chunks.append(c)
        t = float(c[-1])
    times = np.concatenate(chunks)
    times = times[times < dur]
    return np.minimum(np.floor(times * sr).astype(np.int64), out_len - 1)


def _read(src: np.ndarray, start: float, ratio: float, length: int) -> np.ndarray:
    """Linear-interpolated read of `length` samples at step `ratio` from `start`."""
    pos = start + np.arange(length) * ratio
    i0 = int(np.floor(start))
    i1 = min(len(src), int(np.ceil(pos[-1])) + 2)
    seg = src[i0:i1]
    if len(seg) < 2:
        return np.zeros(length)
    return np.interp(pos, np.arange(i0, i0 + len(seg)), seg)


def _source_channels(src: np.ndarray) -> tuple[np.ndarray, np.ndarray | None]:
    """Return contiguous float64 mono or linked stereo source channels."""
    source = np.asarray(src, dtype=np.float64)
    if source.ndim == 1:
        return source, None
    if source.ndim == 2 and source.shape[1] == 1:
        return np.ascontiguousarray(source[:, 0]), None
    if source.ndim == 2 and source.shape[1] == 2:
        return (
            np.ascontiguousarray(source[:, 0]),
            np.ascontiguousarray(source[:, 1]),
        )
    raise ValueError('src must have shape (n,), (n, 1), or (n, 2)')


def granulate(
    src: np.ndarray,
    sr: int,
    out_len: int,
    semis_fn: Callable[[np.random.Generator], list[int]],
    params: GrainParams,
    rng: np.random.Generator,
    pos_semis_fn: Callable[[np.random.Generator, float, int], list[int]] | None = None,
) -> np.ndarray:
    """Overlap-add grains, writing visible tails from optional negative pre-roll onsets."""
    src, src_right = _source_channels(src)
    out = np.zeros((out_len, 2), dtype=np.float64)
    if len(src) < 2 or out_len <= 0:
        return out
    p = params
    base_gain = p.gain / np.sqrt(max(1.0, p.density * p.grain_ms / 1000.0))
    onsets = _onsets(out_len, sr, p.density, rng, p.onset_mode, p.preroll_ms)
    if p.keep is not None and len(onsets):
        chance = np.clip(np.asarray(p.keep(onsets / sr), dtype=np.float64), 0.0, 1.0)
        onsets = onsets[rng.random(len(onsets)) < chance]
    for on in onsets.tolist():
        gl = p.grain_ms * (1.0 + rng.uniform(-p.grain_jitter, p.grain_jitter))
        length = max(2, int(round(gl * sr / 1000.0)))
        semis = list(semis_fn(rng)) if pos_semis_fn is None else []
        jit = rng.uniform(-p.pos_jitter_s, p.pos_jitter_s)
        scan = p.scan_start + (p.scan_end - p.scan_start) * on / out_len
        base = scan * len(src) + jit * sr
        if pos_semis_fn is not None:
            semis = list(pos_semis_fn(rng, base, length))
        pan = rng.uniform(-p.pan_spread, p.pan_spread)
        ang = (pan + 1.0) * np.pi / 4.0
        gl_, gr_ = np.cos(ang), np.sin(ang)
        if src_right is not None:
            gl_ *= np.sqrt(2.0)
            gr_ *= np.sqrt(2.0)
        for i, s in enumerate(semis):
            ratio = 2.0 ** (s / 12.0)
            ln = min(length, int((len(src) - 1) / ratio))
            if ln < 2:
                continue
            o0 = max(on, 0)
            k0 = o0 - on
            n_end = min(ln, out_len - on)
            if n_end <= k0:
                continue
            upper = max(0.0, len(src) - ln * ratio - 1.0)
            start = min(max(base, 0.0), upper)
            if src_right is None:
                g = _read(src, start, ratio, ln) * np.hanning(ln)
                g_right = None
            else:
                window = np.hanning(ln)
                g = _read(src, start, ratio, ln) * window
                g_right = _read(src_right, start, ratio, ln) * window
            gain = base_gain * (1.0 if i == 0 else p.harmony_gain)
            out[o0:on + n_end, 0] += g[k0:n_end] * (gain * gl_)
            if g_right is None:
                out[o0:on + n_end, 1] += g[k0:n_end] * (gain * gr_)
            else:
                out[o0:on + n_end, 1] += g_right[k0:n_end] * (gain * gr_)
    return out


def _octave(rng: np.random.Generator, prob: float) -> int:
    if rng.random() < prob:
        return 12 if rng.random() < 0.5 else -12
    return 0


def _octave_semis_fn(
    prob: float,
) -> Callable[[np.random.Generator], list[int]]:
    """Return a grain transposition function restricted to octaves."""
    return lambda r: [_octave(r, prob)]


def cloud_layered(
    layers: dict[int, np.ndarray],
    noise: np.ndarray | None,
    sr: int,
    key: Key,
    out_len: int,
    params: GrainParams,
    seed: int,
) -> np.ndarray:
    """Sum mono or stereo pitch-class sources moved along diatonic steps."""
    out = np.zeros((out_len, 2), dtype=np.float64)
    for pc in sorted(layers):
        rng = np.random.default_rng([seed, pc])

        def semis_fn(r: np.random.Generator, pc: int = pc) -> list[int]:
            s = int(r.integers(-params.degree_jitter, params.degree_jitter + 1))
            octv = _octave(r, params.octave_prob)
            main = diatonic_shift_semitones(pc, s, key) + octv
            harm = [diatonic_shift_semitones(pc, s + h, key) + octv
                    for h in params.harmony_steps]
            return [main] + harm

        out += granulate(layers[pc], sr, out_len, semis_fn, params, rng)
    if noise is not None:
        rng = np.random.default_rng([seed, 99])
        out += granulate(noise, sr, out_len, lambda r: [0], params, rng)
    return out


def cloud_naive(
    src: np.ndarray,
    sr: int,
    key: Key,
    out_len: int,
    params: GrainParams,
    seed: int,
) -> np.ndarray:
    """Grain a mono or stereo source with scale-quantized interval shifts."""
    rng = np.random.default_rng([seed, 0])

    def semis_fn(r: np.random.Generator) -> list[int]:
        s = int(r.integers(-params.degree_jitter, params.degree_jitter + 1))
        octv = _octave(r, params.octave_prob)
        main = quantized_scale_shift(s, key) + octv
        harm = [quantized_scale_shift(s + h, key) + octv for h in params.harmony_steps]
        return [main] + harm

    return granulate(src, sr, out_len, semis_fn, params, rng)


def cloud_whole_octave(
    src: np.ndarray,
    sr: int,
    out_len: int,
    params: GrainParams,
    seed: int,
) -> np.ndarray:
    """Grain a mono or stereo whole-signal source at octave transpositions."""
    rng = np.random.default_rng([seed, 1])
    return granulate(
        src, sr, out_len, _octave_semis_fn(params.octave_prob), params, rng
    )


def cloud_timbre_layers(
    layers: list[np.ndarray],
    sr: int,
    out_len: int,
    params_list: list[GrainParams],
    seed: int,
) -> np.ndarray:
    """Sum mono or stereo timbre-layer clouds with independent parameters."""
    if len(layers) != len(params_list):
        raise ValueError('layers and params_list must have the same length')
    out = np.zeros((out_len, 2), dtype=np.float64)
    for k, (layer, params) in enumerate(zip(layers, params_list)):
        rng = np.random.default_rng([seed, 200 + k])
        semis_fn = _octave_semis_fn(params.octave_prob)
        out += granulate(layer, sr, out_len, semis_fn, params, rng)
    return out


def timbre_layer_params(
    k: int, base: GrainParams = GrainParams()
) -> list[GrainParams]:
    """Return centroid-ordered grain parameters from long/sparse to short/dense."""
    out = []
    for i in range(k):
        grain_ms = 200.0 if k == 1 else 200.0 * 0.3 ** (i / (k - 1))
        density = 1.5 / (grain_ms / 1000.0)
        out.append(replace(base, grain_ms=grain_ms, density=density))
    return out


def cloud_pitch_aware(
    src: np.ndarray,
    chroma: np.ndarray,
    hop: int,
    sr: int,
    key: Key,
    out_len: int,
    params: GrainParams,
    seed: int,
) -> np.ndarray:
    """Pitch-aware mono or stereo cloud sharing the snapped chroma time axis."""
    rng = np.random.default_rng([seed, 2])
    n = len(src)

    def pos_semis_fn(
        r: np.random.Generator, start: float, length: int
    ) -> list[int]:
        d = grain_dominant_pc(chroma, hop, start, length)
        if d == -1 or d not in key.pcs:
            return [_octave(r, params.octave_prob)]
        s = int(r.integers(-params.degree_jitter, params.degree_jitter + 1))
        octv = _octave(r, params.octave_prob)
        # The grain reads ln*ratio samples from a clamped start, both set by the shift itself,
        # so look the dominant up again over that span until it agrees with the shift.
        for _ in range(4):
            ratio = 2.0 ** ((diatonic_shift_semitones(d, s, key) + octv) / 12.0)
            ln = min(length, int((n - 1) / ratio))
            read_start = min(max(start, 0.0), max(0.0, n - ln * ratio - 1.0))
            d2 = grain_dominant_pc(chroma, hop, read_start, ln * ratio)
            if d2 == d or d2 == -1 or d2 not in key.pcs:
                break
            d = d2
        main = diatonic_shift_semitones(d, s, key) + octv
        harm = [diatonic_shift_semitones(d, s + h, key) + octv
                for h in params.harmony_steps]
        return [main] + harm

    return granulate(
        src, sr, out_len, lambda r: [0], params, rng, pos_semis_fn
    )
