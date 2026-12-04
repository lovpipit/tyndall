"""Objective pitch-class metrics."""
from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Callable
from typing import TYPE_CHECKING

import numpy as np
from scipy.signal import butter, fftconvolve, sosfiltfilt

from .scale import Key, freq_to_midi
from .scale import diatonic_shift_semitones, snap_midi
from .shape import shape_dims
from .stft import stft

if TYPE_CHECKING:
    from .midi import Note
    from .shape import ShapeProgram


def _spectral_peaks(
    x: np.ndarray,
    sr: int,
    n_fft: int,
    hop: int,
    fmin: float,
    fmax: float,
    rel_threshold: float,
    a4: float,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Return peak frame indices, fractional MIDI pitches, and energies."""
    x = np.asarray(x, dtype=np.float64)
    if x.ndim == 2 and x.shape[1] == 1:
        x = x[:, 0]
    if x.ndim == 1:
        mag = np.abs(stft(x, n_fft, hop)).astype(np.float64)
    elif x.ndim == 2 and x.shape[1] >= 2:
        mag = None
        for channel in range(x.shape[1]):
            X = stft(x[:, channel], n_fft, hop)
            channel_mag = np.abs(X).astype(np.float64)
            del X
            if mag is None:
                mag = channel_mag ** 2
            else:
                mag += channel_mag ** 2
            del channel_mag
        np.sqrt(mag, out=mag)
    else:
        raise ValueError('x must be one- or two-dimensional audio')
    K = mag.shape[0]
    k_lo = max(1, math.ceil(fmin * n_fft / sr))
    k_hi = min(K - 2, math.floor(fmax * n_fft / sr))
    mid = mag[k_lo:k_hi + 1]
    frame_max = mid.max(axis=0) if mid.size else np.zeros(mag.shape[1])
    is_pk = (
        (mid > mag[k_lo - 1:k_hi])
        & (mid >= mag[k_lo + 1:k_hi + 2])
        & (mid >= rel_threshold * frame_max[None, :])
        & (mid > 0)
    )
    ki, mi = np.nonzero(is_pk)
    k = ki + k_lo
    if k.size == 0:
        return mi, np.empty(0), np.empty(0)
    tiny = 1e-30
    a = np.log(np.maximum(mag[k - 1, mi], tiny))
    b = np.log(np.maximum(mag[k, mi], tiny))
    c = np.log(np.maximum(mag[k + 1, mi], tiny))
    den = a - 2.0 * b + c
    delta = np.where(den < 0, 0.5 * (a - c) / np.where(den < 0, den, -1.0), 0.0)
    delta = np.clip(delta, -0.5, 0.5)
    midi = freq_to_midi((k + delta) * sr / n_fft, a4)
    energy = mag[k, mi] ** 2
    return mi, midi, energy


def pitch_class_profile(
    x: np.ndarray,
    sr: int,
    n_fft: int = 16384,
    hop: int = 4096,
    fmin: float = 60.0,
    fmax: float = 4000.0,
    rel_threshold: float = 0.05,
    a4: float = 440.0,
) -> tuple[np.ndarray, float]:
    """Peak-energy chroma; stereo channel powers are combined before peak picking."""
    _, midi, energy = _spectral_peaks(
        x, sr, n_fft, hop, fmin, fmax, rel_threshold, a4
    )
    profile = np.zeros(12)
    if midi.size == 0:
        return profile, 0.0
    note = np.rint(midi).astype(np.int64)
    dev = np.abs(midi - note) * 100.0
    profile = np.bincount(note % 12, weights=energy, minlength=12)
    total = profile.sum()
    if total > 0:
        profile = profile / total
    return profile, float(np.median(dev))


def dominant_pitch_class(
    x: np.ndarray,
    sr: int,
    n_fft: int = 16384,
    hop: int = 4096,
    fmin: float = 60.0,
    fmax: float = 4000.0,
    rel_threshold: float = 0.05,
) -> int:
    """Return the strongest accumulated peak pitch class, or -1 without peaks."""
    _, midi, energy = _spectral_peaks(
        x, sr, n_fft, hop, fmin, fmax, rel_threshold, 440.0
    )
    if midi.size == 0:
        return -1
    note = np.rint(midi).astype(np.int64)
    profile = np.bincount(note % 12, weights=energy, minlength=12)
    return int(np.argmax(profile))


def dominant_out_of_key_ratio(
    x: np.ndarray,
    sr: int,
    key: Key,
    n_fft: int = 16384,
    hop: int = 4096,
    fmin: float = 60.0,
    fmax: float = 4000.0,
    rel_threshold: float = 0.05,
) -> float:
    """Out-of-key dominant frames; stereo channel powers are combined first."""
    frames, midi, energy = _spectral_peaks(
        x, sr, n_fft, hop, fmin, fmax, rel_threshold, 440.0
    )
    if midi.size == 0:
        return 0.0
    n_frames = int(frames.max()) + 1
    note = np.rint(midi).astype(np.int64)
    chroma = np.bincount(
        frames * 12 + note % 12,
        weights=energy,
        minlength=n_frames * 12,
    ).reshape(n_frames, 12)
    frame_energy = chroma.sum(axis=1)
    total = frame_energy.sum()
    if total <= 0:
        return 0.0
    dominant = chroma.argmax(axis=1)
    in_key = np.isin(dominant, key.pcs)
    return float(frame_energy[~in_key].sum() / total)


def out_of_key_ratio(profile: np.ndarray, key: Key) -> float:
    """Fraction of profile energy on pitch classes outside the key."""
    p = np.asarray(profile, dtype=np.float64)
    total = p.sum()
    if total <= 0:
        return 0.0
    mask = np.ones(12, dtype=bool)
    mask[list(key.pcs)] = False
    return float(p[mask].sum() / total)


def diatonic_chroma_map(
    src_chroma: np.ndarray,
    key: Key,
    steps: int,
) -> np.ndarray:
    """Map folded in-key shifts onto each original pitch class.

    Out-of-key pitch classes use their fold only to select the shift; their
    heard pitch class is ``(pc + shift) % 12``.
    """
    source = np.asarray(src_chroma, dtype=np.float64)
    if source.shape != (12,):
        raise ValueError('src_chroma must have shape (12,)')
    out = np.zeros(12, dtype=np.float64)
    in_key = set(key.pcs)
    for pc, energy in enumerate(source):
        if energy == 0.0:
            continue
        folded = pc if pc in in_key else snap_midi(60 + pc, key) % 12
        shift = diatonic_shift_semitones(folded, steps, key)
        out[(pc + shift) % 12] += energy
    return out


def chroma_correlation(a: np.ndarray, b: np.ndarray) -> float:
    """Return Pearson correlation, or zero when either chroma is near constant."""
    first = np.asarray(a, dtype=np.float64)
    second = np.asarray(b, dtype=np.float64)
    if first.shape != (12,) or second.shape != (12,):
        raise ValueError('chroma vectors must have shape (12,)')
    first_scale = max(1.0, float(np.max(np.abs(first))))
    second_scale = max(1.0, float(np.max(np.abs(second))))
    if (
        float(np.ptp(first)) <= 1e-12 * first_scale
        or float(np.ptp(second)) <= 1e-12 * second_scale
    ):
        return 0.0
    first_centered = first - np.mean(first)
    second_centered = second - np.mean(second)
    first_norm = float(np.linalg.norm(first_centered))
    second_norm = float(np.linalg.norm(second_centered))
    return float(np.dot(first_centered, second_centered) / (first_norm * second_norm))


def check_melody_note(
    source: np.ndarray,
    heard: np.ndarray,
    sr: int,
    key: Key,
    program: ShapeProgram,
    note: Note,
    steps: int,
    s: float,
) -> dict[str, float | int | bool | None]:
    """Compare mapped source chroma with a rendered note's latter half.

    The source span covers grains still sounding in the second half: one grain
    length before the half, plus spray. The exact formula assumes speed == 1.0;
    ``s`` is the shape value used to render the note.
    """
    grain_dur_s = shape_dims(s)[0] / 1000.0
    source_start_s = (
        program.start_s
        + program.speed * note.dur_s / 2.0
        - program.spray_s
        - grain_dur_s
    )
    source_stop_s = (
        program.start_s + program.speed * note.dur_s + program.spray_s
    )
    source_lo = max(0, min(len(source), round(source_start_s * sr)))
    source_hi = max(0, min(len(source), round(source_stop_s * sr)))
    heard_lo = max(
        0,
        min(len(heard), round((note.start_s + note.dur_s / 2.0) * sr)),
    )
    heard_hi = max(
        0,
        min(len(heard), round((note.start_s + note.dur_s) * sr)),
    )
    if source_hi <= source_lo or heard_hi <= heard_lo:
        return {'corr': 0.0, 'best_steps': None, 'match': False}

    src_chroma = pitch_class_profile(source[source_lo:source_hi], sr)[0]
    heard_chroma = pitch_class_profile(heard[heard_lo:heard_hi], sr)[0]
    if not np.any(src_chroma) or not np.any(heard_chroma):
        return {'corr': 0.0, 'best_steps': None, 'match': False}

    corr = chroma_correlation(
        diatonic_chroma_map(src_chroma, key, steps),
        heard_chroma,
    )
    candidates = sorted(range(-6, 7), key=lambda candidate: (abs(candidate), candidate))
    best_steps = max(
        candidates,
        key=lambda candidate: chroma_correlation(
            diatonic_chroma_map(src_chroma, key, candidate),
            heard_chroma,
        ),
    )
    return {
        'corr': corr,
        'best_steps': best_steps,
        'match': best_steps % 7 == steps % 7,
    }


def stereo_stats(
    x: np.ndarray, sr: int = 44100, window_s: float = 0.1
) -> dict[str, float]:
    """Return whole-signal correlation, side energy, and negative-window share."""
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim == 1:
        left = signal
        right = signal
    elif signal.ndim == 2 and signal.shape[1] == 2:
        left = signal[:, 0]
        right = signal[:, 1]
    else:
        raise ValueError('x must be mono or have shape (n, 2)')

    window = round(window_s * sr)
    if window <= 0:
        raise ValueError('window_s * sr must be at least one sample')
    if len(left) == 0:
        return {'lr_corr': 0.0, 'side_share': 0.0, 'neg_window_share': 0.0}

    left_centered = left - np.mean(left)
    right_centered = right - np.mean(right)
    left_var = float(np.sum(left_centered ** 2, dtype=np.float64))
    right_var = float(np.sum(right_centered ** 2, dtype=np.float64))
    if left_var <= 0.0 or right_var <= 0.0:
        lr_corr = 0.0
    elif np.array_equal(left, right):
        lr_corr = 1.0
    else:
        lr_corr = float(
            np.sum(left_centered * right_centered, dtype=np.float64)
            / np.sqrt(left_var * right_var)
        )
        lr_corr = float(np.clip(lr_corr, -1.0, 1.0))
    del left_centered, right_centered

    mid = (left + right) / 2.0
    side = (left - right) / 2.0
    mid_energy = float(np.sum(mid ** 2, dtype=np.float64))
    side_energy = float(np.sum(side ** 2, dtype=np.float64))
    del mid, side
    stereo_energy = mid_energy + side_energy
    side_share = side_energy / stereo_energy if stereo_energy > 0.0 else 0.0

    if len(left) < window:
        left_windows = left.reshape(1, -1)
        right_windows = right.reshape(1, -1)
    else:
        n_windows = len(left) // window
        stop = n_windows * window
        left_windows = left[:stop].reshape(n_windows, window)
        right_windows = right[:stop].reshape(n_windows, window)
    left_windows = left_windows - left_windows.mean(axis=1, keepdims=True)
    right_windows = right_windows - right_windows.mean(axis=1, keepdims=True)
    left_power = np.sum(left_windows ** 2, axis=1, dtype=np.float64)
    right_power = np.sum(right_windows ** 2, axis=1, dtype=np.float64)
    valid = (left_power > 0.0) & (right_power > 0.0)
    if np.any(valid):
        covariance = np.sum(
            left_windows * right_windows, axis=1, dtype=np.float64
        )
        neg_window_share = float(np.mean(covariance[valid] < 0.0))
    else:
        neg_window_share = 0.0
    return {
        'lr_corr': lr_corr,
        'side_share': float(side_share),
        'neg_window_share': neg_window_share,
    }


def format_table(rows: list[tuple[str, float, float, float]]) -> str:
    """Markdown table; rows are (name, partial ratio, dominant ratio, median cents)."""
    lines = [
        '| name | 分音调外 % | 主导音调外 % | 中位偏差 cents |',
        '|---|---:|---:|---:|',
    ]
    for name, partial, dominant, cents in rows:
        lines.append(
            f'| {name} | {100.0 * partial:.2f} | {100.0 * dominant:.2f} | {cents:.2f} |'
        )
    return '\n'.join(lines)


def envelope_rate(sr: int, rate: float = 200.0) -> float:
    """Return the actual envelope sample rate after integer decimation."""
    return sr / max(1, round(sr / rate))


def band_envelope(
    x: np.ndarray,
    sr: int,
    f_lo: float,
    f_hi: float,
    rate: float = 200.0,
    smooth_s: float = 0.04,
) -> np.ndarray:
    """Return a band-power envelope sampled at ``envelope_rate(sr, rate)``."""
    signal = np.asarray(x, dtype=np.float64)
    if signal.ndim not in {1, 2}:
        raise ValueError('x must be one- or two-dimensional audio')
    if sr <= 0 or rate <= 0.0:
        raise ValueError('sr and rate must be positive')
    nyquist = sr / 2.0
    upper = min(float(f_hi), 0.98 * nyquist)
    if f_lo <= 0.0:
        sos = butter(4, upper, btype='lowpass', fs=sr, output='sos')
    else:
        sos = butter(
            4,
            (float(f_lo), upper),
            btype='bandpass',
            fs=sr,
            output='sos',
        )
    filtered = sosfiltfilt(sos, signal, axis=0)
    power = filtered * filtered
    if power.ndim == 2:
        power = power.mean(axis=1)
    window_length = max(1, round(smooth_s * sr))
    window = np.hanning(window_length)
    window_sum = float(window.sum())
    if window_sum == 0.0:
        window = np.ones(window_length, dtype=np.float64)
        window_sum = float(window_length)
    window /= window_sum
    smoothed = fftconvolve(power, window, mode='same')
    envelope = np.sqrt(np.maximum(smoothed, 0.0))
    step = max(1, round(sr / rate))
    return envelope[::step]


def envelope_xcorr(
    a: np.ndarray,
    b: np.ndarray,
    rate: float,
    max_lag_s: float,
    trim_s: float | None = None,
) -> tuple[np.ndarray, np.ndarray]:
    """Return fixed-span Pearson correlations for signed envelope lags."""
    first = np.asarray(a, dtype=np.float64).reshape(-1)
    second = np.asarray(b, dtype=np.float64).reshape(-1)
    if len(first) != len(second):
        raise ValueError('envelopes must have the same length')
    if rate <= 0.0 or max_lag_s < 0.0:
        raise ValueError('rate must be positive and max_lag_s non-negative')
    trim_time = max_lag_s if trim_s is None else max(trim_s, max_lag_s)
    trim = round(trim_time * rate)
    if len(first) <= 2 * trim:
        raise ValueError('envelopes are too short for the requested trim')

    max_lag = round(max_lag_s * rate)
    lag_samples = np.arange(-max_lag, max_lag + 1, dtype=np.int64)
    lags_s = lag_samples.astype(np.float64) / rate
    reference = first[trim:len(first) - trim]
    reference = reference - reference.mean()
    reference_power = float(np.sum(reference * reference, dtype=np.float64))
    corr = np.zeros(len(lag_samples), dtype=np.float64)
    for index, lag in enumerate(lag_samples):
        compared = second[trim + lag:len(second) - trim + lag]
        compared = compared - compared.mean()
        compared_power = float(
            np.sum(compared * compared, dtype=np.float64)
        )
        if reference_power == 0.0 or compared_power == 0.0:
            continue
        corr[index] = float(
            np.clip(
                np.sum(reference * compared, dtype=np.float64)
                / np.sqrt(reference_power * compared_power),
                -1.0,
                1.0,
            )
        )
    return lags_s, corr


READ_OFFSET_BANDS = (
    (100.0, 250.0),
    (700.0, 1400.0),
    (3000.0, 5000.0),
)


@dataclass(frozen=True)
class ReadOffsetTrack:
    """Per-window source read offsets and their correlations."""

    times_s: np.ndarray
    offsets_s: np.ndarray
    correlations: np.ndarray

    @property
    def median_offset_s(self) -> float:
        """Return the median usable offset, or nan when none are usable."""
        if self.offsets_s.size == 0 or np.all(np.isnan(self.offsets_s)):
            return float('nan')
        return float(np.nanmedian(self.offsets_s))


def track_read_offsets(
    out_env: np.ndarray,
    src_env: np.ndarray,
    rate: float,
    start_s: float,
    speed: float = 1.0,
    window_s: float = 3.0,
    search_s: float = 2.5,
    expected_s: Callable[[float], float] | None = None,
    rel_speed: float = 1.0,
    min_coverage: float = 0.8,
) -> ReadOffsetTrack:
    """Track source read offsets using sqrt-compressed envelope correlation."""
    output = np.asarray(out_env, dtype=np.float64)
    source = np.asarray(src_env, dtype=np.float64)
    if output.ndim != 1 or source.ndim != 1:
        raise ValueError('envelopes must be one-dimensional')
    if (
        not math.isfinite(rate)
        or not math.isfinite(window_s)
        or not math.isfinite(search_s)
        or rate <= 0.0
        or window_s <= 0.0
        or search_s < 0.0
    ):
        raise ValueError(
            'rate and window_s must be positive and search_s non-negative'
        )

    window = max(1, round(window_s * rate))
    n_windows = len(output) // window
    if n_windows == 0:
        empty = np.empty(0, dtype=np.float64)
        return ReadOffsetTrack(empty.copy(), empty.copy(), empty.copy())

    times_s = (
        (np.arange(n_windows, dtype=np.float64) + 0.5) * window / rate
    )
    offsets_s = np.full(n_windows, np.nan, dtype=np.float64)
    correlations = np.full(n_windows, np.nan, dtype=np.float64)
    if len(source) == 0:
        return ReadOffsetTrack(times_s, offsets_s, correlations)
    sample_offsets_s = np.arange(window, dtype=np.float64) / rate
    max_search_samples = math.floor(search_s * rate)
    search_offsets_s = (
        np.arange(
            -max_search_samples,
            max_search_samples + 1,
            dtype=np.float64,
        )
        / rate
    )
    source_times_s = np.arange(len(source), dtype=np.float64) / rate
    source_end_s = len(source) / rate

    # Compression prevents isolated loud envelope peaks from dominating the fit.
    compressed_output = np.sqrt(np.maximum(output, 0.0))
    compressed_source = np.sqrt(np.maximum(source, 0.0))
    for index, time_s in enumerate(times_s):
        output_piece = compressed_output[index * window:(index + 1) * window]
        output_mean = float(np.mean(output_piece))
        if np.std(output_piece) <= 1e-12 * max(1.0, output_mean):
            continue

        centre_s = float(expected_s(time_s)) if expected_s is not None else 0.0
        candidates_s = centre_s + search_offsets_s
        output_times_s = index * window / rate + sample_offsets_s
        relative_times_s = output_times_s - time_s
        source_sample_times_s = (
            start_s
            + speed * time_s
            + candidates_s[:, None]
            + speed * rel_speed * relative_times_s[None, :]
        )
        covered = (
            (source_sample_times_s >= 0.0)
            & (source_sample_times_s <= source_end_s)
        )
        counts = covered.sum(axis=1)
        enough = counts >= min_coverage * window
        if not np.any(enough):
            continue

        source_pieces = np.interp(
            source_sample_times_s.ravel(),
            source_times_s,
            compressed_source,
        ).reshape(source_sample_times_s.shape)
        covered_float = covered.astype(np.float64)
        safe_counts = np.maximum(counts, 1)
        output_means = (
            np.sum(covered_float * output_piece[None, :], axis=1)
            / safe_counts
        )
        source_means = (
            np.sum(covered_float * source_pieces, axis=1) / safe_counts
        )
        output_centered = output_piece[None, :] - output_means[:, None]
        source_centered = source_pieces - source_means[:, None]
        output_power = np.sum(
            covered_float * output_centered * output_centered,
            axis=1,
        )
        source_power = np.sum(
            covered_float * source_centered * source_centered,
            axis=1,
        )
        output_std = np.sqrt(output_power / safe_counts)
        source_std = np.sqrt(source_power / safe_counts)
        usable = (
            enough
            & (output_std > 1e-12 * np.maximum(1.0, output_means))
            & (source_std > 1e-12 * np.maximum(1.0, source_means))
        )
        if not np.any(usable):
            continue

        covariance = np.sum(
            covered_float * output_centered * source_centered,
            axis=1,
        )
        scores = np.full(len(candidates_s), -np.inf, dtype=np.float64)
        scores[usable] = covariance[usable] / np.sqrt(
            output_power[usable] * source_power[usable]
        )
        best = int(np.argmax(scores))
        offsets_s[index] = candidates_s[best]
        correlations[index] = np.clip(scores[best], -1.0, 1.0)

    return ReadOffsetTrack(times_s, offsets_s, correlations)
