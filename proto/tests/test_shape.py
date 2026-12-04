"""Contract tests for the grain-shape control."""
from __future__ import annotations

import inspect
import math
from dataclasses import FrozenInstanceError

import numpy as np
import pytest
from scipy.signal import fftconvolve

from gss.scale import parse_key
from gss.stft import istft, stft
from gss.shape import (
    ShapeProgram,
    _istft_fast,
    _istft_setup,
    _sub_seed,
    iter_subbands,
    shape_cloud,
    shape_cloud_spectral,
    shape_cloud_time,
    shape_dims,
    shape_render,
    shape_sweep,
)

SR = 44100
KEY = parse_key('A')
N_PAD = 1 << 20


def sines(freqs, dur=3.0, amps=None):
    """Return a sum of sine waves."""
    t = np.arange(int(dur * SR), dtype=np.float64) / SR
    amps = amps or [0.3] * len(freqs)
    return sum(
        a * np.sin(2.0 * np.pi * f * t)
        for f, a in zip(freqs, amps)
    )


def middle_spectrum(y):
    """Power spectrum of the windowed middle half, zero-padded for precision."""
    seg = y[len(y) // 4:3 * len(y) // 4]
    seg = seg * np.hanning(len(seg))
    return np.abs(np.fft.rfft(seg, n=N_PAD)) ** 2


def refine(spec, k):
    """Refine FFT bin k by log-parabolic interpolation."""
    a, b, c = (
        math.log(spec[k - 1] + 1e-300),
        math.log(spec[k] + 1e-300),
        math.log(spec[k + 1] + 1e-300),
    )
    d = 0.5 * (a - c) / (a - 2.0 * b + c)
    return (k + d) * SR / N_PAD


def freq_near(y, f0, half_width=5.0):
    """Return the strongest refined frequency close to f0."""
    spec = middle_spectrum(y)
    lo = int((f0 - half_width) * N_PAD / SR)
    hi = int((f0 + half_width) * N_PAD / SR)
    return refine(spec, lo + int(np.argmax(spec[lo:hi])))


def stereo(mono):
    return np.column_stack([mono, mono])


def chord(dur=3.0):
    return stereo(sines([220.0, 277.18, 329.63], dur, [0.2, 0.2, 0.2]))


def rms(y):
    return float(np.sqrt(np.mean(np.asarray(y, dtype=np.float64) ** 2)))


def rms_envelope(y, trim_s=0.5, frame=441):
    """Non-overlapping 10 ms RMS envelope, combining both channels."""
    trim = int(trim_s * SR)
    seg = y[trim:len(y) - trim] if trim else y
    n_frames = len(seg) // frame
    framed = seg[:n_frames * frame].reshape(n_frames, frame, 2)
    return np.sqrt(np.mean(framed * framed, axis=(1, 2)))


def graininess(y, trim_s=0.5):
    env = rms_envelope(y, trim_s)
    return float(env.std() / (env.mean() + 1e-300))


def assert_output(y, out_len):
    assert y.shape == (out_len, 2)
    assert y.dtype == np.float64
    assert np.all(np.isfinite(y))


def faded_tone(freq, start_s, stop_s, total_s=3.0, amp=0.3):
    """A gated tone with 10 ms raised-cosine edge fades."""
    out = np.zeros(int(total_s * SR), dtype=np.float64)
    start = int(start_s * SR)
    stop = int(stop_s * SR)
    t = np.arange(stop - start, dtype=np.float64) / SR
    segment = amp * np.sin(2.0 * np.pi * freq * t)
    fade_n = int(0.01 * SR)
    fade = 0.5 - 0.5 * np.cos(np.linspace(0.0, np.pi, fade_n))
    segment[:fade_n] *= fade
    segment[-fade_n:] *= fade[::-1]
    out[start:stop] = segment
    return out


def demod_envelope(y, freq, win_s=0.012, step_s=0.005):
    """Complex-demodulated magnitude with a short moving-average low-pass."""
    mono = np.mean(y, axis=1)
    t = np.arange(len(mono), dtype=np.float64) / SR
    mixed = mono * np.exp(-2j * np.pi * freq * t)
    width = int(win_s * SR)
    smooth = fftconvolve(mixed, np.ones(width) / width, mode='same')
    return np.abs(smooth)[::int(step_s * SR)]


def remove_trend(env, trend_s=0.1, step_s=0.005):
    """Subtract a centered moving average, keeping only fast fluctuations."""
    width = max(3, int(trend_s / step_s) | 1)
    padded = np.pad(env, width // 2, mode='reflect')
    return env - np.convolve(padded, np.ones(width) / width, mode='valid')


def tone_pair_input():
    """220 Hz at 0.5-1.5 s plus 1760 Hz at 1.0-2.0 s, 3 s long, dual mono."""
    return stereo(faded_tone(220.0, 0.5, 1.5) + faded_tone(1760.0, 1.0, 2.0))


def envelope_correlations(prog, transform=None, trim_s=0.5, seeds=range(6)):
    """Per-seed Pearson correlation of the two tone envelopes at s=0 and s=1."""
    x = tone_pair_input()
    trim = int(trim_s / 0.005)
    found = {0.0: [], 1.0: []}
    for seed in seeds:
        for s in found:
            out = shape_cloud(x, SR, KEY, s, prog, seed=seed, out_len=len(x))
            low = demod_envelope(out, 220.0)
            high = demod_envelope(out, 1760.0)
            if transform is not None:
                low, high = transform(low), transform(high)
            found[s].append(
                float(np.corrcoef(low[trim:-trim], high[trim:-trim])[0, 1])
            )
    return found


@pytest.fixture(scope='module')
def shaped_chord():
    """Shared renders for the graininess, continuity, and level contracts."""
    source = chord(3.0)
    prog = ShapeProgram(start_s=0.0, spray_s=0.15)
    values = (0.0, 0.4, 0.45, 0.5, 0.55, 0.6, 1.0)
    rendered = {
        s: shape_cloud(source, SR, KEY, s, prog, seed=37, out_len=len(source))
        for s in values
    }
    return source, prog, rendered


def test_shape_dims():
    assert shape_dims(0.0) == (30.0, 120.0)
    assert shape_dims(1.0) == (800.0, 1.0)
    dur, bw = shape_dims(0.5)
    assert 150.0 <= dur <= 160.0
    assert 10.0 <= bw <= 12.0

    dims = np.array([shape_dims(s) for s in np.linspace(0.0, 1.0, 21)])
    assert np.all(np.diff(dims[:, 0]) > 0.0)
    assert np.all(np.diff(dims[:, 1]) < 0.0)
    assert shape_dims(-1.0) == shape_dims(0.0)
    assert shape_dims(2.0) == shape_dims(1.0)

    prog = ShapeProgram()
    assert prog == ShapeProgram(
        start_s=4.0,
        speed=1.0,
        spray_s=0.15,
        overlap=2.0,
        grain_jitter=0.2,
    )
    with pytest.raises(FrozenInstanceError):
        prog.start_s = 0.0


def test_full_width_subband_is_lazy_and_bit_identical():
    rng = np.random.default_rng(1)
    x = rng.standard_normal((4096, 2))
    generated = iter_subbands(x, SR, 120.0)
    assert inspect.isgenerator(generated)
    bands = list(generated)
    assert len(bands) == 1
    assert np.array_equal(bands[0][1], x)


def test_subbands_reconstruct_stereo_noise():
    rng = np.random.default_rng(2)
    x = rng.standard_normal((2 * SR, 2))
    bands = list(iter_subbands(x, SR, 12.0))
    centers = np.array([center for center, _ in bands])
    assert len(bands) > 5
    assert np.all(np.diff(centers) > 0.0)
    reconstructed = np.sum([band for _, band in bands], axis=0)
    peak = np.max(np.abs(x))
    assert np.max(np.abs(reconstructed - x)) < 1e-6 * peak


def test_subbands_apply_the_same_weight_to_both_channels():
    rng = np.random.default_rng(3)
    left = rng.standard_normal(2 * SR)
    x = np.column_stack([left, 0.5 * left])
    peak = np.max(np.abs(x))
    for _, band in iter_subbands(x, SR, 12.0):
        np.testing.assert_allclose(
            band[:, 1], 0.5 * band[:, 0], rtol=0.0, atol=1e-9 * peak
        )


def test_subbands_skip_empty_bands_and_support_next():
    rng = np.random.default_rng(4)
    noise_bands = list(iter_subbands(rng.standard_normal((SR, 2)), SR, 12.0))
    x = stereo(sines([440.0], dur=2.0))
    generated = iter_subbands(x, SR, 12.0)
    first = next(generated)
    assert isinstance(first[0], float)
    assert first[1].shape == x.shape
    bands = [first, *list(generated)]
    assert len(bands) < len(noise_bands)


def test_time_engine_preserves_sine_frequency():
    x = stereo(sines([440.0], dur=3.0))
    prog = ShapeProgram(start_s=0.5, speed=1.0, spray_s=0.0)
    out = shape_cloud_time(x, SR, 0.0, prog, seed=4, out_len=len(x))
    assert_output(out, len(x))
    assert freq_near(out[:, 0], 440.0) == pytest.approx(440.0, abs=1.0)


def test_graininess_falls_with_shape(shaped_chord):
    _, _, rendered = shaped_chord
    vertical = graininess(rendered[0.0])
    horizontal = graininess(rendered[1.0])
    print(f'graininess s=0: {vertical:.6f}; s=1: {horizontal:.6f}')
    assert vertical > horizontal


def test_frequency_independence_rises_with_shape():
    # A moving playhead adds a slow trend shared by both engines (both tones follow the same
    # scan), which hides the grain-shape effect. Freezing it at the middle of the tone overlap
    # leaves only how the two tones move together inside the spray window.
    prog = ShapeProgram(start_s=1.25, speed=0.0, spray_s=0.4)
    found = envelope_correlations(prog)
    vertical = float(np.mean(found[0.0]))
    horizontal = float(np.mean(found[1.0]))
    difference = vertical - horizontal
    print(
        f'frozen playhead envelope correlation s=0: {vertical:.6f}; '
        f's=1: {horizontal:.6f}; difference: {difference:.6f}'
    )
    assert difference >= 0.2


def test_frequency_independence_with_moving_playhead():
    # Moving playhead (start 0, speed 1): raw envelope correlations are dominated by the shared
    # scan trend and vary a lot from seed to seed, so compare the fast fluctuations after
    # removing it. The raw difference is printed for reference only.
    prog = ShapeProgram(start_s=0.0, speed=1.0, spray_s=0.4)
    raw = envelope_correlations(prog)
    fast = envelope_correlations(prog, transform=remove_trend)
    raw_diff = float(np.mean(raw[0.0]) - np.mean(raw[1.0]))
    fast_diff = float(np.mean(fast[0.0]) - np.mean(fast[1.0]))
    print(
        f'moving playhead raw correlation difference: {raw_diff:.6f}; '
        f'trend-removed: {fast_diff:.6f} '
        f'(s=0 {np.mean(fast[0.0]):.6f}, s=1 {np.mean(fast[1.0]):.6f})'
    )
    assert fast_diff >= 0.2


def test_output_level_follows_the_span_the_playhead_reads():
    # A sparse layer (loud first half, near silence after) read from its quiet half must stay
    # quiet instead of being scaled up to the whole-layer level.
    rng = np.random.default_rng(13)
    layer = np.zeros((6 * SR, 2))
    layer[:3 * SR] = 0.5 * chord(3.0)
    layer[3 * SR:] = 1e-3 * rng.standard_normal((3 * SR, 2))
    prog = ShapeProgram(start_s=4.0, speed=0.5, spray_s=0.15)
    span = layer[int(3.85 * SR):int(5.15 * SR)]
    for s in (0.0, 0.5, 1.0):
        out = shape_cloud(layer, SR, KEY, s, prog, seed=3, out_len=2 * SR)
        assert_output(out, 2 * SR)
        assert abs(20.0 * np.log10(rms(out) / rms(span))) < 1.0


@pytest.mark.parametrize('seed', range(4))
def test_sweep_goes_from_grainy_to_smooth(seed):
    source = chord(3.0)
    out = shape_sweep(
        [source], SR, KEY, np.linspace(0.0, 1.0, 9),
        ShapeProgram(start_s=0.0), seed=seed, out_len=len(source),
    )
    fifth = len(out) // 5
    assert graininess(out[:fifth], 0.1) > graininess(out[-fifth:], 0.1)


def test_sweep_accepts_degenerate_point_sets():
    source = chord(0.5)
    prog = ShapeProgram(start_s=0.0)
    for points in ([0.3], [0.0, 0.5, 0.5, 1.0], [1.0, 0.0], [-1.0, 2.0]):
        out = shape_sweep(
            [source], SR, KEY, points, prog, seed=14, out_len=len(source)
        )
        assert_output(out, len(source))
    with pytest.raises(ValueError):
        shape_sweep([source], SR, KEY, [], prog, seed=14, out_len=len(source))


def test_fast_istft_matches_reference_istft():
    rng = np.random.default_rng(15)
    x = rng.standard_normal(3 * SR)
    for n_fft, hop in ((8192, 1024), (4096, 512), (2048, 600)):
        spectrum = stft(x, n_fft, hop)
        window, wsum = _istft_setup(n_fft, hop, spectrum.shape[1])
        fast = _istft_fast(spectrum, n_fft, hop, len(x), window, wsum)
        reference = istft(spectrum, n_fft, hop, len(x))
        assert np.max(np.abs(fast - reference)) < 1e-12 * np.max(np.abs(x))
        longer = _istft_fast(spectrum, n_fft, hop, len(x) + 500, window, wsum)
        assert len(longer) == len(x) + 500


def test_playhead_crop_does_not_change_the_time_engine_output():
    rng = np.random.default_rng(16)
    layer = chord(12.0) + 0.02 * rng.standard_normal((12 * SR, 2))
    prog = ShapeProgram(start_s=5.0, speed=1.0, spray_s=0.15)
    out_len = 2 * SR
    for s in (0.0, 0.25):
        cropped = shape_cloud(layer, SR, KEY, s, prog, seed=17, out_len=out_len)
        direct = shape_cloud_time(layer, SR, s, prog, seed=17, out_len=out_len)
        assert rms(cropped) > 0.0
        np.testing.assert_allclose(
            # sqrt band weights have longer band-filter tails, so the crop edge leaks a little
            # further in; 1e-5 of the normalised level is still about -100 dB.
            cropped / rms(cropped), direct / rms(direct), rtol=0.0, atol=1e-5
        )


def test_single_point_sweep_is_the_plain_render():
    layers = [chord(2.0), 0.3 * chord(2.0)[::-1]]
    prog = ShapeProgram(start_s=0.0)
    sweep = shape_sweep(
        layers, SR, KEY, [0.5], prog, seed=5, out_len=2 * SR
    )
    plain = shape_render(
        layers, SR, KEY, 0.5, prog, _sub_seed(5, 10_000), 2 * SR
    )
    assert np.array_equal(sweep, plain)


def test_sweep_crossfade_is_equal_power_across_windows(monkeypatch):
    # Stand-in renders: independent unit-variance noise per point, so the sweep's variance at
    # every instant is the sum of squared weights and must stay 1 through all seams.
    def fake_render(layer, sr, key, s, prog, seed, out_len, target):
        return np.random.default_rng(seed).standard_normal((out_len, 2))

    monkeypatch.setattr('gss.shape._render_cloud', fake_render)
    out_len = 4 * SR
    for points in (np.linspace(0.0, 1.0, 9), [0.2, 0.5, 0.5, 0.9], [0.5]):
        out = shape_sweep(
            [chord(0.1)], SR, KEY, points, ShapeProgram(start_s=0.0), seed=18,
            out_len=out_len,
        )
        assert out.shape == (out_len, 2)
        for part in np.array_split(out, 16):
            assert abs(20.0 * np.log10(rms(part))) < 0.25


def test_sweep_of_a_stationary_layer_keeps_its_overall_level():
    source = chord(6.0)
    out = shape_sweep(
        [source], SR, KEY, np.linspace(0.0, 1.0, 9),
        ShapeProgram(start_s=0.0), seed=18, out_len=len(source),
    )
    assert abs(20.0 * np.log10(rms(out) / rms(source))) < 1.0


def test_crossfade_continuity(shaped_chord):
    source, _, rendered = shaped_chord
    for s in (0.4, 0.5, 0.6, 0.45, 0.55):
        assert_output(rendered[s], len(source))

    levels_db = np.array([
        20.0 * np.log10(rms(rendered[s]) + 1e-300)
        for s in (0.4, 0.5, 0.6)
    ])
    spread = float(np.ptp(levels_db))
    print(
        'crossfade RMS dB s=0.4/0.5/0.6: '
        f'{levels_db[0]:.6f}, {levels_db[1]:.6f}, {levels_db[2]:.6f}; '
        f'spread: {spread:.6f} dB'
    )
    assert spread < 1.5


def test_shape_sweep_and_render_contracts():
    source = chord(2.0)
    rng = np.random.default_rng(5)
    noise = 0.03 * rng.standard_normal(source.shape)
    noise[:, 1] = 0.7 * noise[:, 0] + 0.3 * noise[:, 1]
    layers = [source, noise]
    prog = ShapeProgram(start_s=0.0)
    s_points = np.linspace(0.0, 1.0, 9)

    for out_len in (len(source), int(1.5 * len(source))):
        out = shape_sweep(
            layers, SR, KEY, s_points, prog, seed=6, out_len=out_len
        )
        assert_output(out, out_len)
        assert np.any(out != 0.0)

    rendered = shape_render(
        layers, SR, KEY, 0.5, prog, seed=6, out_len=len(source)
    )
    assert_output(rendered, len(source))


def test_determinism(shaped_chord):
    source, prog, first = shaped_chord
    for s in (0.0, 0.5, 1.0):
        repeat = shape_cloud(
            source, SR, KEY, s, prog, seed=37, out_len=len(source)
        )
        assert np.array_equal(first[s], repeat)
    different = shape_cloud(
        source, SR, KEY, 0.5, prog, seed=38, out_len=len(source)
    )
    assert not np.array_equal(first[0.5], different)

    small = chord(0.25)
    small_prog = ShapeProgram(start_s=0.0)
    layers = [small, 0.5 * small]
    render_a = shape_render(
        layers, SR, KEY, 0.5, small_prog, seed=7, out_len=len(small)
    )
    render_b = shape_render(
        layers, SR, KEY, 0.5, small_prog, seed=7, out_len=len(small)
    )
    render_c = shape_render(
        layers, SR, KEY, 0.5, small_prog, seed=70, out_len=len(small)
    )
    assert np.array_equal(render_a, render_b)
    assert not np.array_equal(render_a, render_c)

    points = np.array([0.0, 0.5, 1.0])
    sweep_a = shape_sweep(
        [small], SR, KEY, points, small_prog, seed=8, out_len=len(small)
    )
    sweep_b = shape_sweep(
        [small], SR, KEY, points, small_prog, seed=8, out_len=len(small)
    )
    sweep_c = shape_sweep(
        [small], SR, KEY, points, small_prog, seed=80, out_len=len(small)
    )
    assert np.array_equal(sweep_a, sweep_b)
    assert not np.array_equal(sweep_a, sweep_c)

    spectral = shape_cloud_spectral(
        small, SR, KEY, 1.0, small_prog, seed=9, out_len=len(small)
    )
    assert_output(spectral, len(small))


@pytest.mark.parametrize('s', [0.0, 0.5, 1.0])
def test_linked_stereo_does_not_cross_feed(s):
    left = sines([220.0, 277.18, 329.63], 2.0, [0.2, 0.2, 0.2])
    x = np.column_stack([left, np.zeros_like(left)])
    prog = ShapeProgram(start_s=0.0)
    out = shape_cloud(x, SR, KEY, s, prog, seed=10, out_len=len(x))
    assert_output(out, len(x))
    separation_db = 20.0 * np.log10(
        rms(out[:, 0]) / (rms(out[:, 1]) + 1e-30)
    )
    assert separation_db > 40.0


@pytest.mark.parametrize('s', [0.0, 0.5, 1.0])
def test_stationary_output_rms_tracks_input(shaped_chord, s):
    source, _, rendered = shaped_chord
    assert_output(rendered[s], len(source))
    level_db = 20.0 * np.log10(rms(rendered[s]) / rms(source))
    assert abs(level_db) < 1.5


def test_invalid_layer_shapes_raise_value_error():
    bad = np.zeros((1000, 3), dtype=np.float64)
    prog = ShapeProgram(start_s=0.0)
    with pytest.raises(ValueError):
        shape_cloud_time(bad, SR, 0.0, prog, seed=11, out_len=len(bad))
    with pytest.raises(ValueError):
        list(iter_subbands(bad, SR, 12.0))


@pytest.mark.parametrize('s', [0.0, 0.5, 1.0])
def test_silence_is_exactly_preserved(s):
    x = np.zeros((8192, 2), dtype=np.float64)
    out = shape_cloud(
        x,
        SR,
        KEY,
        s,
        ShapeProgram(start_s=0.0),
        seed=12,
        out_len=len(x),
    )
    assert_output(out, len(x))
    assert np.array_equal(out, np.zeros_like(out))


# --- Review fixes ---

def test_time_engine_keeps_a_flat_spectrum():
    # Independent band streams add in power; amplitude-complementary weights left a
    # +-1.5 dB ripple with period bw. sqrt weights keep the long-term spectrum flat.
    rng = np.random.default_rng(3)
    x = rng.standard_normal((6 * SR, 2)) * 0.1
    prog = ShapeProgram(start_s=0.5, speed=1.0, spray_s=0.1)
    edges = 300.0 * 2.0 ** (np.arange(0, 33) / 6.0)
    dev = []
    for seed in range(4):
        y = shape_cloud_time(x, SR, 0.25, prog, seed=seed, out_len=4 * SR)
        f = np.fft.rfftfreq(len(y), 1 / SR)
        py = np.abs(np.fft.rfft(y[:, 0])) ** 2 + np.abs(np.fft.rfft(y[:, 1])) ** 2
        px = np.abs(np.fft.rfft(x[:4 * SR, 0])) ** 2 + np.abs(np.fft.rfft(x[:4 * SR, 1])) ** 2
        ratio = [10 * np.log10(py[(f >= a) & (f < b)].sum() / px[(f >= a) & (f < b)].sum())
                 for a, b in zip(edges[:-1], edges[1:])]
        dev.append(np.asarray(ratio) - np.mean(ratio))
    assert np.std(np.mean(dev, axis=0)) < 0.6


def test_playhead_past_the_end_matches_the_tail_level():
    t = np.arange(6 * SR) / SR
    tone = 0.3 * np.sin(2 * np.pi * 440.0 * t)
    tone[5 * SR:] *= 10 ** (-60 / 20) * np.linspace(1.0, 0.0, SR)
    layer = np.column_stack([tone, tone])
    tail = np.sqrt(np.mean(layer[5 * SR:] ** 2))
    prog = ShapeProgram(start_s=7.0, speed=0.0, spray_s=0.1)
    for s in (0.0, 0.5, 1.0):
        y = shape_cloud(layer, SR, KEY, s, prog, seed=2, out_len=2 * SR)
        assert np.sqrt(np.mean(y ** 2)) < tail * 4.0, s


@pytest.mark.parametrize('s', [1.0])
def test_frozen_playhead_marks_the_content_centre(s):
    # A burst just before the frozen playhead: grains centred on the playhead must reach it,
    # grains that merely start at the playhead (the old behaviour at s=1) would miss it.
    x = np.zeros((6 * SR, 2))
    t = np.arange(int(0.12 * SR)) / SR
    burst = 0.5 * np.sin(2 * np.pi * 660.0 * t) * np.hanning(len(t))
    a = int(2.85 * SR)
    x[a:a + len(t), 0] = burst
    x[a:a + len(t), 1] = burst
    x[:, :] += 0.001 * np.random.default_rng(1).standard_normal(x.shape)
    prog = ShapeProgram(start_s=3.0, speed=0.0, spray_s=0.0, grain_jitter=0.0)
    y = shape_cloud(x, SR, KEY, s, prog, seed=4, out_len=3 * SR)
    f = np.fft.rfftfreq(len(y), 1 / SR)
    spec = np.abs(np.fft.rfft(y[:, 0])) ** 2
    near = spec[(f > 640) & (f < 680)].sum()
    assert near / spec.sum() > 0.5


def test_duplicate_sweep_points_are_ignored():
    source = np.column_stack([np.sin(2 * np.pi * 440.0 * np.arange(3 * SR) / SR)] * 2) * 0.2
    prog = ShapeProgram(start_s=0.0, speed=0.5)
    a = shape_sweep([source], SR, KEY, [0.0, 0.5, 0.5, 1.0], prog, seed=9, out_len=2 * SR)
    b = shape_sweep([source], SR, KEY, [0.0, 0.5, 1.0], prog, seed=9, out_len=2 * SR)
    assert np.array_equal(a, b)


def test_jittered_onsets_keep_the_rate():
    from gss.granular import _onsets
    rng = np.random.default_rng(0)
    on = _onsets(10 * SR, SR, 20.0, rng, 'jittered')
    assert 190 <= len(on) <= 210
    gaps = np.diff(on) / SR
    assert gaps.min() >= 0.8 / 20.0 - 1e-3 and gaps.max() <= 1.2 / 20.0 + 1e-3
