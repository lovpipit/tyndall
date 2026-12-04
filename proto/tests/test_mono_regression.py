"""Bit-exact fingerprints of mono behaviour, recorded before the stereo round."""
import hashlib

import numpy as np
import pytest

from gss.granular import (GrainParams, cloud_pitch_aware, cloud_timbre_layers,
                          cloud_whole_octave, granulate, timbre_layer_params)
from gss.hpss import hpss
from gss.layers import chroma_per_frame, render_layers
from gss.measure import dominant_out_of_key_ratio, pitch_class_profile
from gss.nmf import nmf_layers
from gss.scale import parse_key
from gss.snap import SnapConfig, snap_to_key, snapped_signal
from gss.tiles import TileParams, tile_cloud

SR = 44100
KEY = parse_key('A')
KEY_CM = parse_key('C', 'minor')


def digest(a) -> str:
    a = np.ascontiguousarray(a)
    return hashlib.sha256(f'{a.dtype}{a.shape}'.encode() + a.tobytes()).hexdigest()


def _tones(freqs, dur, amps=None):
    t = np.arange(int(dur * SR)) / SR
    amps = amps or [0.2] * len(freqs)
    return sum(a * np.sin(2 * np.pi * f * t) for f, a in zip(freqs, amps))


def mono_signal() -> np.ndarray:
    """Tones, a glide, noise and a silent gap (exercises the no-peak path)."""
    n = int(2.5 * SR)
    t = np.arange(n) / SR
    x = _tones([220.0, 450.0, 700.0, 1500.0], 2.5, [0.2, 0.2, 0.1, 0.05])
    x += 0.15 * np.sin(2 * np.pi * np.cumsum(300.0 + 60.0 * t) / SR)
    x += 0.02 * np.random.default_rng(11).standard_normal(n)
    x[int(1.2 * SR):int(1.5 * SR)] = 0.0
    return x


def short_mono() -> np.ndarray:
    n = int(1.5 * SR)
    x = _tones([220.0, 330.0, 1000.0], 1.5, [0.2, 0.15, 0.05])
    return x + 0.01 * np.random.default_rng(5).standard_normal(n)


def stereo_signal() -> np.ndarray:
    n = int(1.5 * SR)
    rng = np.random.default_rng(6)
    left = _tones([220.0, 440.0], 1.5, [0.2, 0.1]) + 0.01 * rng.standard_normal(n)
    right = _tones([277.18, 660.0], 1.5, [0.2, 0.1]) + 0.01 * rng.standard_normal(n)
    return np.column_stack([left, right])


def _fp_snap() -> dict[str, str]:
    fp: dict[str, str] = {}
    x = mono_signal()
    for tag, cfg in (
        ('default', SnapConfig()),
        ('custom', SnapConfig(n_fft=4096, hop=1024, fmin=80.0, fmax=3000.0,
                              strength=0.5, tie_cents=30.0)),
    ):
        key = KEY if tag == 'default' else KEY_CM
        res = snap_to_key(x, SR, key, cfg)
        fp[f'snap.{tag}.band'] = digest(res.band)
        fp[f'snap.{tag}.out_of_band'] = digest(res.out_of_band)
        fp[f'snap.{tag}.labels'] = digest(res.labels)
        fp[f'snap.{tag}.stats'] = hashlib.sha256(
            repr(sorted(res.stats.items())).encode()).hexdigest()
        fp[f'snap.{tag}.signal'] = digest(snapped_signal(res))
        if tag == 'default':
            for name, layer in render_layers(res, KEY).items():
                fp[f'layers.{name}'] = digest(layer)
            fp['chroma'] = digest(chroma_per_frame(res))
            fp['pcp.snapped'] = digest(pitch_class_profile(snapped_signal(res), SR)[0])
    return fp


def _fp_hpss() -> dict[str, str]:
    fp: dict[str, str] = {}
    x = mono_signal()
    h, n = hpss(x, SR)
    fp['hpss.harmonic'], fp['hpss.noise'] = digest(h), digest(n)
    h, n = hpss(x, SR, n_fft=1024, hop=256, kernel_time=15, kernel_freq=21, power=1.5)
    fp['hpss.custom.harmonic'], fp['hpss.custom.noise'] = digest(h), digest(n)
    return fp


def _fp_nmf() -> dict[str, str]:
    layers, W, H = nmf_layers(short_mono(), SR, k=3, n_fft=2048, hop=512, n_iter=40, seed=3)
    return {'nmf.layers': digest(np.stack(layers)), 'nmf.W': digest(W), 'nmf.H': digest(H)}


def _fp_measure() -> dict[str, str]:
    fp: dict[str, str] = {}
    x = mono_signal()
    prof, med = pitch_class_profile(x, SR)
    fp['pcp.profile'] = digest(prof)
    fp['pcp.median'] = repr(float(med))
    fp['dominant'] = repr(dominant_out_of_key_ratio(x, SR, KEY))
    fp['dominant.cm'] = repr(dominant_out_of_key_ratio(x, SR, KEY_CM, n_fft=8192, hop=2048))
    seq = np.concatenate([_tones([220.0], 1.0), _tones([311.13], 0.5), _tones([329.63], 1.0)])
    fp['dominant.mixed'] = repr(dominant_out_of_key_ratio(seq, SR, KEY, n_fft=4096, hop=1024))
    return fp


def _fp_tiles() -> dict[str, str]:
    fp: dict[str, str] = {}
    s = short_mono()
    for tag, params, out_len in (
        ('default', TileParams(), None),
        ('mono', TileParams(stereo=False), None),
        ('strong', TileParams(gate='strong', threshold_db=-15.0), None),
        ('octave', TileParams(band_semitones=12, octave_prob=0.3, time_spread_s=-1.0), None),
        ('moves', TileParams(degree_jitter=2, octave_prob=0.15), 60000),
        ('random', TileParams(phase='random'), None),
    ):
        fp[f'tiles.mono.{tag}'] = digest(tile_cloud(s, SR, KEY, params, 4, out_len))
    st = stereo_signal()
    for tag, params in (
        ('default', TileParams(stereo_mode='mono_wide')),
        ('mono', TileParams(stereo=False, stereo_mode='mono_wide')),
        ('moves', TileParams(degree_jitter=2, octave_prob=0.15, gate='weak',
                             threshold_db=-15.0, stereo_mode='mono_wide')),
    ):
        fp[f'tiles.stereo_in.{tag}'] = digest(tile_cloud(st, SR, KEY, params, 9))
    return fp


def _fp_granular() -> dict[str, str]:
    fp: dict[str, str] = {}
    s = short_mono()
    plain = GrainParams()
    fp['granulate'] = digest(
        granulate(s, SR, SR, lambda r: [0, 7], plain, np.random.default_rng(2)))
    fp['whole_octave'] = digest(cloud_whole_octave(s, SR, SR, plain, 5))
    fp['timbre'] = digest(
        cloud_timbre_layers([s, s[::-1].copy()], SR, SR, timbre_layer_params(2), 5))
    res = snap_to_key(s, SR, KEY, SnapConfig(n_fft=4096, hop=512))
    fp['pitch_aware'] = digest(cloud_pitch_aware(
        snapped_signal(res), chroma_per_frame(res), res.hop, SR, KEY, SR,
        GrainParams(harmony_steps=(2, 4)), 5))
    return fp


GROUPS = {
    'snap': _fp_snap, 'hpss': _fp_hpss, 'nmf': _fp_nmf, 'measure': _fp_measure,
    'tiles': _fp_tiles, 'granular': _fp_granular,
}


def fingerprints() -> dict[str, str]:
    return {k: v for fn in GROUPS.values() for k, v in fn().items()}


EXPECTED: dict[str, str] = {
    'chroma': (
        '647fa1ec3d11d302e8854c457cdfe559a231b7593f3bf8a0ee3986cac7f3db23'),
    'dominant': '0.0',
    'dominant.cm': '1.0',
    'dominant.mixed': '0.22547747075021507',
    'granulate': (
        'c1ea3aeacecc3cfaa558a9b0fe8eec6ec71fb9742daab6be3d50dbce1134f3b4'),
    'hpss.custom.harmonic': (
        'fa450d08a34d03f35bf78e56494498787e66ce3433fbe3537817fb3763903139'),
    'hpss.custom.noise': (
        'fd0828ec865b17093291f24fb47d85c9d1eed49e6fc33e8a424b1787aba878e4'),
    'hpss.harmonic': (
        '94c7e49392e0b538fe4e0df5a2099f521df91233769a3d9604a4f199ef4e6ec3'),
    'hpss.noise': (
        '9e3c5690765c651b742f1a0deb9fbb62e0508fbd436647b1390ecd643ce7eb4b'),
    'layers.A': (
        '57f5dda6f4d6af0435fccd22cc0d095c32b4fc9788a23d293f46f312d1f0c299'),
    'layers.B': (
        'a6043f4b6564da1fc5d566572cd1024d93bfc7b81f811ed062e3d0292e1681dd'),
    'layers.C#': (
        '7d98c0439e03cb6bb34083a3bdde1a4778b7308fad1f03fc535a831bfb961441'),
    'layers.D': (
        'e18141dab291211a4a0f5c54bd9127b7a78a257828ae55c8e6499f589b1cdc39'),
    'layers.E': (
        'd8707e29664dd493f4e5b8491d9e3acbd70a31d4b7de3652c7e008c5327a892d'),
    'layers.F#': (
        '339a22f38ce8696b8f0dc094fdc36d0033ea95ba526b0558f1254dffdbcb01bd'),
    'layers.G#': (
        '787ea6b9eecea98420ec47631eff8d9f39878a8f1575355ceaf79457d70abad9'),
    'layers.residual': (
        '0dfc725e12ff928fa1c6543bdcdae61c586144181ca3cf69a2750ca831268262'),
    'nmf.H': (
        '79319b5aa97f5b6b2ed8b0f721c62a8b78dcd057fdd3d4c098dba4ba010925c3'),
    'nmf.W': (
        '712db30a9761df81a995017ec64da0348bb901d7f971c4ae085358d9310193c3'),
    'nmf.layers': (
        '594d218e37b69d6d9938d35aeb3d8fb1a9dd817da917bbb42e0da19422ffbd96'),
    'pcp.median': '23.08957233220923',
    'pcp.profile': (
        'cba79f62fdf82146ea47d6c7091543afa7efc9eb22ee5accd2b8268ae0ff4053'),
    'pcp.snapped': (
        '9a89cdbb92ac0906e8c40914fdff63bd33b3824c68edb90289bacde37bd9c905'),
    'pitch_aware': (
        '78b5c7a66e37100c8316b23dee4ebb1b905cb58ff3e4e5c8352f7c81c35bf7fd'),
    'snap.custom.band': (
        'c67af9b045b26af1e07d8ae80c14630884fb9b482af218551db2f6b4731c8509'),
    'snap.custom.labels': (
        '8ca1f8acb87790fd9bffcd8a6efb6c1592bd898413c985c9292af681d0334a03'),
    'snap.custom.out_of_band': (
        '32cb62f9d79faa457becee047f3291585928722af72a6d2c5a626e63f58f0b46'),
    'snap.custom.signal': (
        '38a36a7d9eeb03e8f3cf345eef126f87e131419bc753c1c5e8dcf1fee0c40b97'),
    'snap.custom.stats': (
        'ce365284eb1c20a5527a88da32c59c29ac916e733a6b4e6355e54b0f7d5120a1'),
    'snap.default.band': (
        '3016d409efaafb5834364ef96d3a5efb627a18d63298642860083ee3c142bc52'),
    'snap.default.labels': (
        '0b0a262bcb43dde03c8b74181d406ab0942b523ecc747141c83a2a9a206e4354'),
    'snap.default.out_of_band': (
        'd0850d5783674092b2278d1075a0f1052905b32f339c153ef43ebd361748731b'),
    'snap.default.signal': (
        '2f4d9dbfcbab175ea554ebd5f49c2cf751cd58667b44325dd2f784f58d0f7d8a'),
    'snap.default.stats': (
        '0e61ccfa4af97d48e74859b3bc21fa0f099e4118b4c25f78bd216b4727c4c220'),
    'tiles.mono.default': (
        '865aec21fa1a1d127993e861220de8a671aac8eb507219428a1fb023bc6992e6'),
    'tiles.mono.mono': (
        'dcaaba119a4add9a548c0bef0696f22bf387a387dbc39d270aa7a340b4fed0a2'),
    'tiles.mono.moves': (
        'be3e4d257c50e1e0f1cd6e7139006adba7ca0236031b4f48a717bc0454780ff5'),
    'tiles.mono.octave': (
        '448bd6b1d30046a203089a70fd9706c734e5fccaaf19dff0c5439f66256bfa69'),
    'tiles.mono.random': (
        '4aa59e48be32c7521c620e680bdf9860b8e2d4940cd80dd64c9a4a50d3a38074'),
    'tiles.mono.strong': (
        'b8bc1a461a1e0630ac5612d375034ab3688789065e037c720b0f51302951b056'),
    'tiles.stereo_in.default': (
        'bbe89e97552328a0e5bbb6fea9c3b371a7f7d8661fff77fae92b7b12e3fae825'),
    'tiles.stereo_in.mono': (
        'b2b0e94ae7a446c59e736d728c5e4b6d6841570f351d9ec95d4c500822e0d471'),
    'tiles.stereo_in.moves': (
        'c0385a16c3645841fa759f06a0cab29d72b031580cdd64c53d521aa13f7a8846'),
    'timbre': (
        'a99bb994aca4365bcc511a104cc62dbac438d6172f0c0beea214c95ba45da7f4'),
    'whole_octave': (
        'a6a3ab6f817ab6e0ca96db719d242ce5e77a1db72de4986db371200adb1a979b'),
}


@pytest.mark.parametrize('group', sorted(GROUPS))
def test_mono_fingerprint(group):
    actual = GROUPS[group]()
    bad = [k for k, v in actual.items() if EXPECTED.get(k) != v]
    assert not bad, bad


def test_fingerprint_set_is_complete():
    keys = set(fingerprints())
    assert keys == set(EXPECTED)
