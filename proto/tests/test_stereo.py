"""Contract tests for linked-stereo processing."""
from __future__ import annotations

import math
from pathlib import Path

import numpy as np
import pytest
import soundfile as sf

import gss.granular as granular
import gss.hpss as hpss_module
import gss.layers as layers_module
import gss.measure as measure_module
import gss.nmf as nmf_module
import gss.snap as snap_module
import gss.tiles as tiles_module
from gss.scale import NOTE_NAMES, parse_key
from gss.stft import stft
from test_mono_regression import EXPECTED, GROUPS

SR = 44100
KEY = parse_key('A')
N_PAD = 1 << 20


def sines(
    freqs: list[float] | tuple[float, ...],
    dur: float = 2.0,
    amps: list[float] | tuple[float, ...] | None = None,
    phases: list[float] | tuple[float, ...] | None = None,
) -> np.ndarray:
    """Return a sum of phase-controlled sine waves."""
    t = np.arange(int(dur * SR), dtype=np.float64) / SR
    amps = amps or [0.3] * len(freqs)
    phases = phases or [0.0] * len(freqs)
    return sum(
        a * np.sin(2.0 * np.pi * f * t + phase)
        for f, a, phase in zip(freqs, amps, phases)
    )


def middle_spectrum(y: np.ndarray) -> np.ndarray:
    """Power spectrum of the windowed middle half of a signal."""
    seg = y[len(y) // 4:3 * len(y) // 4]
    return np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n=N_PAD)) ** 2


def refine(spec: np.ndarray, k: int) -> float:
    """Log-parabolic peak-frequency refinement."""
    a, b, c = (
        math.log(spec[k - 1] + 1e-300),
        math.log(spec[k] + 1e-300),
        math.log(spec[k + 1] + 1e-300),
    )
    d = 0.5 * (a - c) / (a - 2.0 * b + c)
    return (k + d) * SR / N_PAD


def dominant_freq(y: np.ndarray) -> float:
    """Dominant frequency in the middle half of a signal."""
    spec = middle_spectrum(y)
    return refine(spec, int(np.argmax(spec)))


def freq_near(y: np.ndarray, f0: float, half_width: float = 5.0) -> float:
    """Strongest refined frequency near f0."""
    spec = middle_spectrum(y)
    lo = int((f0 - half_width) * N_PAD / SR)
    hi = int((f0 + half_width) * N_PAD / SR)
    return refine(spec, lo + int(np.argmax(spec[lo:hi])))


def energy_near(y: np.ndarray, f0: float, half_width: float = 10.0) -> float:
    """Windowed spectral energy within a narrow frequency interval."""
    spec = middle_spectrum(y)
    freq = np.arange(len(spec)) * SR / N_PAD
    return float(spec[np.abs(freq - f0) <= half_width].sum())


def snr_db(ref: np.ndarray, y: np.ndarray) -> float:
    """SNR over the middle three quarters, excluding STFT boundaries."""
    mid = slice(len(ref) // 8, 7 * len(ref) // 8)
    err = ref[mid] - y[mid]
    return float(
        10.0 * np.log10(
            np.sum(ref[mid] ** 2) / (np.sum(err ** 2) + 1e-300)
        )
    )


def tone_level(y: np.ndarray, freq: float) -> float:
    """Hann-windowed complex-demodulation level in the middle half."""
    seg = y[len(y) // 4:3 * len(y) // 4]
    window = np.hanning(len(seg))
    phase = np.exp(-2j * np.pi * freq * np.arange(len(seg)) / SR)
    return float(abs(np.sum(seg * window * phase)) / window.sum())


def phase_difference_deg(left: np.ndarray, right: np.ndarray, freq: float) -> float:
    """Wrapped right-minus-left phase from complex demodulation."""
    lo = len(left) // 4
    hi = 3 * len(left) // 4
    window = np.hanning(hi - lo)
    carrier = np.exp(-2j * np.pi * freq * np.arange(hi - lo) / SR)
    lc = np.sum(left[lo:hi] * window * carrier)
    rc = np.sum(right[lo:hi] * window * carrier)
    return float(np.degrees(np.angle(rc * np.conj(lc))))


def stereo_tones(dur: float = 1.5) -> np.ndarray:
    """Asymmetric seeded stereo material used by several tests."""
    n = int(dur * SR)
    rng = np.random.default_rng(91)
    left = sines([220.0, 450.0], dur, [0.25, 0.12])
    right = sines([330.0, 1000.0], dur, [0.2, 0.08], [0.3, -0.2])
    left += 0.005 * rng.standard_normal(n)
    right += 0.007 * rng.standard_normal(n)
    return np.column_stack([left, right])


@pytest.mark.parametrize(
    'key,cfg',
    [
        (KEY, snap_module.SnapConfig()),
        (
            parse_key('C', 'minor'),
            snap_module.SnapConfig(
                n_fft=4096,
                hop=512,
                fmin=80.0,
                fmax=3000.0,
                strength=0.55,
                tie_cents=30.0,
            ),
        ),
    ],
    ids=['default', 'custom'],
)
def test_snap_mono_api_equals_single_channel_core(key, cfg):
    rng = np.random.default_rng(10)
    x = sines([220.0, 450.0, 901.0], dur=0.8, amps=[0.2, 0.2, 0.08])
    x += 0.01 * rng.standard_normal(len(x))
    public = snap_module.snap_to_key(x, SR, key, cfg)
    spectra = [stft(x, cfg.n_fft, cfg.hop)]
    bands, out_of_bands, labels, stats = snap_module._snap_core(
        spectra, SR, key, cfg
    )
    assert np.array_equal(public.band, bands[0])
    assert np.array_equal(public.out_of_band, out_of_bands[0])
    assert np.array_equal(public.labels, labels)
    assert public.stats == stats


def test_hpss_mono_api_equals_single_channel_core():
    rng = np.random.default_rng(11)
    x = sines([330.0, 1000.0], dur=1.0, amps=[0.3, 0.15])
    x += 0.03 * rng.standard_normal(len(x))
    kwargs = dict(
        n_fft=1024,
        hop=256,
        kernel_time=15,
        kernel_freq=21,
        power=1.5,
    )
    harmonic, noise = hpss_module.hpss(x, SR, **kwargs)
    core = hpss_module._hpss_core([x], SR, **kwargs)[0]
    assert np.array_equal(harmonic, core)
    assert np.array_equal(noise, x - core)


def test_identical_stereo_snap_matches_mono_decisions():
    x = sines([450.0, 700.0], dur=1.0, amps=[0.3, 0.08])
    mono = snap_module.snap_to_key(x, SR, KEY)
    stereo = snap_module.snap_to_key_stereo(np.column_stack([x, x]), SR, KEY)
    for channel in range(2):
        assert np.array_equal(stereo.band[channel], mono.band)
        assert np.array_equal(stereo.out_of_band[channel], mono.out_of_band)
    assert np.array_equal(stereo.labels, mono.labels)


@pytest.mark.parametrize('group', ['tiles', 'granular'])
def test_mono_and_legacy_stereo_hash_regressions(group):
    actual = GROUPS[group]()
    if group == 'tiles':
        actual = {k: v for k, v in actual.items() if k.startswith('tiles.')}
    assert actual
    assert set(actual) <= set(EXPECTED)
    bad = [key for key, value in actual.items() if EXPECTED[key] != value]
    assert not bad, bad


def test_hpss_stereo_reconstructs_each_channel():
    rng = np.random.default_rng(12)
    x = stereo_tones(1.0) + 0.02 * rng.standard_normal((SR, 2))
    harmonic, noise = hpss_module.hpss_stereo(x, SR)
    assert harmonic.shape == x.shape and noise.shape == x.shape
    np.testing.assert_allclose(harmonic + noise, x, atol=1e-12, rtol=0.0)


def test_hpss_stereo_uses_one_linked_mask():
    left = sines([1000.0], dur=2.0, amps=[0.5])
    x = np.column_stack([left, 0.5 * left])
    harmonic, _ = hpss_module.hpss_stereo(x, SR)
    np.testing.assert_allclose(harmonic[:, 1], 0.5 * harmonic[:, 0], rtol=1e-9)
    assert np.sum(harmonic[:, 0] ** 2) / np.sum(left ** 2) > 0.9


def test_snap_stereo_identical_channels_reach_440_without_difference():
    source = sines([450.0])
    out = snap_module.snapped_signal_stereo(
        snap_module.snap_to_key_stereo(
            np.column_stack([source, source]), SR, KEY
        )
    )
    assert dominant_freq(out[:, 0]) == pytest.approx(440.0, abs=1.0)
    assert dominant_freq(out[:, 1]) == pytest.approx(440.0, abs=1.0)
    mid = slice(len(out) // 4, 3 * len(out) // 4)
    relative_db = 10.0 * np.log10(
        (np.sum((out[mid, 0] - out[mid, 1]) ** 2) + 1e-300)
        / (np.sum(out[mid, 0] ** 2) + 1e-300)
    )
    assert relative_db < -60.0


def test_snap_stereo_preserves_antiphase_that_mean_would_cancel():
    source = sines([450.0])
    x = np.column_stack([source, -source])
    assert np.array_equal(x.mean(axis=1), np.zeros(len(source)))
    out = snap_module.snapped_signal_stereo(
        snap_module.snap_to_key_stereo(x, SR, KEY)
    )
    assert dominant_freq(out[:, 0]) == pytest.approx(440.0, abs=1.0)
    assert dominant_freq(out[:, 1]) == pytest.approx(440.0, abs=1.0)
    mid = slice(len(out) // 4, 3 * len(out) // 4)
    assert np.corrcoef(out[mid, 0], out[mid, 1])[0, 1] < -0.99


def test_snap_stereo_separate_frequencies_do_not_cross_talk():
    x = np.column_stack([sines([450.0]), sines([480.0])])
    out = snap_module.snapped_signal_stereo(
        snap_module.snap_to_key_stereo(x, SR, KEY)
    )
    assert dominant_freq(out[:, 0]) == pytest.approx(440.0, abs=1.0)
    assert dominant_freq(out[:, 1]) == pytest.approx(493.88, abs=1.0)
    left_440 = energy_near(out[:, 0], 440.0)
    right_440 = energy_near(out[:, 1], 440.0)
    assert right_440 < 0.01 * left_440


@pytest.mark.parametrize(
    'amps,expected',
    [((0.5, 0.05), (440.0, 443.0)), ((0.05, 0.5), (437.0, 440.0))],
    ids=['left-louder', 'right-louder'],
)
def test_snap_stereo_shift_comes_from_the_louder_channel(amps, expected):
    # 450 Hz and 453 Hz share one peak region: its shift is decided from the louder channel's
    # frequency and applied unchanged to both, so the quieter channel moves by the same Hz.
    x = np.column_stack([sines([450.0], amps=[amps[0]]), sines([453.0], amps=[amps[1]])])
    out = snap_module.snapped_signal_stereo(snap_module.snap_to_key_stereo(x, SR, KEY))
    assert dominant_freq(out[:, 0]) == pytest.approx(expected[0], abs=1.0)
    assert dominant_freq(out[:, 1]) == pytest.approx(expected[1], abs=1.0)


@pytest.mark.parametrize('lead_deg', [90.0, -90.0])
def test_snap_stereo_preserves_quadrature_phase(lead_deg):
    phase = np.radians(lead_deg)
    left = sines([450.0])
    right = sines([450.0], phases=[phase])
    out = snap_module.snapped_signal_stereo(
        snap_module.snap_to_key_stereo(
            np.column_stack([left, right]), SR, KEY
        )
    )
    measured = phase_difference_deg(out[:, 0], out[:, 1], 440.0)
    assert measured == pytest.approx(lead_deg, abs=10.0)


def test_snap_stereo_result_shapes_dtypes_and_labels():
    cfg = snap_module.SnapConfig(n_fft=4096, hop=512)
    x = np.column_stack([sines([450.0], 0.6), sines([480.0], 0.6)])
    res = snap_module.snap_to_key_stereo(x, SR, KEY, cfg)
    k, m = stft(x[:, 0], cfg.n_fft, cfg.hop).shape
    assert res.band.shape == (2, k, m)
    assert res.out_of_band.shape == (2, k, m)
    assert res.band.dtype == np.complex64
    assert res.out_of_band.dtype == np.complex64
    assert res.labels.shape == (k, m)
    assert res.labels.dtype == np.int8
    k_lo = max(1, math.ceil(cfg.fmin * cfg.n_fft / SR))
    k_hi = min(k - 1, math.floor(cfg.fmax * cfg.n_fft / SR))
    assert set(np.unique(res.labels[k_lo:k_hi + 1]).tolist()) <= set(KEY.pcs)
    assert snap_module.snapped_signal_stereo(res).shape == x.shape


@pytest.mark.parametrize(
    'bad',
    [
        np.zeros(100),
        np.zeros((100, 1)),
        np.zeros((100, 3)),
        np.zeros((2, 100)),
    ],
)
def test_snap_stereo_rejects_wrong_shapes(bad):
    with pytest.raises(ValueError):
        snap_module.snap_to_key_stereo(bad, SR, KEY)


def test_stereo_layers_sum_to_snapped_signal_and_match_mono_keys():
    rng = np.random.default_rng(13)
    x = np.column_stack(
        [
            sines([220.0, 450.0], 1.5, [0.22, 0.15]),
            sines([277.18, 700.0], 1.5, [0.2, 0.1]),
        ]
    )
    x += 0.003 * rng.standard_normal(x.shape)
    cfg = snap_module.SnapConfig(n_fft=4096, hop=512)
    stereo_res = snap_module.snap_to_key_stereo(x, SR, KEY, cfg)
    rendered = layers_module.render_layers_stereo(stereo_res, KEY)
    mono_keys = set(
        layers_module.render_layers(
            snap_module.snap_to_key(x[:, 0], SR, KEY, cfg), KEY
        )
    )
    assert set(rendered) == mono_keys
    total = np.sum(list(rendered.values()), axis=0)
    reference = snap_module.snapped_signal_stereo(stereo_res)
    peak = np.max(np.abs(reference))
    assert np.max(np.abs(total - reference)) < 1e-4 * peak


def test_stereo_chroma_combines_channel_power():
    cfg = snap_module.SnapConfig(n_fft=4096, hop=512)
    x = np.column_stack([sines([220.0], 1.5), sines([329.63], 1.5)])
    res = snap_module.snap_to_key_stereo(x, SR, KEY, cfg)
    chroma = layers_module.chroma_per_frame(res)
    assert chroma.shape == (res.band.shape[2], 12)
    totals = chroma.sum(axis=0)
    assert totals[NOTE_NAMES.index('A')] > 0.25 * totals.sum()
    assert totals[NOTE_NAMES.index('E')] > 0.25 * totals.sum()


def test_nmf_stereo_reconstruction_order_and_determinism():
    x = stereo_tones(0.8)
    kwargs = dict(k=3, n_fft=1024, hop=256, n_iter=20, seed=14)
    first = nmf_module.nmf_layers_stereo(x, SR, **kwargs)
    repeat = nmf_module.nmf_layers_stereo(x, SR, **kwargs)
    layers, w, h = first
    assert len(layers) == kwargs['k']
    assert all(layer.shape == x.shape for layer in layers)
    peak = np.max(np.abs(x))
    assert np.max(np.abs(np.sum(layers, axis=0) - x)) < 1e-5 * peak
    assert np.all(np.diff(nmf_module.spectral_centroids(w, SR, 1024)) >= 0.0)
    assert all(np.array_equal(a, b) for a, b in zip(layers, repeat[0]))
    assert np.array_equal(w, repeat[1])
    assert np.array_equal(h, repeat[2])


def test_nmf_identical_stereo_channels_match_mono_layers():
    source = sines([220.0, 880.0], 0.8, [0.3, 0.1])
    kwargs = dict(k=2, n_fft=1024, hop=256, n_iter=20, seed=15)
    stereo_layers, _, _ = nmf_module.nmf_layers_stereo(
        np.column_stack([source, source]), SR, **kwargs
    )
    mono_layers, _, _ = nmf_module.nmf_layers(source, SR, **kwargs)
    atol = 1e-6 * np.max(np.abs(source))
    for stereo_layer, mono_layer in zip(stereo_layers, mono_layers):
        np.testing.assert_allclose(stereo_layer[:, 0], mono_layer, rtol=0.0, atol=atol)
        np.testing.assert_allclose(stereo_layer[:, 1], mono_layer, rtol=0.0, atol=atol)


@pytest.mark.parametrize('renderer', ['cloud_naive', 'cloud_whole_octave'])
def test_granular_identical_stereo_source_keeps_channels_equal(renderer):
    source = sines([220.0, 440.0, 880.0], 0.8, [0.2, 0.1, 0.04])
    stereo = np.column_stack([source, source])
    params = granular.GrainParams(pan_spread=0.0, density=12.0)
    if renderer == 'cloud_naive':
        out = granular.cloud_naive(stereo, SR, KEY, len(source), params, 16)
    else:
        out = granular.cloud_whole_octave(stereo, SR, len(source), params, 16)
    np.testing.assert_allclose(out[:, 0], out[:, 1], rtol=1e-9, atol=1e-12)


def test_granular_stereo_preserves_antiphase():
    source = sines([220.0, 440.0, 700.0], 1.0, [0.2, 0.12, 0.05])
    params = granular.GrainParams(pan_spread=0.0, density=15.0)
    out = granular.cloud_naive(
        np.column_stack([source, -source]), SR, KEY, len(source), params, 17
    )
    assert np.corrcoef(out[:, 0], out[:, 1])[0, 1] < -0.99


def test_granular_stereo_does_not_cross_feed_silent_channel():
    source = sines([440.0], 0.8)
    params = granular.GrainParams(pan_spread=0.0, density=12.0)
    out = granular.cloud_naive(
        np.column_stack([source, np.zeros_like(source)]),
        SR,
        KEY,
        len(source),
        params,
        18,
    )
    assert np.max(np.abs(out[:, 0])) > 0.0
    assert np.array_equal(out[:, 1], np.zeros(len(source)))


def test_granular_stereo_keeps_mono_draw_order_and_sqrt2_law():
    source = sines([220.0, 440.0], 0.8, [0.2, 0.1])
    params = granular.GrainParams(pan_spread=0.0, density=13.0)
    mono = granular.cloud_naive(source, SR, KEY, len(source), params, 19)
    stereo = granular.cloud_naive(
        np.column_stack([source, source]), SR, KEY, len(source), params, 19
    )
    expected = mono * math.sqrt(2.0)
    np.testing.assert_allclose(stereo, expected, rtol=1e-9, atol=1e-12)


def test_all_layered_granular_routes_accept_stereo_and_are_deterministic():
    source = sines([220.0, 440.0], 0.8, [0.2, 0.1])
    stereo = np.column_stack([source, 0.6 * source])
    noise = np.random.default_rng(20).standard_normal(stereo.shape) * 0.002
    out_len = int(0.65 * SR)
    base = granular.GrainParams(pan_spread=0.0, density=9.0)
    chroma = np.zeros((math.ceil(len(source) / 512) + 1, 12))
    chroma[:, NOTE_NAMES.index('A')] = 1.0

    calls = [
        lambda: granular.cloud_layered(
            {NOTE_NAMES.index('A'): stereo}, noise, SR, KEY, out_len, base, 21
        ),
        lambda: granular.cloud_timbre_layers(
            [stereo, stereo[::-1].copy()],
            SR,
            out_len,
            granular.timbre_layer_params(2, base),
            21,
        ),
        lambda: granular.cloud_pitch_aware(
            stereo, chroma, 512, SR, KEY, out_len, base, 21
        ),
    ]
    for render in calls:
        first = render()
        repeat = render()
        assert first.shape == (out_len, 2)
        assert np.all(np.isfinite(first))
        assert np.max(np.abs(first)) > 0.0
        assert np.array_equal(first, repeat)


def identity_tile_params(**changes):
    """Linked tile parameters for the transparent case."""
    values = dict(
        time_spread_s=0.0,
        tile_jitter=0.0,
        degree_jitter=0,
        octave_prob=0.0,
        gate='all',
        stereo_mode='linked',
    )
    values.update(changes)
    return tiles_module.TileParams(**values)


def test_linked_tiles_identity_has_high_snr_per_channel():
    dur = 2.0
    n = int(dur * SR)
    t = np.arange(n) / SR
    rng = np.random.default_rng(22)
    glide = 0.08 * np.sin(2.0 * np.pi * np.cumsum(260.0 + 90.0 * t / dur) / SR)
    left = sines([220.0], dur, [0.2]) + glide + 0.004 * rng.standard_normal(n)
    right = (
        sines([330.0, 1000.0], dur, [0.18, 0.07])
        + 0.006 * rng.standard_normal(n)
    )
    x = np.column_stack([left, right])
    out = tiles_module.tile_cloud(x, SR, KEY, identity_tile_params(), 23)
    assert snr_db(x[:, 0], out[:, 0]) > 60.0
    assert snr_db(x[:, 1], out[:, 1]) > 60.0


@pytest.mark.parametrize(
    'changes',
    [{}, {'degree_jitter': 2, 'octave_prob': 0.15}],
    ids=['default', 'moves'],
)
def test_linked_tiles_do_not_cross_feed_silent_right(changes):
    left = sines([220.0, 440.0, 1000.0], 1.5, [0.2, 0.1, 0.04])
    x = np.column_stack([left, np.zeros_like(left)])
    params = tiles_module.TileParams(stereo_mode='linked', **changes)
    out = tiles_module.tile_cloud(x, SR, KEY, params, 24)
    left_energy = float(np.sum(out[:, 0] ** 2))
    right_energy = float(np.sum(out[:, 1] ** 2))
    relative_db = 10.0 * np.log10((right_energy + 1e-300) / (left_energy + 1e-300))
    assert relative_db < -40.0


def test_linked_tiles_preserve_antiphase():
    rng = np.random.default_rng(25)
    left = sines([220.0, 330.0, 660.0], 2.0, [0.2, 0.12, 0.06])
    left += 0.002 * rng.standard_normal(len(left))
    out = tiles_module.tile_cloud(
        np.column_stack([left, -left]),
        SR,
        KEY,
        tiles_module.TileParams(time_spread_s=0.3, stereo_mode='linked'),
        25,
    )
    assert np.corrcoef(out[:, 0], out[:, 1])[0, 1] < -0.95


def test_linked_tiles_differ_from_legacy_mono_wide():
    x = stereo_tones(1.0)
    linked = tiles_module.tile_cloud(
        x, SR, KEY, tiles_module.TileParams(stereo_mode='linked'), 26
    )
    mono_wide = tiles_module.tile_cloud(
        x, SR, KEY, tiles_module.TileParams(stereo_mode='mono_wide'), 26
    )
    assert not np.array_equal(linked, mono_wide)


def test_tiles_reject_bad_stereo_mode():
    with pytest.raises(ValueError):
        tiles_module.tile_cloud(
            stereo_tones(0.2),
            SR,
            KEY,
            tiles_module.TileParams(stereo_mode='bad'),
            27,
        )


def test_linked_tiles_identical_channels_match_each_other_and_mono_render():
    source = sines([220.0, 440.0], 1.5, [0.2, 0.08])
    linked = tiles_module.tile_cloud(
        np.column_stack([source, source]),
        SR,
        KEY,
        tiles_module.TileParams(stereo_mode='linked'),
        28,
    )
    peak = np.max(np.abs(linked))
    assert np.max(np.abs(linked[:, 0] - linked[:, 1])) < 1e-6 * peak
    mono = tiles_module.tile_cloud(
        source,
        SR,
        KEY,
        tiles_module.TileParams(stereo=False),
        28,
    )[:, 0]
    # Linked and mono analyses differ only by a common sqrt(2) decision magnitude.
    np.testing.assert_allclose(linked[:, 0], mono, rtol=0.0, atol=1e-3 * peak)


def test_linked_tiles_seed_and_out_len_contract():
    x = stereo_tones(0.8)
    out_len = int(1.05 * SR)
    params = tiles_module.TileParams(stereo_mode='linked')
    first = tiles_module.tile_cloud(x, SR, KEY, params, 29, out_len)
    repeat = tiles_module.tile_cloud(x, SR, KEY, params, 29, out_len)
    different = tiles_module.tile_cloud(x, SR, KEY, params, 30, out_len)
    assert first.shape == (out_len, 2)
    assert np.array_equal(first, repeat)
    assert not np.array_equal(first, different)


@pytest.mark.parametrize(
    'changes',
    [
        {'gate': 'strong'},
        {'gate': 'weak'},
        {'phase': 'random'},
        {'band_semitones': 12},
    ],
    ids=['strong', 'weak', 'random-phase', 'octave-bands'],
)
def test_linked_tiles_stereo_variants_are_finite(changes):
    x = stereo_tones(0.75)
    params = tiles_module.TileParams(stereo_mode='linked', **changes)
    out = tiles_module.tile_cloud(x, SR, KEY, params, 31)
    assert out.shape == x.shape
    assert np.all(np.isfinite(out))


def test_antiphase_pitch_metrics_do_not_cancel():
    source = sines([440.0], 2.0)
    x = np.column_stack([source, -source])
    profile, _ = measure_module.pitch_class_profile(x, SR)
    cancelled, _ = measure_module.pitch_class_profile(x.mean(axis=1), SR)
    assert profile[NOTE_NAMES.index('A')] > 0.9
    assert cancelled.sum() == 0.0


def test_dominant_out_of_key_ratio_accepts_stereo_power():
    source = sines([311.13], 2.0)
    x = np.column_stack([source, -source])
    assert measure_module.dominant_out_of_key_ratio(x, SR, KEY) > 0.99


def test_stereo_stats_correlated_antiphase_and_mono():
    source = sines([220.0, 440.0], 1.0, [0.2, 0.1])
    same = measure_module.stereo_stats(np.column_stack([source, source]), SR)
    opposite = measure_module.stereo_stats(np.column_stack([source, -source]), SR)
    mono = measure_module.stereo_stats(source, SR)
    assert same['lr_corr'] == pytest.approx(1.0, abs=1e-9)
    assert same['side_share'] == pytest.approx(0.0, abs=1e-9)
    assert same['neg_window_share'] == 0.0
    assert opposite['lr_corr'] == pytest.approx(-1.0, abs=1e-9)
    assert opposite['side_share'] == pytest.approx(1.0, abs=1e-9)
    assert opposite['neg_window_share'] == 1.0
    assert mono['lr_corr'] == pytest.approx(1.0, abs=1e-9)
    assert mono['side_share'] == pytest.approx(0.0, abs=1e-9)
    assert mono['neg_window_share'] == 0.0


def test_stereo_stats_independent_noise_and_silence():
    rng = np.random.default_rng(32)
    noise = rng.standard_normal((3 * SR, 2))
    stats = measure_module.stereo_stats(noise, SR)
    assert abs(stats['lr_corr']) < 0.05
    assert stats['side_share'] == pytest.approx(0.5, abs=0.05)
    silence = measure_module.stereo_stats(np.zeros((SR, 2)), SR)
    assert silence == {'lr_corr': 0.0, 'side_share': 0.0, 'neg_window_share': 0.0}
    assert all(np.isfinite(value) for value in silence.values())


def write_demo_input(path: Path) -> None:
    """Write short asymmetric stereo material for demo smoke tests."""
    data = stereo_tones(1.5)
    sf.write(path, data.astype(np.float32), SR, subtype='FLOAT')


def assert_stereo_wav(path: Path) -> None:
    """Assert that path is an existing stereo audio file."""
    assert path.exists(), path.name
    assert sf.info(path).channels == 2


# These are intentionally the two slowest tests; the input and snap FFT are kept small.
def test_demo_stereo_smoke(tmp_path):
    import run_demo

    wav = tmp_path / 'input.wav'
    out_dir = tmp_path / 'stereo'
    write_demo_input(wav)
    code = run_demo.main(
        [
            '--input',
            str(wav),
            '--out',
            str(out_dir),
            '--duration',
            '1.5',
            '--n-fft',
            '4096',
        ]
    )
    assert code == 0
    assert_stereo_wav(out_dir / '00_original.wav')
    assert not (out_dir / '00_original_mono.wav').exists()
    expected = {
        '04_cloud_inkey.wav',
        '04_cloud_naive.wav',
        '09_tiles_spread_50ms.wav',
        '09_tiles_spread_300ms.wav',
        '09_tiles_spread_full.wav',
        '12_tiles_inkey_moves.wav',
        '12_tiles_random_phase.wav',
    }
    assert expected <= {path.name for path in out_dir.glob('*.wav')}
    for name in expected:
        assert_stereo_wav(out_dir / name)
    metrics = (out_dir / 'metrics.md').read_text(encoding='utf-8')
    assert '立体声保留' in metrics


def test_demo_mono_smoke(tmp_path):
    import run_demo

    wav = tmp_path / 'input.wav'
    out_dir = tmp_path / 'mono'
    write_demo_input(wav)
    code = run_demo.main(
        [
            '--input',
            str(wav),
            '--out',
            str(out_dir),
            '--duration',
            '1.5',
            '--n-fft',
            '4096',
            '--mono',
        ]
    )
    assert code == 0
    mono_path = out_dir / '00_original_mono.wav'
    assert mono_path.exists()
    assert sf.info(mono_path).channels == 1
    assert not (out_dir / '00_original.wav').exists()


# --- Review round 4: channel-swap symmetry and inter-channel phase preservation ---

def _swap_case() -> np.ndarray:
    rng = np.random.default_rng(5)
    n = int(1.5 * SR)
    t = np.arange(n) / SR

    def tone(f: float, a: float, ph: float = 0.0) -> np.ndarray:
        return a * np.sin(2 * np.pi * f * t + ph)

    left = tone(220, .25) + tone(450, .12) + 0.01 * rng.standard_normal(n)
    right = (tone(330, .05, .4) + 0.18 * tone(1000, 1.0) * ((t > .5) & (t < 1.0))
             + 0.012 * rng.standard_normal(n))
    return np.column_stack([left, right])


def test_linked_tiles_keep_correlation_of_noisy_stereo():
    # Per-channel phase integration let the inter-channel phase random-walk, decorrelating
    # partly correlated stereo (0.80 in -> 0.06 out); the shared phase field keeps it.
    from scipy.signal import butter, sosfilt
    rng = np.random.default_rng(4)
    sos = butter(4, [300, 3000], btype='band', fs=SR, output='sos')
    common = sosfilt(sos, rng.standard_normal(6 * SR))
    x = np.column_stack([common + 0.5 * sosfilt(sos, rng.standard_normal(6 * SR)),
                         common + 0.5 * sosfilt(sos, rng.standard_normal(6 * SR))])
    x *= 0.5 / np.abs(x).max()
    for params in (tiles_module.TileParams(), tiles_module.TileParams(phase='random')):
        out = tiles_module.tile_cloud(x, SR, KEY, params, 5)
        assert measure_module.stereo_stats(out, SR)['lr_corr'] > 0.6


@pytest.mark.parametrize('params', [
    dict(), dict(gate='strong', threshold_db=-15.0, time_spread_s=0.5),
    dict(gate='weak', threshold_db=-15.0, time_spread_s=0.5),
    dict(degree_jitter=2, octave_prob=0.15), dict(phase='random')],
    ids=['default', 'strong', 'weak', 'moves', 'random'])
def test_linked_tiles_are_channel_swap_equivariant(params):
    x = _swap_case()
    a = tiles_module.tile_cloud(x, SR, KEY, tiles_module.TileParams(**params), 3)
    b = tiles_module.tile_cloud(x[:, ::-1].copy(), SR, KEY, tiles_module.TileParams(**params), 3)
    np.testing.assert_allclose(a, b[:, ::-1], atol=1e-9)


def test_linked_decisions_are_channel_swap_equivariant():
    x = _swap_case()
    xs = x[:, ::-1].copy()
    cfg = snap_module.SnapConfig(n_fft=4096, hop=512)
    a = snap_module.snap_to_key_stereo(x, SR, KEY, cfg)
    b = snap_module.snap_to_key_stereo(xs, SR, KEY, cfg)
    assert np.array_equal(a.band, b.band[::-1]) and np.array_equal(a.labels, b.labels)
    assert np.array_equal(hpss_module.hpss_stereo(x, SR)[0], hpss_module.hpss_stereo(xs, SR)[0][:, ::-1])
    kw = dict(k=3, n_fft=2048, hop=512, n_iter=15, seed=1)
    la = nmf_module.nmf_layers_stereo(x, SR, **kw)[0]
    lb = nmf_module.nmf_layers_stereo(xs, SR, **kw)[0]
    np.testing.assert_allclose(np.stack(la), np.stack([l[:, ::-1] for l in lb]), atol=1e-9)


def test_pitch_metrics_see_a_partial_present_only_in_right():
    t = np.arange(2 * SR) / SR
    x = np.column_stack([np.zeros_like(t), 0.3 * np.sin(2 * np.pi * 440 * t)])
    assert measure_module.pitch_class_profile(x, SR)[0][9] > 0.9
