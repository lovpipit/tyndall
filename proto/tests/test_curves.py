"""Contract tests for per-layer playheads and curves (SPEC section 14)."""
from __future__ import annotations

import hashlib
from functools import lru_cache

import numpy as np
import pytest

from gss.curves import (
    Curve,
    PlayheadCurves,
    band_controls,
    curve_is_flat,
    curve_value,
    curves_are_flat,
    freq_to_x,
    gain_db,
    is_frozen,
    layer_program,
    offset_seconds,
    speed_multiplier,
    spray_multiplier,
)
from gss.measure import (
    READ_OFFSET_BANDS,
    ReadOffsetTrack,
    band_envelope,
    envelope_rate,
    envelope_xcorr,
    track_read_offsets,
)
from gss.scale import parse_key
from gss.shape import (
    ShapeProgram,
    _band_layout,
    _span_bounds,
    _sub_seed,
    _time_band_x,
    effective_band_values,
    shape_cloud,
    shape_cloud_spectral,
    shape_cloud_time,
    shape_render,
    shape_dims,
    shape_sweep,
)
from gss.tiles import TileParams, tile_cloud

SR = 44100
KEY = parse_key('A')


def digest(a) -> str:
    a = np.ascontiguousarray(a)
    return hashlib.sha256(f'{a.dtype}{a.shape}'.encode() + a.tobytes()).hexdigest()


def fp_mono() -> np.ndarray:
    n = int(2.0 * SR)
    t = np.arange(n) / SR
    rng = np.random.default_rng(21)
    x = 0.25 * np.sin(2 * np.pi * 220.0 * t) + 0.15 * np.sin(2 * np.pi * 660.5 * t)
    x += 0.1 * np.sin(2 * np.pi * 1760.0 * t) * (t > 0.7)
    return x + 0.02 * rng.standard_normal(n)


def fp_stereo() -> np.ndarray:
    n = int(2.0 * SR)
    t = np.arange(n) / SR
    rng = np.random.default_rng(22)
    left = 0.25 * np.sin(2 * np.pi * 220.0 * t) + 0.1 * np.sin(2 * np.pi * 1760.0 * t) * (t > 0.7)
    right = 0.2 * np.sin(2 * np.pi * 277.18 * t) + 0.12 * np.sin(2 * np.pi * 880.0 * t)
    left = left + 0.02 * rng.standard_normal(n)
    right = right + 0.02 * rng.standard_normal(n)
    return np.column_stack([left, right])


def fingerprints() -> dict[str, str]:
    """Hashes of tile_cloud and shape_* outputs on fixed synthetic inputs."""
    fp: dict[str, str] = {}
    mono, st = fp_mono(), fp_stereo()
    for tag, params, out_len in (
        ('default', TileParams(), None),
        ('mono', TileParams(stereo=False), None),
        ('moves', TileParams(degree_jitter=2, octave_prob=0.15), 60000),
        ('scan', TileParams(scan_start=0.1, scan_end=0.7, time_spread_s=0.05, tile_ms=400.0), 70000),
        ('random_pos', TileParams(time_spread_s=-1.0, band_semitones=12), None),
    ):
        fp[f'tile.mono.{tag}'] = digest(tile_cloud(mono, SR, KEY, params, 4, out_len))
    for tag, params, out_len in (
        ('linked', TileParams(), None),
        ('linked_scan', TileParams(n_fft=4096, hop=512, band_semitones=3, tile_ms=100.0,
                                   scan_start=0.2, scan_end=0.9, time_spread_s=0.1), 60000),
        ('linked_random', TileParams(phase='random', gate='weak', threshold_db=-15.0), None),
        ('mono_wide', TileParams(stereo_mode='mono_wide'), None),
    ):
        fp[f'tile.stereo.{tag}'] = digest(tile_cloud(st, SR, KEY, params, 9, out_len))

    prog = ShapeProgram(start_s=0.3, speed=0.8, spray_s=0.1)
    out_len = SR
    for s in (0.0, 0.5, 1.0):
        fp[f'shape_cloud.s{s}'] = digest(shape_cloud(st, SR, KEY, s, prog, 3, out_len))
    frozen = ShapeProgram(start_s=0.6, speed=0.0, spray_s=0.05)
    fp['shape_cloud.frozen.s0.2'] = digest(shape_cloud(st, SR, KEY, 0.2, frozen, 3, out_len))
    fp['shape_cloud.frozen.s0.9'] = digest(shape_cloud(st, SR, KEY, 0.9, frozen, 3, out_len))
    fp['shape_time.s0.3'] = digest(shape_cloud_time(st, SR, 0.3, prog, 5, out_len))
    fp['shape_spectral.s0.7'] = digest(shape_cloud_spectral(st, SR, KEY, 0.7, prog, 5, out_len))
    layers = [st, 0.5 * st[::-1].copy()]
    fp['shape_render.s0.5'] = digest(shape_render(layers, SR, KEY, 0.5, prog, 6, out_len))
    fp['shape_sweep'] = digest(
        shape_sweep(layers, SR, KEY, [0.0, 0.5, 1.0], prog, 7, out_len))
    return fp


EXPECTED: dict[str, str] = {
    'shape_cloud.frozen.s0.2': (
        '0aa46fdb17d0982332c54966c46b795bc04a44b6412f6708c07c91e6cb6b74b8'),
    'shape_cloud.frozen.s0.9': (
        'f0ff47166a6f5a97fefedfe30a5c3e69ee1de320011595f940499035f6608b27'),
    'shape_cloud.s0.0': (
        'a416e8b4ed3d3c1756fd8a9e9198b3e3d0036d1c783f47a9a201ecb137809b57'),
    'shape_cloud.s0.5': (
        'bf589757983e8f4666161bb5ec05effc807fe2e6149f5bd26ac8f6deda59240f'),
    'shape_cloud.s1.0': (
        'bace4f9743de8fd72d42b204419fbd23630a37edaee1e7c11a3259d1ef844c24'),
    'shape_render.s0.5': (
        '260b9dc10706546ec21a2549fd9c9ed0490f4c8a6dd24b90a038c298ec6d4f34'),
    'shape_spectral.s0.7': (
        '6a0fbced5d42087e70980f1f932fca242b7b00582c53d4691a3ea760c705486d'),
    'shape_sweep': (
        '53fbcceec5783d5c23d6b23572fa1e5cd8b87c82c0f25399ee39b2511fc714e6'),
    'shape_time.s0.3': (
        '25f8c4954ed4a8597753ab8d9eca47223388ca5797c6890e52f81b1d7c4b1768'),
    'tile.mono.default': (
        'cc5448f960e0d2422d61b4665def872481464e565897b601fc83f26017a36123'),
    'tile.mono.mono': (
        'f007291842ef1daffebf1d043bcba4d1b05095a92f2e9e0065f1a0cf1dad7cc4'),
    'tile.mono.moves': (
        '46d1615981849da51e333045e9f8ade2ede2e06aee59bf40c27e04b01e8444b6'),
    'tile.mono.random_pos': (
        'ceb73337bbd86fad65e0cf2e38db80eda2aa472c1bfe95694d92abef180ec17f'),
    'tile.mono.scan': (
        'cefe80927e66000a6aa666e367a3489ae36509598c22ecdbcf439687cbe11118'),
    'tile.stereo.linked': (
        'd890d9932bcdfd5da6d3bd3319e25970ba860f452338fec1760a7ef659317450'),
    'tile.stereo.linked_random': (
        '83c93533433501c8871748bb1ddb49ac3d447ec7179e0093f13ae685a13d7ccd'),
    'tile.stereo.linked_scan': (
        '941b2faf7e3ed3fba350f68100894285ffd29807b6541c867d4a00fd34dee17f'),
    'tile.stereo.mono_wide': (
        'f6d43ab93693b0b00d586608ccc8eb693ca7b3799b6863bec523a1b15fdd9aa3'),
}


def test_fingerprints_before_curves():
    actual = fingerprints()
    bad = [k for k, v in actual.items() if EXPECTED.get(k) != v]
    assert not bad, bad
    assert set(actual) == set(EXPECTED)


# --- SPEC 14.4 ---

def stereo(x: np.ndarray) -> np.ndarray:
    return np.column_stack([x, x])


def gated_tone(freq: float, duration_s: float = 12.0, amp: float = 0.3) -> np.ndarray:
    """Return a 1 s on / 1 s off tone with 10 ms raised-cosine edges."""
    n = round(duration_s * SR)
    t = np.arange(n, dtype=np.float64) / SR
    out = np.zeros(n, dtype=np.float64)
    fade_n = round(0.01 * SR)
    fade = 0.5 - 0.5 * np.cos(np.linspace(0.0, np.pi, fade_n))
    for start_s in np.arange(0.0, duration_s, 2.0):
        a = round(start_s * SR)
        b = min(n, round((start_s + 1.0) * SR))
        tone = amp * np.sin(2.0 * np.pi * freq * t[a:b])
        edge = min(fade_n, len(tone) // 2)
        tone[:edge] *= fade[:edge]
        tone[-edge:] *= fade[:edge][::-1]
        out[a:b] = tone
    return out


def band_db(
    y: np.ndarray, start_s: float, stop_s: float, lo: float, hi: float
) -> float:
    """Hann-windowed stereo band power, normalized for segment length."""
    signal = np.asarray(y, dtype=np.float64)
    if signal.ndim == 1:
        signal = signal[:, None]
    segment = signal[round(start_s * SR):round(stop_s * SR)]
    window = np.hanning(len(segment))
    spectrum = np.fft.rfft(segment * window[:, None], axis=0)
    freqs = np.fft.rfftfreq(len(segment), 1.0 / SR)
    power = np.sum(np.abs(spectrum[(freqs >= lo) & (freqs <= hi)]) ** 2)
    power /= len(segment) * np.sum(window * window)
    return float(10.0 * np.log10(power + 1e-300))


def rms(y: np.ndarray) -> float:
    return float(np.sqrt(np.mean(np.asarray(y, dtype=np.float64) ** 2)))


def band_centroid_s(y: np.ndarray, lo: float, hi: float) -> float:
    env = band_envelope(y, SR, lo, hi)
    rate = envelope_rate(SR)
    power = env * env
    return float(np.sum(np.arange(len(env)) / rate * power) / np.sum(power))


@lru_cache(maxsize=None)
def classic_offset_lag(s: float, tilt: float, seeds: tuple[int, ...]) -> float:
    source = stereo(gated_tone(220.0) + gated_tone(1760.0))
    prog = ShapeProgram(start_s=2.5, speed=1.0, spray_s=0.05)
    curves = PlayheadCurves(offset=Curve(tilt=tilt))
    mean_corr = None
    lags = None
    # Half a 2 s gate period avoids aliases; trimming keeps shifted windows fixed-span.
    for seed in seeds:
        out = shape_cloud(source, SR, KEY, s, prog, seed, 6 * SR, curves=curves)
        low = band_envelope(out, SR, 150.0, 320.0)
        high = band_envelope(out, SR, 1400.0, 2200.0)
        lags, corr = envelope_xcorr(
            low, high, envelope_rate(SR), max_lag_s=1.0, trim_s=1.0
        )
        mean_corr = corr.copy() if mean_corr is None else mean_corr + corr
    assert lags is not None and mean_corr is not None
    return float(lags[int(np.argmax(mean_corr))])


@lru_cache(maxsize=None)
def modern_offset_lag(s: float, tilt: float, seeds: tuple[int, ...]) -> float:
    layers = [stereo(gated_tone(220.0)), stereo(gated_tone(1760.0))]
    prog = ShapeProgram(start_s=2.5, speed=1.0, spray_s=0.05)
    curves = PlayheadCurves(offset=Curve(tilt=tilt))
    mean_corr = None
    lags = None
    for seed in seeds:
        out = shape_render(
            layers, SR, KEY, s, prog, seed, 6 * SR, layer_curves=curves
        )
        low = band_envelope(out, SR, 150.0, 320.0)
        high = band_envelope(out, SR, 1400.0, 2200.0)
        lags, corr = envelope_xcorr(
            low, high, envelope_rate(SR), max_lag_s=1.0, trim_s=1.0
        )
        mean_corr = corr.copy() if mean_corr is None else mean_corr + corr
    assert lags is not None and mean_corr is not None
    return float(lags[int(np.argmax(mean_corr))])


def fading_tone(freq: float, duration_s: float = 8.0) -> np.ndarray:
    """A tone loud for 1 s, then 40 dB down, with a 10 ms crossfade."""
    n = round(duration_s * SR)
    t = np.arange(n, dtype=np.float64) / SR
    gain = np.full(n, 0.01, dtype=np.float64)
    cross = round(0.01 * SR)
    gain[:SR] = 1.0
    gain[SR:SR + cross] = np.linspace(1.0, 0.01, cross)
    return 0.3 * gain * np.sin(2.0 * np.pi * freq * t)


def fading_pair(duration_s: float = 8.0) -> np.ndarray:
    """220 Hz and 1760 Hz fading tones, dual mono."""
    return stereo(fading_tone(220.0, duration_s) + fading_tone(1760.0, duration_s))


@lru_cache(maxsize=None)
def volume_render(s: float, mode: str) -> np.ndarray:
    t = np.arange(6 * SR, dtype=np.float64) / SR
    source = stereo(
        0.2 * np.sin(2.0 * np.pi * 50.0 * t)
        + 0.2 * np.sin(2.0 * np.pi * 14000.0 * t)
    )
    prog = ShapeProgram(start_s=1.0, speed=1.0, spray_s=0.05)
    if mode == 'flat':
        curves = PlayheadCurves()
    elif mode == 'tilt':
        curves = PlayheadCurves(volume=Curve(tilt=1.0))
    elif mode == 'constant':
        curves = PlayheadCurves(
            volume=Curve(points=((0.0, 0.5), (1.0, 0.5)))
        )
    else:
        raise AssertionError(mode)
    return shape_cloud(source, SR, KEY, s, prog, 31, 4 * SR, curves=curves)


def test_curve_value_contract():
    flat = Curve()
    assert curve_value(flat, 0.37) == 0
    assert np.all(curve_value(flat, np.array([-1.0, 0.5, 2.0])) == 0)

    linear = Curve(tilt=1.0)
    assert curve_value(linear, 0.0) == -1.0
    assert curve_value(linear, 1.0) == 1.0
    assert curve_value(linear, 0.5) == pytest.approx(0.0)
    assert curve_value(Curve(tilt=1.0, bend=0.5), 0.5) > 0.0
    assert curve_value(Curve(tilt=1.0, bend=-0.5), 0.5) < 0.0
    assert curve_value(Curve(tilt=-1.0), 0.25) == -curve_value(linear, 0.25)

    assert isinstance(curve_value(linear, 0.25), float)
    positions = np.arange(6, dtype=np.float64).reshape(2, 3) / 5.0
    values = curve_value(linear, positions)
    assert isinstance(values, np.ndarray) and values.shape == positions.shape
    extreme = curve_value(Curve(tilt=10.0, bend=-10.0), [-5.0, 0.5, 5.0])
    assert np.all((-1.0 <= extreme) & (extreme <= 1.0))

    points = Curve(points=((0.2, -0.5), (0.8, 0.5)))
    assert curve_value(points, 0.5) == pytest.approx(0.0)
    assert curve_value(points, 0.0) == -0.5
    assert curve_value(points, 1.0) == 0.5
    unsorted = Curve(tilt=1.0, bend=1.0, points=((0.8, 0.5), (0.2, -0.5)))
    np.testing.assert_allclose(
        curve_value(unsorted, np.array([0.0, 0.5, 1.0])),
        np.array([-0.5, 0.0, 0.5]),
        rtol=0.0,
        atol=1e-15,
    )


def test_curve_mappings_and_flatness():
    assert speed_multiplier(1.0) == 4.0
    assert speed_multiplier(-1.0) == 0.25
    assert speed_multiplier(0.0) == 1.0
    assert spray_multiplier(1.0) == 4.0
    assert spray_multiplier(-1.0) == 0.25
    assert spray_multiplier(0.0) == 1.0
    assert is_frozen(0.0) is False
    assert is_frozen(1e-9) is True
    assert is_frozen(-0.3) is False
    np.testing.assert_array_equal(
        is_frozen(np.array([-0.1, 0.0, 0.1])), [False, False, True]
    )
    assert gain_db(1.0) == 12.0
    assert offset_seconds(0.5) == 1.0
    assert offset_seconds(0.5, range_s=4.0) == 2.0
    for function in (speed_multiplier, spray_multiplier, gain_db, offset_seconds):
        result = function(np.array([-1.0, 0.0, 1.0]))
        assert isinstance(result, np.ndarray) and result.shape == (3,)

    assert freq_to_x(40.0) == 0.0
    assert freq_to_x(16000.0) == 1.0
    assert freq_to_x(800.0) == pytest.approx(0.5)
    assert freq_to_x(1.0) == 0.0
    assert freq_to_x(30000.0) == 1.0
    mapped = freq_to_x(np.geomspace(20.0, 32000.0, 100))
    assert isinstance(mapped, np.ndarray) and np.all(np.diff(mapped) >= 0.0)

    assert curve_is_flat(Curve())
    assert curve_is_flat(Curve(bend=0.8))
    assert curve_is_flat(Curve(points=((0.0, 0.0), (1.0, 0.0))))
    assert not curve_is_flat(Curve(tilt=0.1))
    assert curves_are_flat(None)
    assert curves_are_flat(PlayheadCurves())
    assert curves_are_flat(PlayheadCurves(offset=Curve(bend=0.5)))
    assert not curves_are_flat(PlayheadCurves(speed=Curve(tilt=0.1)))


def test_layer_program_contract():
    prog = ShapeProgram(
        start_s=3.0, speed=1.5, spray_s=0.2, overlap=3.0, grain_jitter=0.1
    )
    flat_cases = (
        PlayheadCurves(),
        None,
        PlayheadCurves(offset=Curve(bend=0.7), offset_range_s=3.0),
    )
    for curves in flat_cases:
        for x in (0.0, 0.37, 1.0):
            actual, gain = layer_program(prog, curves, x)
            assert actual == prog and actual is prog
            assert gain == 1.0

    offset = PlayheadCurves(offset=Curve(tilt=0.75))
    # Positive curve values are heard later, so the source playhead reads earlier.
    assert layer_program(prog, offset, 1.0)[0].start_s == prog.start_s - 1.5
    assert layer_program(prog, offset, 0.0)[0].start_s == prog.start_s + 1.5
    assert band_controls(offset, 1.0)[0] == -1.5
    speed = PlayheadCurves(speed=Curve(tilt=0.5))
    assert layer_program(prog, speed, 1.0)[0].speed == 2.0 * prog.speed
    assert layer_program(prog, speed, 0.0)[0].speed == 0.5 * prog.speed
    freeze = PlayheadCurves(freeze=Curve(tilt=-1.0))
    assert layer_program(prog, freeze, 0.0)[0].speed == 0.0
    assert layer_program(prog, freeze, 1.0)[0].speed == prog.speed
    spray = PlayheadCurves(spray=Curve(tilt=1.0))
    assert layer_program(prog, spray, 1.0)[0].spray_s == 4.0 * prog.spray_s
    assert layer_program(prog, spray, 0.0)[0].spray_s == 0.25 * prog.spray_s
    volume = PlayheadCurves(volume=Curve(tilt=1.0))
    assert layer_program(prog, volume, 1.0)[1] == pytest.approx(10.0 ** (12.0 / 20.0))
    assert layer_program(prog, volume, 0.0)[1] == pytest.approx(10.0 ** (-12.0 / 20.0))
    changed, _ = layer_program(prog, offset, 0.0)
    assert changed.overlap == prog.overlap
    assert changed.grain_jitter == prog.grain_jitter
    assert band_controls(PlayheadCurves(), 0.4) == (0.0, 1.0, 1.0, 1.0)


def test_flat_curves_are_bit_identical():
    source = fp_stereo()
    prog = ShapeProgram(start_s=0.3, speed=0.8, spray_s=0.1)
    out_len = SR
    flat_cases = (
        None,
        PlayheadCurves(),
        PlayheadCurves(offset=Curve(bend=0.7), offset_range_s=3.0),
    )
    for s in (0.0, 0.5, 1.0):
        plain = shape_cloud(source, SR, KEY, s, prog, 3, out_len)
        assert digest(plain) == EXPECTED[f'shape_cloud.s{s}']
        for curves in flat_cases:
            curved = shape_cloud(source, SR, KEY, s, prog, 3, out_len, curves=curves)
            assert np.array_equal(curved, plain)

    plain_time = shape_cloud_time(source, SR, 0.3, prog, 5, out_len)
    flat_time = shape_cloud_time(
        source, SR, 0.3, prog, 5, out_len, curves=PlayheadCurves()
    )
    assert np.array_equal(flat_time, plain_time)
    plain_spectral = shape_cloud_spectral(source, SR, KEY, 0.7, prog, 5, out_len)
    flat_spectral = shape_cloud_spectral(
        source, SR, KEY, 0.7, prog, 5, out_len, curves=PlayheadCurves()
    )
    assert np.array_equal(flat_spectral, plain_spectral)

    layers = [source, 0.5 * source[::-1].copy()]
    plain_render = shape_render(layers, SR, KEY, 0.5, prog, 6, out_len)
    flat_render = shape_render(
        layers,
        SR,
        KEY,
        0.5,
        prog,
        6,
        out_len,
        curves=PlayheadCurves(),
        layer_curves=PlayheadCurves(),
    )
    assert np.array_equal(flat_render, plain_render)
    plain_sweep = shape_sweep(
        layers, SR, KEY, [0.0, 0.5, 1.0], prog, 7, out_len
    )
    flat_sweep = shape_sweep(
        layers,
        SR,
        KEY,
        [0.0, 0.5, 1.0],
        prog,
        7,
        out_len,
        curves=PlayheadCurves(),
        layer_curves=PlayheadCurves(),
    )
    assert np.array_equal(flat_sweep, plain_sweep)


def test_tile_cloud_band_program_hook():
    linked = fp_stereo()
    identity = lambda hz: (0.0, 1.0, 1.0, 1.0)
    assert np.array_equal(
        tile_cloud(linked, SR, KEY, TileParams(), 9),
        tile_cloud(linked, SR, KEY, TileParams(), 9, band_program=identity),
    )
    mono = fp_mono()
    mono_params = TileParams(
        scan_start=0.1, scan_end=0.7, time_spread_s=0.05, tile_ms=400.0
    )
    assert np.array_equal(
        tile_cloud(mono, SR, KEY, mono_params, 4),
        tile_cloud(mono, SR, KEY, mono_params, 4, band_program=identity),
    )

    assert digest(
        tile_cloud(linked, SR, KEY, TileParams(), 9, None, band_program=None)
    ) == EXPECTED['tile.stereo.linked']

    spread = TileParams(time_spread_s=0.3, stereo=False)
    no_spread = TileParams(time_spread_s=0.0, stereo=False)
    assert np.array_equal(
        tile_cloud(
            mono,
            SR,
            KEY,
            spread,
            8,
            band_program=lambda hz: (0.0, 1.0, 0.0, 1.0),
        ),
        tile_cloud(mono, SR, KEY, no_spread, 8),
    )


def test_tile_cloud_position_gain_and_freeze():
    n = 3 * SR
    burst = np.zeros(n, dtype=np.float64)
    length = round(0.05 * SR)
    t_burst = np.arange(length, dtype=np.float64) / SR
    burst[SR:SR + length] = np.sin(2.0 * np.pi * 1000.0 * t_burst) * np.hanning(length)
    params = TileParams(time_spread_s=0.0, tile_jitter=0.0, stereo=False)
    shifted = tile_cloud(
        burst,
        SR,
        KEY,
        params,
        10,
        band_program=lambda hz: (0.5, 1.0, 1.0, 1.0),
    )
    advance = band_centroid_s(burst, 800.0, 1200.0) - band_centroid_s(
        shifted, 800.0, 1200.0
    )
    print(f'tile +0.5 s offset advance: {advance:.6f} s')
    assert advance == pytest.approx(0.5, abs=0.1)

    time = np.arange(n, dtype=np.float64) / SR
    tone = 0.3 * np.sin(2.0 * np.pi * 440.0 * time)
    normal = tile_cloud(tone, SR, KEY, params, 11)
    half = tile_cloud(
        tone,
        SR,
        KEY,
        params,
        11,
        band_program=lambda hz: (0.0, 1.0, 1.0, 0.5),
    )
    gain_drop = band_db(half, 0.5, 2.5, 400.0, 480.0) - band_db(
        normal, 0.5, 2.5, 400.0, 480.0
    )
    print(f'tile gain 0.5 level change: {gain_drop:.6f} dB')
    assert gain_drop == pytest.approx(-6.0206, abs=0.3)

    switched = np.where(
        time < 1.5,
        0.3 * np.sin(2.0 * np.pi * 440.0 * time),
        0.3 * np.sin(2.0 * np.pi * 880.0 * time),
    )
    scan = TileParams(
        scan_start=0.1,
        scan_end=1.0,
        time_spread_s=0.0,
        tile_jitter=0.0,
        stereo=False,
    )
    frozen = tile_cloud(
        switched,
        SR,
        KEY,
        scan,
        12,
        band_program=lambda hz: (0.0, 0.0, 1.0, 1.0),
    )
    moving = tile_cloud(switched, SR, KEY, scan, 12)
    frozen_440 = band_db(frozen, 2.0, 3.0, 400.0, 480.0)
    frozen_880 = band_db(frozen, 2.0, 3.0, 820.0, 940.0)
    moving_440 = band_db(moving, 2.0, 3.0, 400.0, 480.0)
    moving_880 = band_db(moving, 2.0, 3.0, 820.0, 940.0)
    print(
        f'tile freeze late 440/880: {frozen_440:.3f}/{frozen_880:.3f} dB; '
        f'moving: {moving_440:.3f}/{moving_880:.3f} dB'
    )
    assert frozen_880 <= frozen_440 - 30.0
    assert moving_880 > moving_440


def test_tile_cloud_band_program_validation():
    x = np.zeros(4096, dtype=np.float64)
    params = TileParams(n_fft=1024, hop=128, stereo=False)
    bad_programs = (
        lambda hz: (0.0, 1.0, 1.0, -0.1),
        lambda hz: (0.0, -0.1, 1.0, 1.0),
        lambda hz: (0.0, 1.0, 1.0),
        lambda hz: (0.0, 1.0, np.nan, 1.0),
    )
    for program in bad_programs:
        with pytest.raises(ValueError):
            tile_cloud(x, SR, KEY, params, 1, band_program=program)


def test_classic_position_offset_lag():
    seeds = (0, 1, 2)
    measured = {
        's1': classic_offset_lag(1.0, 0.575, seeds),
        's03': classic_offset_lag(0.3, 0.575, seeds),
        's0': classic_offset_lag(0.0, 0.575, seeds),
        'flat': classic_offset_lag(1.0, 0.0, seeds),
        'mirror': classic_offset_lag(0.3, -0.575, (0,)),
    }
    print(
        'classic offset lags: '
        + ', '.join(f'{name}={lag:.6f} s' for name, lag in measured.items())
    )
    assert 0.55 <= measured['s1'] <= 1.05
    assert 0.55 <= measured['s03'] <= 1.05
    assert abs(measured['s0']) < 0.15
    assert abs(measured['flat']) < 0.15
    assert measured['mirror'] < 0.0


def test_classic_freeze_keeps_low_band_loud():
    source = fading_pair()
    prog = ShapeProgram(start_s=0.5, speed=1.0, spray_s=0.05)
    curves = PlayheadCurves(freeze=Curve(tilt=-1.0, bend=0.0))
    source_low = band_db(source, 0.1, 0.9, 190.0, 250.0)
    source_high = band_db(source, 0.1, 0.9, 1500.0, 2100.0)
    for s in (1.0, 0.3):
        out = shape_cloud(source, SR, KEY, s, prog, 19, 5 * SR, curves=curves)
        low = band_db(out, 2.5, 4.5, 190.0, 250.0)
        high = band_db(out, 2.5, 4.5, 1500.0, 2100.0)
        print(
            f'classic freeze s={s}: low {low:.3f} dB (source {source_low:.3f}); '
            f'high {high:.3f} dB (source {source_high:.3f})'
        )
        assert abs(low - source_low) <= 4.0
        assert high <= source_high - 25.0
    control = shape_cloud(
        source, SR, KEY, 1.0, prog, 19, 5 * SR, curves=PlayheadCurves()
    )
    control_low = band_db(control, 2.5, 4.5, 190.0, 250.0)
    print(f'classic flat late low: {control_low:.3f} dB')
    assert control_low <= source_low - 25.0


def test_modern_layer_offset_volume_and_freeze():
    seeds = (0, 1, 2)
    lag_s0 = modern_offset_lag(0.0, 0.2, seeds)
    lag_s1 = modern_offset_lag(1.0, 0.2, seeds)
    lag_flat = modern_offset_lag(1.0, 0.0, seeds)
    print(
        f'modern layer lags: s0={lag_s0:.6f} s, s1={lag_s1:.6f} s, '
        f'flat={lag_flat:.6f} s'
    )
    assert 0.55 <= lag_s0 <= 1.05
    assert 0.55 <= lag_s1 <= 1.05
    assert abs(lag_flat) < 0.15

    layers = [fp_stereo(), 0.5 * fp_stereo()[::-1].copy()]
    prog = ShapeProgram(start_s=0.3, speed=0.8, spray_s=0.1)
    flat = shape_render(layers, SR, KEY, 0.5, prog, 22, SR)
    plus_six = shape_render(
        layers,
        SR,
        KEY,
        0.5,
        prog,
        22,
        SR,
        layer_curves=PlayheadCurves(
            volume=Curve(points=((0.0, 0.5), (1.0, 0.5)))
        ),
    )
    np.testing.assert_allclose(
        plus_six, flat * 10.0 ** (6.0 / 20.0), rtol=1e-9, atol=1e-12
    )

    # Layer curve points freeze layer 0 (x=0, y=+1) and leave layer 1 (x=1, y=-1) moving.
    layers = [stereo(fading_tone(220.0)), stereo(fading_tone(1760.0))]
    frozen = shape_render(
        layers,
        SR,
        KEY,
        0.3,
        ShapeProgram(start_s=0.5, speed=1.0, spray_s=0.05),
        23,
        5 * SR,
        layer_curves=PlayheadCurves(freeze=Curve(points=((0.0, 1.0), (1.0, -1.0)))),
    )
    source_low = band_db(layers[0], 0.1, 0.9, 190.0, 250.0)
    source_high = band_db(layers[1], 0.1, 0.9, 1500.0, 2100.0)
    frozen_low = band_db(frozen, 2.5, 4.5, 190.0, 250.0)
    frozen_high = band_db(frozen, 2.5, 4.5, 1500.0, 2100.0)
    print(
        f'modern frozen layer 0 late low: {frozen_low:.3f} dB (source {source_low:.3f}); '
        f'moving layer 1 late high: {frozen_high:.3f} dB (source {source_high:.3f})'
    )
    assert abs(frozen_low - source_low) <= 4.0
    assert frozen_high <= source_high - 25.0


def test_volume_curve_effect_and_constant_gain():
    expected_effects = {1.0: 24.0, 0.5: 24.0, 0.3: 21.0}
    for s in (1.0, 0.5, 0.3, 0.0):
        flat = volume_render(s, 'flat')
        curved = volume_render(s, 'tilt')
        flat_low = band_db(flat, 0.5, 3.5, 45.0, 56.0)
        flat_high = band_db(flat, 0.5, 3.5, 13000.0, 15000.0)
        curved_low = band_db(curved, 0.5, 3.5, 45.0, 56.0)
        curved_high = band_db(curved, 0.5, 3.5, 13000.0, 15000.0)
        flat_difference = flat_high - flat_low
        curved_difference = curved_high - curved_low
        effect = curved_difference - flat_difference
        print(
            f'volume s={s}: flat high-low {flat_difference:.3f} dB; '
            f'curved {curved_difference:.3f} dB; effect {effect:.3f} dB'
        )
        if s == 0.0:
            assert abs(effect) < 2.0
        else:
            # At s=0.3, 28-semitone bands sample their centroids, reducing the
            # 50 Hz/14 kHz tilt effect from the narrow-band 24 dB limit.
            assert effect == pytest.approx(expected_effects[s], abs=4.0)

    for s in (1.0, 0.5, 0.3):
        level_change = 20.0 * np.log10(
            rms(volume_render(s, 'constant')) / rms(volume_render(s, 'flat'))
        )
        print(f'constant +6 dB volume s={s}: {level_change:.3f} dB')
        assert level_change == pytest.approx(6.0, abs=0.5)


def test_span_bounds_for_degenerate_and_moving_playheads():
    n = 4 * SR
    frozen = ShapeProgram(start_s=0.3, speed=0.0, spray_s=0.0)
    lo, hi = _span_bounds(n, SR, frozen, SR // 2)
    centre = 0.3 * SR
    assert hi - lo == 4096
    assert lo <= centre <= hi
    assert (lo, hi) != (0, n)

    before = ShapeProgram(start_s=-2.0, speed=0.0, spray_s=0.1)
    assert _span_bounds(n, SR, before, SR // 2) == (0, SR)

    moving = ShapeProgram(start_s=0.3, speed=1.0, spray_s=0.05)
    expected = (
        int(np.floor((0.3 - 0.05) * SR)),
        int(np.ceil((1.3 + 0.05) * SR)),
    )
    assert _span_bounds(n, SR, moving, SR) == expected


def test_degenerate_playheads_match_the_local_quiet_span():
    rng = np.random.default_rng(9)
    source = rng.standard_normal((4 * SR, 2))
    source[:SR] *= 0.003
    source[SR:] *= 0.3
    quiet = rms(source[:SR])
    all_frozen = PlayheadCurves(
        freeze=Curve(points=((0.0, 1.0), (1.0, 1.0)))
    )
    low_frozen = PlayheadCurves(freeze=Curve(tilt=-1.0))
    cases = (
        ('flat_frozen', ShapeProgram(start_s=0.3, speed=0.0, spray_s=0.0), None),
        ('curve_all_frozen', ShapeProgram(start_s=0.3, speed=1.0, spray_s=0.0), all_frozen),
        ('curve_low_frozen', ShapeProgram(start_s=0.3, speed=1.0, spray_s=0.0), low_frozen),
        ('before_source', ShapeProgram(start_s=-2.0, speed=0.0, spray_s=0.0), None),
    )
    for name, prog, curves in cases:
        for s in (0.0, 0.3, 1.0):
            out = shape_cloud(source, SR, KEY, s, prog, 3, SR // 2, curves=curves)
            change_db = 20.0 * np.log10(rms(out) / quiet)
            print(f'degenerate span {name} s={s}: {change_db:.3f} dB')
            assert abs(change_db) < 6.0


def test_full_band_uses_the_curve_midpoint():
    bw = shape_dims(0.0)[1]
    np.testing.assert_array_equal(_time_band_x(SR, bw), np.array([0.5]))
    controls = band_controls(
        PlayheadCurves(freeze=Curve(tilt=0.3)), 0.5
    )
    assert controls[1] == 1.0


def test_full_band_positive_freeze_tilt_does_not_freeze():
    source = fading_pair()
    prog = ShapeProgram(start_s=0.5, speed=1.0, spray_s=0.05)
    curves = PlayheadCurves(freeze=Curve(tilt=0.3))
    out = shape_cloud(source, SR, KEY, 0.0, prog, 19, 5 * SR, curves=curves)
    source_low = band_db(source, 0.1, 0.9, 190.0, 250.0)
    late_low = band_db(out, 2.5, 4.5, 190.0, 250.0)
    print(
        f'full-band positive freeze tilt late/source low: '
        f'{late_low:.3f}/{source_low:.3f} dB'
    )
    assert late_low <= source_low - 25.0


def test_effective_band_values_use_log_frequency_centroids():
    bw = shape_dims(0.02)[1]
    centres = _band_layout(SR, bw, 40.0, 4096)[0]
    assert centres[0] == 40.0
    assert centres[1] == pytest.approx(21700.0, abs=100.0)
    old_x = np.asarray(freq_to_x(centres[:2]))
    np.testing.assert_array_equal(old_x, np.array([0.0, 1.0]))
    xs = _time_band_x(SR, bw)
    assert np.all((xs[:2] > 0.3) & (xs[:2] < 0.95))

    freqs = np.array([100.0, 1000.0, 5000.0])
    narrow = effective_band_values(lambda x: x, 1.0, SR, KEY, freqs)
    assert isinstance(narrow, np.ndarray)
    assert narrow.shape == freqs.shape
    np.testing.assert_allclose(narrow, freq_to_x(freqs), atol=0.03, rtol=0.0)
    full = effective_band_values(lambda x: x, 0.0, SR, KEY, freqs)
    np.testing.assert_array_equal(full, np.full(freqs.shape, 0.5))


def test_wide_band_offset_has_bounded_arrival_spread():
    source = np.zeros(10 * SR, dtype=np.float64)
    length = round(0.05 * SR)
    burst_t = np.arange(length, dtype=np.float64) / SR
    start = round(5.0 * SR)
    source[start:start + length] = (
        0.5 * np.sin(2.0 * np.pi * 1000.0 * burst_t) * np.hanning(length)
    )
    source = stereo(source)
    prog = ShapeProgram(start_s=3.0, speed=1.0, spray_s=0.01)
    curves = PlayheadCurves(offset=Curve(tilt=0.575))
    rate = envelope_rate(SR)

    def pooled_arrival(s: float) -> tuple[np.ndarray, np.ndarray]:
        pooled = None
        for seed in range(4):
            out = shape_cloud(source, SR, KEY, s, prog, seed, 6 * SR, curves=curves)
            power = band_envelope(out, SR, 800.0, 1250.0) ** 2
            pooled = power if pooled is None else pooled + power
        assert pooled is not None and pooled.sum() > 0.0
        pooled /= pooled.sum()
        return np.arange(len(pooled), dtype=np.float64) / rate, pooled

    arrivals = {s: pooled_arrival(s) for s in (1.0, 0.1, 0.02)}
    ref_t, ref_power = arrivals[1.0]
    reference = float(np.sum(ref_t * ref_power))
    print(f'wide-band offset reference arrival: {reference:.6f} s')
    # A 1 kHz burst is shared roughly equally by the two bands straddling it, so
    # per-band playheads cannot make a perfectly single arrival; bound the split.
    for s in (0.02, 0.1):
        times, power = arrivals[s]
        delta = times - reference
        within = float(np.sum(power[np.abs(delta) <= 0.9]))
        spread = float(np.sqrt(np.sum(power * delta * delta)))
        print(
            f'wide-band offset s={s}: within 0.9 s={within:.6f}, '
            f'rms spread={spread:.6f} s'
        )
        assert within >= 0.95
        assert spread < 0.75


def test_wide_band_volume_tilt_level_is_continuous():
    rng = np.random.default_rng(5)
    noise = rng.standard_normal(8 * SR)
    spectrum = np.fft.rfft(noise)
    frequencies = np.fft.rfftfreq(len(noise), 1.0 / SR)
    spectrum[0] = 0.0
    spectrum[1:] /= np.sqrt(frequencies[1:])
    pink = np.fft.irfft(spectrum, n=len(noise))
    pink *= 0.1 / np.std(pink)
    source = stereo(pink)
    prog = ShapeProgram(start_s=1.0, speed=1.0, spray_s=0.05)

    def change(s: float) -> float:
        flat = shape_cloud(
            source, SR, KEY, s, prog, 3, 4 * SR, curves=PlayheadCurves()
        )
        tilted = shape_cloud(
            source,
            SR,
            KEY,
            s,
            prog,
            3,
            4 * SR,
            curves=PlayheadCurves(volume=Curve(tilt=1.0)),
        )
        return float(20.0 * np.log10(rms(tilted) / rms(flat)))

    changes = {s: change(s) for s in (0.02, 0.12)}
    print(
        'wide-band volume level changes: '
        + ', '.join(f's={s}: {value:.3f} dB' for s, value in changes.items())
    )
    assert abs(changes[0.02] - changes[0.12]) <= 3.0


def _arrival_errors(out: np.ndarray, arrivals_s: tuple[float, ...]) -> np.ndarray:
    envelope = band_envelope(out, SR, 800.0, 1250.0)
    times = np.arange(len(envelope), dtype=np.float64) / envelope_rate(SR)
    power = envelope * envelope
    measured = []
    for expected in arrivals_s:
        selected = np.abs(times - expected) <= 0.6
        measured.append(float(np.sum(times[selected] * power[selected]) / np.sum(power[selected])))
    return np.asarray(measured) - np.asarray(arrivals_s)


def test_band_speed_arrival_matches_content_centre():
    arrivals = (1.5, 3.5, 5.5)
    start_s = 2.0
    main_speed = 0.7
    length = round(0.05 * SR)
    burst_t = np.arange(length, dtype=np.float64) / SR
    burst = 0.4 * np.sin(2.0 * np.pi * 1000.0 * burst_t) * np.hanning(length)
    prog = ShapeProgram(start_s=start_s, speed=main_speed, spray_s=0.0)

    def burst_source(speed: float) -> np.ndarray:
        signal = np.zeros(30 * SR, dtype=np.float64)
        for arrival in arrivals:
            index = round((start_s + speed * arrival) * SR)
            signal[index:index + length] += burst
        return stereo(signal)

    for ratio in (2.0, 0.5):
        curves = PlayheadCurves(
            speed=Curve(
                points=((0.0, np.log2(ratio) / 2.0), (1.0, np.log2(ratio) / 2.0))
            )
        )
        source = burst_source(main_speed * ratio)
        for s in (0.38, 0.8, 1.0):
            out = shape_cloud(source, SR, KEY, s, prog, 3, 7 * SR, curves=curves)
            errors = _arrival_errors(out, arrivals)
            mean_error = float(np.mean(np.abs(errors)))
            max_error = float(np.max(np.abs(errors)))
            print(
                f'band speed r={ratio} s={s}: errors={errors.tolist()}, '
                f'mean={mean_error:.6f} s, max={max_error:.6f} s'
            )
            assert mean_error <= 0.1
            assert max_error <= 0.15

    control_source = burst_source(main_speed)
    for s in (0.8, 1.0):
        out = shape_cloud(control_source, SR, KEY, s, prog, 3, 7 * SR)
        errors = _arrival_errors(out, arrivals)
        mean_error = float(np.mean(np.abs(errors)))
        max_error = float(np.max(np.abs(errors)))
        print(
            f'band speed flat s={s}: errors={errors.tolist()}, '
            f'mean={mean_error:.6f} s, max={max_error:.6f} s'
        )
        assert mean_error <= 0.1
        assert max_error <= 0.15


def test_spray_curve_scatters_high_band_more_than_low():
    source = np.zeros(12 * SR, dtype=np.float64)
    length = round(0.1 * SR)
    burst_t = np.arange(length, dtype=np.float64) / SR
    burst = sum(
        0.3 * np.sin(2.0 * np.pi * freq * burst_t)
        for freq in (220.0, 1760.0)
    ) * np.hanning(length)
    start = round(6.0 * SR)
    source[start:start + length] = burst
    source = stereo(source)
    prog = ShapeProgram(start_s=5.0, speed=1.0, spray_s=0.15)
    curves = PlayheadCurves(
        spray=Curve(points=((0.0, -1.0), (0.45, -1.0), (0.55, 1.0), (1.0, 1.0)))
    )

    engines = (
        ('time', lambda seed: shape_cloud_time(
            source, SR, 0.3, prog, seed, 4 * SR, curves=curves
        )),
        ('spectral', lambda seed: shape_cloud_spectral(
            source, SR, KEY, 0.8, prog, seed, 4 * SR, curves=curves
        )),
    )
    rate = envelope_rate(SR)
    for name, render in engines:
        low_power = None
        high_power = None
        for seed in range(5):
            out = render(seed)
            low = band_envelope(out, SR, 150.0, 320.0) ** 2
            high = band_envelope(out, SR, 1400.0, 2200.0) ** 2
            low_power = low if low_power is None else low_power + low
            high_power = high if high_power is None else high_power + high
        assert low_power is not None and high_power is not None
        times = np.arange(len(low_power), dtype=np.float64) / rate

        def scatter(power: np.ndarray) -> float:
            normalized = power / power.sum()
            centre = float(np.sum(times * normalized))
            return float(np.sqrt(np.sum(normalized * (times - centre) ** 2)))

        low_scatter = scatter(low_power)
        high_scatter = scatter(high_power)
        print(
            f'spray scatter {name}: low={low_scatter:.6f} s, '
            f'high={high_scatter:.6f} s'
        )
        assert high_scatter > 4.0 * low_scatter
        assert low_scatter < 0.08
        assert high_scatter > 0.2


def test_t0_s_and_curve_sweeps():
    n = 14 * SR
    rng = np.random.default_rng(41)
    source = 0.001 * rng.standard_normal(n)
    length = round(0.3 * SR)
    start = round((12.15 - 0.15) * SR)
    t = np.arange(length, dtype=np.float64) / SR
    source[start:start + length] += (
        0.3 * np.sin(2.0 * np.pi * 1760.0 * t) * np.hanning(length)
    )
    source = stereo(source)
    curves = PlayheadCurves(
        speed=Curve(points=((0.0, 0.5), (1.0, 0.5)))
    )
    prog = ShapeProgram(start_s=0.5, speed=1.0, spray_s=0.0)
    time_out = shape_cloud_time(
        source, SR, 0.0, prog, 42, 4 * SR, curves=curves, t0_s=3.0
    )
    spectral_out = shape_cloud_spectral(
        source, SR, KEY, 1.0, prog, 42, 4 * SR, curves=curves, t0_s=3.0
    )
    for name, out in (('time', time_out), ('spectral', spectral_out)):
        centroid = band_centroid_s(out, 1500.0, 2100.0)
        print(f't0_s {name} burst centroid: {centroid:.6f} s')
        assert centroid == pytest.approx(2.825, abs=0.5)

    short = source[:6 * SR]
    out_len = 2 * SR
    point = shape_sweep(
        [short], SR, KEY, [0.3], prog, 43, out_len, curves=curves
    )
    plain = shape_render(
        [short], SR, KEY, 0.3, prog, _sub_seed(43, 10_000), out_len,
        curves=curves,
    )
    assert np.array_equal(point, plain)
    layer_curves = PlayheadCurves(offset=Curve(tilt=0.1))
    point_layer = shape_sweep(
        [short, 0.5 * short],
        SR,
        KEY,
        [0.3],
        prog,
        44,
        out_len,
        curves=curves,
        layer_curves=layer_curves,
    )
    plain_layer = shape_render(
        [short, 0.5 * short],
        SR,
        KEY,
        0.3,
        prog,
        _sub_seed(44, 10_000),
        out_len,
        curves=curves,
        layer_curves=layer_curves,
    )
    assert np.array_equal(point_layer, plain_layer)

    fading = fading_pair(6.0)
    freeze = PlayheadCurves(freeze=Curve(tilt=-1.0))
    sweep = shape_sweep(
        [fading],
        SR,
        KEY,
        [0.0, 0.5, 1.0],
        ShapeProgram(start_s=0.5, speed=1.0, spray_s=0.05),
        45,
        4 * SR,
        curves=freeze,
    )
    assert sweep.shape == (4 * SR, 2)
    assert np.all(np.isfinite(sweep))
    loud = band_db(fading, 0.1, 0.9, 190.0, 250.0)
    late = band_db(sweep, 3.0, 4.0, 190.0, 250.0)
    print(f'frozen-low sweep late/source low: {late:.3f}/{loud:.3f} dB')
    assert abs(late - loud) <= 4.0


def test_envelope_helpers():
    rate = 200.0
    t = np.arange(round(8.0 * rate)) / rate
    a = (
        np.exp(-0.5 * ((t - 2.0) / 0.12) ** 2)
        + 0.7 * np.exp(-0.5 * ((t - 4.7) / 0.2) ** 2)
    )
    shift = round(0.8 * rate)
    delayed = np.r_[np.zeros(shift), a[:-shift]]
    leading = np.r_[a[shift:], np.zeros(shift)]
    lags, delayed_corr = envelope_xcorr(a, delayed, rate, 1.0, trim_s=1.0)
    _, leading_corr = envelope_xcorr(a, leading, rate, 1.0, trim_s=1.0)
    delayed_lag = float(lags[np.argmax(delayed_corr)])
    leading_lag = float(lags[np.argmax(leading_corr)])
    print(
        f'envelope_xcorr known lags: delayed {delayed_lag:.6f} s; '
        f'leading {leading_lag:.6f} s'
    )
    assert delayed_lag == pytest.approx(0.8, abs=1.0 / rate)
    assert leading_lag == pytest.approx(-0.8, abs=1.0 / rate)
    with pytest.raises(ValueError):
        envelope_xcorr(a, delayed[:-1], rate, 1.0)

    tone = np.zeros(3 * SR, dtype=np.float64)
    segment_t = np.arange(SR // 2, dtype=np.float64) / SR
    tone[SR:SR + len(segment_t)] = (
        np.sin(2.0 * np.pi * 1000.0 * segment_t) * np.hanning(len(segment_t))
    )
    in_band = band_envelope(tone, SR, 900.0, 1100.0)
    out_band = band_envelope(tone, SR, 2000.0, 2500.0)
    peak_s = float(np.argmax(in_band) / envelope_rate(SR))
    print(
        f'band envelope 1 kHz peak: {peak_s:.6f} s; '
        f'wrong/right max ratio: {np.max(out_band) / np.max(in_band):.3e}'
    )
    assert 1.1 <= peak_s <= 1.4
    assert np.max(out_band) <= 0.01 * np.max(in_band)


def train(freq: float, onsets: np.ndarray, durations: np.ndarray):
    """Return a non-periodic Hann-windowed tone train sampled at arbitrary times."""
    starts = np.asarray(onsets, dtype=np.float64)
    lengths = np.asarray(durations, dtype=np.float64)

    def evaluate(tau: np.ndarray) -> np.ndarray:
        times = np.asarray(tau, dtype=np.float64)
        flat = times.reshape(-1)
        result = np.zeros(flat.shape, dtype=np.float64)
        ordered = len(flat) < 2 or bool(np.all(np.diff(flat) >= 0.0))
        for onset, duration in zip(starts, lengths):
            if ordered:
                first = int(np.searchsorted(flat, onset, side='left'))
                stop = int(np.searchsorted(flat, onset + duration, side='left'))
                indices = slice(first, stop)
                age = flat[indices] - onset
            else:
                indices = (flat >= onset) & (flat < onset + duration)
                age = flat[indices] - onset
            phase = age / duration
            result[indices] += (
                np.sin(2.0 * np.pi * freq * age) * np.sin(np.pi * phase) ** 2
            )
        return result.reshape(times.shape)

    return evaluate


@lru_cache(maxsize=1)
def _read_offset_scene():
    trains = []
    for freq, seed in zip((160.0, 1000.0, 4000.0), (101, 202, 303)):
        rng = np.random.default_rng(seed)
        onsets = []
        onset = 0.2
        while onset < 29.7:
            onsets.append(onset)
            onset += float(rng.uniform(0.45, 0.95))
        durations = rng.uniform(0.06, 0.12, len(onsets))
        trains.append(train(freq, np.asarray(onsets), durations))

    source_times = np.arange(30 * SR, dtype=np.float64) / SR
    source = sum(component(source_times) for component in trains)
    source += 0.001 * np.random.default_rng(404).standard_normal(len(source))
    source_envs = tuple(
        band_envelope(source, SR, lo, hi) for lo, hi in READ_OFFSET_BANDS
    )
    return tuple(trains), source_envs


def _synth_read_offset_output(
    trains, start_s: float, speed: float, offsets: tuple[float, float, float]
) -> tuple[np.ndarray, ...]:
    times = np.arange(12 * SR, dtype=np.float64) / SR
    output = sum(
        component(start_s + speed * times + offset)
        for component, offset in zip(trains, offsets)
    )
    return tuple(
        band_envelope(output, SR, lo, hi) for lo, hi in READ_OFFSET_BANDS
    )


def test_track_read_offsets_recovers_known_offsets():
    trains, source_envs = _read_offset_scene()
    expected = (0.8, -0.5, 1.2)
    rate = envelope_rate(SR)
    for speed in (1.0, 0.7):
        output_envs = _synth_read_offset_output(trains, 2.0, speed, expected)
        for index, (output_env, source_env, offset) in enumerate(
            zip(output_envs, source_envs, expected)
        ):
            track = track_read_offsets(output_env, source_env, rate, 2.0, speed=speed)
            assert isinstance(track, ReadOffsetTrack)
            assert len(track.times_s) == 4
            np.testing.assert_allclose(
                track.times_s, (1.5, 4.5, 7.5, 10.5), atol=2.0 / rate
            )
            median_corr = float(np.nanmedian(track.correlations))
            print(
                f'read offset speed={speed} band={index}: '
                f'median={track.median_offset_s:.6f} s, corr={median_corr:.6f}'
            )
            assert track.median_offset_s == pytest.approx(offset, abs=0.05)
            assert median_corr > 0.6


def test_track_read_offsets_expected_and_rel_speed():
    trains, source_envs = _read_offset_scene()
    times = np.arange(12 * SR, dtype=np.float64) / SR
    output = sum(component(2.0 + 1.5 * times) for component in trains)
    rate = envelope_rate(SR)
    for index, ((lo, hi), source_env) in enumerate(zip(READ_OFFSET_BANDS, source_envs)):
        output_env = band_envelope(output, SR, lo, hi)
        track = track_read_offsets(
            output_env,
            source_env,
            rate,
            2.0,
            speed=1.0,
            expected_s=lambda t: 0.5 * t,
            rel_speed=1.5,
        )
        usable = np.isfinite(track.offsets_s)
        print(
            f'rel-speed read offsets band={index}: '
            f'{track.offsets_s.tolist()}'
        )
        assert np.count_nonzero(usable) >= 3
        np.testing.assert_allclose(
            track.offsets_s[usable],
            0.5 * track.times_s[usable],
            atol=0.1,
            rtol=0.0,
        )


def test_track_read_offsets_edge_cases():
    _, source_envs = _read_offset_scene()
    source_env = source_envs[0]
    rate = envelope_rate(SR)
    zero = np.zeros(round(12.0 * rate), dtype=np.float64)
    constant = track_read_offsets(zero, source_env, rate, 2.0)
    assert np.all(np.isnan(constant.offsets_s))
    assert np.isnan(constant.median_offset_s)

    short = track_read_offsets(np.ones(round(2.0 * rate)), source_env, rate, 2.0)
    assert short.times_s.size == 0
    assert short.offsets_s.size == 0
    assert short.correlations.size == 0
    assert np.isnan(short.median_offset_s)

    outside = track_read_offsets(source_env[:round(6.0 * rate)], source_env, rate, 100.0)
    assert np.all(np.isnan(outside.offsets_s))

    with pytest.raises(ValueError):
        track_read_offsets(zero, source_env, 0.0, 2.0)
    with pytest.raises(ValueError):
        track_read_offsets(zero, source_env, rate, 2.0, window_s=0.0)
    with pytest.raises(ValueError):
        track_read_offsets(zero, source_env, rate, 2.0, search_s=-0.1)
    with pytest.raises(ValueError):
        track_read_offsets(zero[:, None], source_env, rate, 2.0)


# --- robustness and demo ---

def test_curves_keep_silence_exactly_silent():
    source = np.zeros((8192, 2), dtype=np.float64)
    curves = PlayheadCurves(
        offset=Curve(tilt=0.5),
        speed=Curve(tilt=0.3),
        freeze=Curve(tilt=-1.0),
        spray=Curve(tilt=0.5),
        volume=Curve(tilt=0.5),
    )
    prog = ShapeProgram(start_s=0.0)
    for s in (0.0, 0.5, 1.0):
        out = shape_cloud(source, SR, KEY, s, prog, 51, len(source), curves=curves)
        assert out.shape == (8192, 2)
        assert np.all(np.isfinite(out))
        assert np.array_equal(out, np.zeros_like(out))

        rendered = shape_render(
            [source, source, source],
            SR,
            KEY,
            s,
            prog,
            51,
            len(source),
            layer_curves=curves,
        )
        assert rendered.shape == (8192, 2)
        assert np.all(np.isfinite(rendered))
        assert np.array_equal(rendered, np.zeros_like(rendered))


def test_curves_handle_playheads_outside_the_source():
    source = fp_stereo()[:round(1.5 * SR)]
    out_len = SR // 2
    strong = PlayheadCurves(
        offset=Curve(tilt=1.0),
        speed=Curve(tilt=1.0),
        spray=Curve(tilt=1.0),
        volume=Curve(tilt=0.5),
    )
    frozen_low = PlayheadCurves(
        offset=Curve(tilt=1.0),
        speed=Curve(tilt=1.0),
        freeze=Curve(tilt=-1.0),
        spray=Curve(tilt=1.0),
        volume=Curve(tilt=0.5),
    )
    for start_s in (4.0, -1.0):
        prog = ShapeProgram(start_s=start_s, speed=1.0, spray_s=0.2)
        for curves in (strong, frozen_low):
            for s in (0.0, 0.5, 1.0):
                out = shape_cloud(
                    source, SR, KEY, s, prog, 52, out_len, curves=curves
                )
                assert out.shape == (out_len, 2)
                assert np.all(np.isfinite(out))

    random_prog = ShapeProgram(start_s=0.0, speed=1.0, spray_s=-1.0)
    random_curves = PlayheadCurves(
        offset=Curve(tilt=1.0),
        speed=Curve(tilt=1.0),
        volume=Curve(tilt=0.5),
    )
    # Fully random positions (negative spray) exist only in the spectral engine: the
    # time-domain granulator has always rejected a negative jitter, with or without curves.
    out = shape_cloud(
        source, SR, KEY, 1.0, random_prog, 53, out_len, curves=random_curves
    )
    assert out.shape == (out_len, 2)
    assert np.all(np.isfinite(out))

    empty = shape_cloud(
        source, SR, KEY, 0.5, random_prog, 53, 0, curves=random_curves
    )
    assert empty.shape == (0, 2)
    assert np.all(np.isfinite(empty))

    mono = shape_cloud(
        source[:, 0], SR, KEY, 0.5, ShapeProgram(start_s=0.0, spray_s=0.2), 53,
        out_len, curves=random_curves,
    )
    assert mono.shape == (out_len, 2)
    assert np.all(np.isfinite(mono))


def test_curves_are_deterministic_and_seed_sensitive():
    source = fp_stereo()
    prog = ShapeProgram(start_s=0.3, speed=0.8, spray_s=0.1)
    curves = PlayheadCurves(
        offset=Curve(tilt=0.6),
        speed=Curve(tilt=0.4),
        spray=Curve(tilt=0.5),
    )
    out_len = SR // 2
    for s in (0.3, 1.0):
        first = shape_cloud(source, SR, KEY, s, prog, 54, out_len, curves=curves)
        repeat = shape_cloud(source, SR, KEY, s, prog, 54, out_len, curves=curves)
        different_seed = shape_cloud(
            source, SR, KEY, s, prog, 55, out_len, curves=curves
        )
        flat = shape_cloud(source, SR, KEY, s, prog, 54, out_len)
        assert np.array_equal(first, repeat)
        assert not np.array_equal(first, different_seed)
        assert not np.array_equal(first, flat)

    layers = [source, 0.5 * source[::-1].copy()]
    render_a = shape_render(
        layers, SR, KEY, 0.5, prog, 56, out_len, layer_curves=curves
    )
    render_b = shape_render(
        layers, SR, KEY, 0.5, prog, 56, out_len, layer_curves=curves
    )
    assert np.array_equal(render_a, render_b)


def test_run_curves_demo_smoke(tmp_path):
    import soundfile as sf

    import run_curves_demo

    duration_s = 10.0
    n = round(duration_s * SR)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(57)
    left = 0.002 * rng.standard_normal(n)
    right = 0.002 * rng.standard_normal(n)
    for index, (start_s, freq, note_gain) in enumerate(
        (
            (0.0, 110.0, 1.00),
            (1.3, 164.81, 0.45),
            (2.7, 220.0, 1.30),
            (4.1, 329.63, 0.65),
            (5.6, 138.59, 1.60),
            (7.2, 185.0, 0.55),
            (8.4, 246.94, 1.15),
        )
    ):
        onset = round(start_s * SR)
        age = t[onset:] - start_s
        note = note_gain * sum(
            0.05 / np.sqrt(harmonic)
            * np.sin(2.0 * np.pi * freq * harmonic * age + 0.1 * harmonic)
            * np.exp(-(1.2 + 0.1 * harmonic) * age)
            for harmonic in range(1, 46)
        )
        left[onset:] += note
        right[onset:] += note * (0.9 + 0.02 * index)

    input_path = tmp_path / 'input.wav'
    sf.write(input_path, np.column_stack([left, right]), SR, subtype='FLOAT')
    out_dir = tmp_path / 'out'
    code = run_curves_demo.main(
        [
            '--input',
            str(input_path),
            '--out',
            str(out_dir),
            '--seconds',
            '6.0',
            '--start',
            '1.0',
            '--layers',
            '3',
        ]
    )
    assert code == 0

    expected = {
        'S0_source_1-7s.wav',
        *(f'modern_P{index}_{name}.wav' for index, name in enumerate(
            ('flat', 'offset_tilt', 'freeze_low', 'speed_tilt', 'spray_tilt')
        )),
        *(f'classic_P{index}_{name}.wav' for index, name in enumerate(
            ('flat', 'offset_tilt', 'freeze_low', 'speed_tilt', 'spray_tilt')
        )),
        'classic_P1_shape000.wav',
        'classic_P1_shape040.wav',
        'classic_P1_shape100.wav',
    }
    assert len(expected) == 14
    assert {path.name for path in out_dir.glob('*.wav')} == expected

    levels_db = {}
    for name in expected:
        signal, sample_rate = sf.read(out_dir / name, always_2d=True)
        assert sample_rate == SR
        assert signal.shape == (6 * SR, 2)
        levels_db[name] = 20.0 * np.log10(rms(signal) + 1e-300)
    reference_name = 'S0_source_1-7s.wav'
    rendered_levels = [
        level for name, level in levels_db.items() if name != reference_name
    ]
    assert np.ptp(rendered_levels) <= 0.5
    if np.max(np.abs(sf.read(out_dir / reference_name)[0])) < 0.99:
        assert max(abs(level - levels_db[reference_name]) for level in rendered_levels) <= 0.5

    report = (out_dir / 'metrics.md').read_text(encoding='utf-8')
    stereo_header = '| name | lr_corr | side_share | neg_window_share |'
    read_header = (
        '| name | read_100-250_s | exp_100-250_s | read_700-1400_s | '
        'exp_700-1400_s | read_3000-5000_s | exp_3000-5000_s | flags |'
    )
    assert stereo_header in report
    assert read_header in report
    assert 'lag_s' not in report
    assert 'lag_corr' not in report
    assert 'shift_vs_P0_s' not in report

    lines = report.splitlines()
    header_index = lines.index(read_header)
    parsed = {}
    for line in lines[header_index + 2:]:
        if not line.startswith('|'):
            break
        cells = [cell.strip() for cell in line.strip().strip('|').split('|')]
        if len(cells) != 8:
            break
        parsed[cells[0]] = cells
        for value in cells[1:7]:
            float(value)

    expected_rows = {
        'modern_P0_flat',
        'classic_P0_flat',
        'modern_P1_offset_tilt',
        'classic_P1_offset_tilt',
        'modern_P3_speed_tilt',
        'classic_P3_speed_tilt',
        'classic_P1_shape000',
        'classic_P1_shape040',
        'classic_P1_shape100',
    }
    assert expected_rows <= parsed.keys()
    assert all(len(parsed[name]) == 8 for name in expected_rows)
    offset_row = parsed['classic_P1_offset_tilt']
    assert float(offset_row[6]) < -0.3
    assert float(offset_row[5]) < -0.2
    assert float(offset_row[2]) > 0.3
    flat_row = parsed['classic_P0_flat']
    assert all(abs(float(flat_row[index])) < 1e-9 for index in (2, 4, 6))
    with pytest.raises(SystemExit):
        run_curves_demo.parse_args(['--shape', '2'])
    with pytest.raises(SystemExit):
        run_curves_demo.parse_args(['--seconds', '0'])
