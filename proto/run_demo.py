"""Offline linked-stereo demo with an optional legacy all-mono pipeline."""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parent))

from gss.granular import (  # noqa: E402
    GrainParams,
    cloud_layered,
    cloud_naive,
    cloud_pitch_aware,
    cloud_timbre_layers,
    cloud_whole_octave,
    timbre_layer_params,
)
from gss.hpss import hpss, hpss_stereo  # noqa: E402
from gss.layers import (  # noqa: E402
    chroma_per_frame,
    layer_names,
    render_layers,
    render_layers_stereo,
)
from gss.measure import (  # noqa: E402
    dominant_out_of_key_ratio,
    format_table,
    out_of_key_ratio,
    pitch_class_profile,
    stereo_stats,
)
from gss.nmf import nmf_layers, nmf_layers_stereo, spectral_centroids  # noqa: E402
from gss.scale import parse_key  # noqa: E402
from gss.snap import (  # noqa: E402
    SnapConfig,
    snap_to_key,
    snap_to_key_stereo,
    snapped_signal,
    snapped_signal_stereo,
)
from gss.tiles import TileParams, tile_cloud  # noqa: E402

CLOUD_RMS = 10.0 ** (-20.0 / 20.0)
CLOUD_PEAK_LIMIT = 0.99
GROUP_PEAK_LIMIT = 0.999
MAKEUP_MAX = 10.0 ** (3.0 / 20.0)
NMF_N_FFT = 4096


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--input', required=True, help='input audio file')
    ap.add_argument('--key', default='A', help='tonic, e.g. A, C#, Bb')
    ap.add_argument('--mode', default='major')
    ap.add_argument('--out', default=None,
                    help='output folder (default: proto/out_stereo, or proto/out with --mono)')
    ap.add_argument('--seed', type=int, default=7)
    ap.add_argument('--strength', type=float, default=1.0)
    ap.add_argument('--fmax', type=float, default=5000.0)
    ap.add_argument('--n-fft', type=int, default=16384,
                    help='snap STFT size (hop = n_fft // 8); larger = tighter pitch, more smearing')
    ap.add_argument('--duration', type=float, default=None,
                    help='cloud length in seconds (default: source length)')
    ap.add_argument('--mono', action='store_true',
                    help='mean the channels to mono first and run the previous all-mono pipeline')
    return ap.parse_args(argv)


def write_wav(path: Path, data: np.ndarray, sr: int) -> None:
    sf.write(str(path), np.asarray(data, dtype=np.float32), sr, subtype='FLOAT')


def normalize_clouds(clouds: dict[str, np.ndarray]) -> dict[str, np.ndarray]:
    """Scale every cloud in place to one common RMS (-20 dBFS, or lower if any peak would exceed 0.99)."""
    target = CLOUD_RMS
    for name, x in clouds.items():
        rms = float(np.sqrt(np.mean(x ** 2)))
        peak = float(np.max(np.abs(x)))
        if rms > 0 and peak / rms * target > CLOUD_PEAK_LIMIT:
            target = CLOUD_PEAK_LIMIT * rms / peak
            print(f'  note: {name} limits the common cloud level')
    print(f'  cloud level: {20 * np.log10(target):.1f} dBFS RMS')
    for x in clouds.values():
        rms = float(np.sqrt(np.mean(x ** 2)))
        if rms > 0:
            x *= target / rms
    return clouds


def format_stereo_table(rows: list[tuple[str, float, float, float]]) -> str:
    """Format stereo-preservation statistics as a Markdown table."""
    lines = [
        '| name | lr_corr | side_share | neg_window_share |',
        '|---|---:|---:|---:|',
    ]
    for name, corr, side, negative in rows:
        lines.append(f'| {name} | {corr:.3f} | {side:.3f} | {negative:.3f} |')
    return '\n'.join(lines)


def main(argv: list[str] | None = None) -> int:
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(errors='replace')
    args = parse_args(argv)
    key = parse_key(args.key, args.mode)
    out_dir = Path(args.out) if args.out else (
        Path(__file__).resolve().parent / ('out' if args.mono else 'out_stereo'))
    out_dir.mkdir(parents=True, exist_ok=True)
    timings: list[tuple[str, float]] = []

    def step(name: str, t0: float) -> None:
        timings.append((name, time.perf_counter() - t0))
        print(f'[{timings[-1][1]:7.2f}s] {name}')

    t0 = time.perf_counter()
    data, sr = sf.read(args.input, dtype='float64', always_2d=True)
    original_stats = data[:, :2] if data.shape[1] >= 2 else data.mean(axis=1)
    stereo_mode = not args.mono and data.shape[1] >= 2
    if stereo_mode:
        if data.shape[1] > 2:
            print(f'  note: input has {data.shape[1]} channels; using the first two')
        signal = data[:, :2]
        hpss_fn = hpss_stereo
        snap_fn = snap_to_key_stereo
        snapped_signal_fn = snapped_signal_stereo
        render_layers_fn = render_layers_stereo
        nmf_layers_fn = nmf_layers_stereo
        original_name = '00_original'
    else:
        signal = data.mean(axis=1)
        hpss_fn = hpss
        snap_fn = snap_to_key
        snapped_signal_fn = snapped_signal
        render_layers_fn = render_layers
        nmf_layers_fn = nmf_layers
        original_name = '00_original_mono'
    out_len = int(round(args.duration * sr)) if args.duration else len(signal)
    print(f'input: {args.input}  sr={sr}  {len(signal) / sr:.2f}s  '
          f'key={args.key} {args.mode}  cloud={out_len / sr:.2f}s')
    step('read', t0)

    t0 = time.perf_counter()
    harmonic, noise = hpss_fn(signal, sr)
    step('hpss', t0)

    t0 = time.perf_counter()
    cfg = SnapConfig(n_fft=args.n_fft, hop=args.n_fft // 8, strength=args.strength, fmax=args.fmax)
    res = snap_fn(harmonic, sr, key, cfg)
    tonal = snapped_signal_fn(res)
    # Integer-bin shifting loses a little energy in overlap-add; restore it, but never by more than
    # +3 dB so energy legitimately dropped (e.g. partials snapped past fmax) is not blown up.
    tonal_rms = float(np.sqrt(np.mean(tonal ** 2)))
    makeup = float(np.sqrt(np.mean(harmonic ** 2))) / tonal_rms if tonal_rms > 0 else 1.0
    if not 1.0 <= makeup <= MAKEUP_MAX:
        print(f'  note: snap makeup {20 * np.log10(max(makeup, 1e-12)):+.2f} dB clamped to [0, +3] dB')
        makeup = min(max(makeup, 1.0), MAKEUP_MAX)
    tonal = tonal * makeup
    print(f'  snap makeup gain: {20 * np.log10(makeup):+.2f} dB')
    step('snap', t0)

    t0 = time.perf_counter()
    named = {name: sig * makeup for name, sig in render_layers_fn(res, key).items()}
    step('layers', t0)

    snapped_full = tonal + noise
    chroma = chroma_per_frame(res)

    t0 = time.perf_counter()
    nmf_l, nmf_W, nmf_H = nmf_layers_fn(
        snapped_full, sr, k=6, n_fft=NMF_N_FFT
    )
    centroids = spectral_centroids(nmf_W, sr, NMF_N_FFT)
    del nmf_W, nmf_H
    for stale in out_dir.glob('06_nmf_*.wav'):
        stale.unlink()
    step('nmf', t0)

    group: dict[str, np.ndarray] = {
        original_name: signal,
        '01_harmonic': harmonic,
        '01_noise': noise,
        '02_snapped_tonal': tonal,
        '02_snapped_full': snapped_full,
    }
    layers_pc: dict[int, np.ndarray] = {}
    for deg, pc, name in layer_names(key):
        group[f'03_layer_{deg}_{name}'] = named[name]
        layers_pc[pc] = named[name]
    group['03_layer_residual'] = named['residual']
    del named
    for i, (layer, centroid) in enumerate(zip(nmf_l, centroids), start=1):
        group[f'06_nmf_{i}_{round(centroid)}Hz'] = layer

    peak = max(float(np.max(np.abs(v))) for v in group.values())
    if peak > GROUP_PEAK_LIMIT:
        scale = GROUP_PEAK_LIMIT / peak
        print(f'  note: 00-03,06 group peak {peak:.3f} > {GROUP_PEAK_LIMIT}; '
              f'all files scaled by {scale:.4f}')
        group = {k: v * scale for k, v in group.items()}
    t0 = time.perf_counter()
    for name, v in group.items():
        write_wav(out_dir / f'{name}.wav', v, sr)
    step('write 00-03,06', t0)
    del group

    plain = GrainParams()
    harm = GrainParams(harmony_steps=(2, 4))

    t0 = time.perf_counter()
    clouds = {
        '04_cloud_inkey': cloud_layered(layers_pc, noise, sr, key, out_len, plain, args.seed),
        '04_cloud_naive': cloud_naive(signal, sr, key, out_len, plain, args.seed),
        '05_cloud_inkey_harmony': cloud_layered(layers_pc, noise, sr, key, out_len, harm, args.seed),
        '05_cloud_naive_harmony': cloud_naive(signal, sr, key, out_len, harm, args.seed),
        '07_cloud_whole_octave': cloud_whole_octave(
            snapped_full, sr, out_len, plain, args.seed
        ),
        '07_cloud_nmf': cloud_timbre_layers(
            nmf_l, sr, out_len, timbre_layer_params(6), args.seed
        ),
        '08_cloud_pitchaware': cloud_pitch_aware(
            snapped_full, chroma, res.hop, sr, key, out_len, plain, args.seed
        ),
        '08_cloud_pitchaware_harmony': cloud_pitch_aware(
            snapped_full, chroma, res.hop, sr, key, out_len, harm, args.seed
        ),
    }
    step('clouds', t0)
    del nmf_l

    t0 = time.perf_counter()
    tiles: dict[str, np.ndarray] = {}
    tiles['09_tiles_spread_50ms'] = tile_cloud(
        snapped_full, sr, key, TileParams(time_spread_s=0.05), args.seed, out_len
    )
    tiles['09_tiles_spread_300ms'] = tile_cloud(
        snapped_full, sr, key, TileParams(), args.seed, out_len
    )
    tiles['09_tiles_spread_full'] = tile_cloud(
        snapped_full, sr, key, TileParams(time_spread_s=-1.0), args.seed, out_len
    )
    tiles['10_tiles_octave_bands'] = tile_cloud(
        snapped_full, sr, key, TileParams(band_semitones=12), args.seed, out_len
    )
    tiles['11_tiles_gate_strong'] = tile_cloud(
        snapped_full, sr, key, TileParams(gate='strong', threshold_db=-15.0), args.seed, out_len
    )
    tiles['11_tiles_gate_weak'] = tile_cloud(
        snapped_full, sr, key, TileParams(gate='weak', threshold_db=-15.0), args.seed, out_len
    )
    tiles['12_tiles_inkey_moves'] = tile_cloud(
        snapped_full, sr, key,
        TileParams(degree_jitter=2, octave_prob=0.15), args.seed, out_len
    )
    tiles['12_tiles_random_phase'] = tile_cloud(
        snapped_full, sr, key, TileParams(phase='random'), args.seed, out_len
    )
    clouds.update(tiles)
    del tiles
    step('tiles', t0)

    t0 = time.perf_counter()
    normalize_clouds(clouds)
    stereo_sources = [
        ('00_original', original_stats),
        ('02_snapped_full', snapped_full),
        ('04_cloud_inkey', clouds['04_cloud_inkey']),
        ('07_cloud_whole_octave', clouds['07_cloud_whole_octave']),
        ('08_cloud_pitchaware', clouds['08_cloud_pitchaware']),
        ('09_tiles_spread_300ms', clouds['09_tiles_spread_300ms']),
        ('12_tiles_inkey_moves', clouds['12_tiles_inkey_moves']),
    ]
    stereo_rows = []
    for name, sig in stereo_sources:
        stats = stereo_stats(sig, sr)
        stereo_rows.append((name, stats['lr_corr'], stats['side_share'],
                            stats['neg_window_share']))
    stereo_table = format_stereo_table(stereo_rows)
    del stereo_sources
    for name, v in clouds.items():
        write_wav(out_dir / f'{name}.wav', v, sr)
    step('write 04-12', t0)
    del clouds, original_stats, data, signal, snapped_full, noise

    t0 = time.perf_counter()
    nmf_tonal = nmf_layers_fn(tonal, sr, k=6)[0]
    step('nmf tonal', t0)

    t0 = time.perf_counter()
    tonal_clouds = {
        'cloud_inkey_tonal': cloud_layered(layers_pc, None, sr, key, out_len, plain, args.seed),
        'cloud_naive_tonal': cloud_naive(harmonic, sr, key, out_len, plain, args.seed),
        'cloud_inkey_harmony_tonal': cloud_layered(layers_pc, None, sr, key, out_len, harm, args.seed),
        'cloud_naive_harmony_tonal': cloud_naive(harmonic, sr, key, out_len, harm, args.seed),
        'cloud_whole_octave_tonal': cloud_whole_octave(
            tonal, sr, out_len, plain, args.seed
        ),
        'cloud_nmf_tonal': cloud_timbre_layers(
            nmf_tonal, sr, out_len, timbre_layer_params(6), args.seed
        ),
        'cloud_pitchaware_tonal': cloud_pitch_aware(
            tonal, chroma, res.hop, sr, key, out_len, plain, args.seed
        ),
        'cloud_pitchaware_harmony_tonal': cloud_pitch_aware(
            tonal, chroma, res.hop, sr, key, out_len, harm, args.seed
        ),
        'tiles_spread300_tonal': tile_cloud(
            tonal, sr, key, TileParams(), args.seed, out_len
        ),
        'tiles_inkey_moves_tonal': tile_cloud(
            tonal, sr, key,
            TileParams(degree_jitter=2, octave_prob=0.15), args.seed, out_len
        ),
    }
    del nmf_tonal, layers_pc, chroma
    rows = []
    channel_rows = []

    def measure(name: str, sig: np.ndarray) -> None:
        # --mono keeps the old channel-mean measurement so its table stays comparable.
        probe = sig.mean(axis=1) if args.mono and sig.ndim == 2 else sig
        prof, med = pitch_class_profile(probe, sr)
        rows.append((name, out_of_key_ratio(prof, key),
                     dominant_out_of_key_ratio(probe, sr, key), med))
        if not args.mono and sig.ndim == 2:
            # Combined power can hide an off-key partial that sits in one channel only.
            per = [out_of_key_ratio(pitch_class_profile(sig[:, c], sr)[0], key) for c in (0, 1)]
            channel_rows.append(f'| {name} | {100 * per[0]:.2f} | {100 * per[1]:.2f} |')

    measure('original_harmonic', harmonic)
    measure('snapped_tonal', tonal)
    del harmonic, tonal
    for name in tuple(tonal_clouds):
        measure(name, tonal_clouds.pop(name))
    table = format_table(rows)
    if channel_rows:
        table += ('\n\n### 逐声道分音调外 %\n\n| name | L | R |\n|---|---:|---:|\n'
                  + '\n'.join(channel_rows))
    step('metrics', t0)

    stats = res.stats
    del res
    stats_text = '\n'.join(f'- {k}: {v:.4g}' if isinstance(v, float) else f'- {k}: {v}'
                           for k, v in stats.items())
    print('\n' + table + '\n\n## 立体声保留\n\n' + stereo_table
          + '\n\nsnap stats:\n' + stats_text)
    (out_dir / 'metrics.md').write_text(
        f'# Metrics ({args.key} {args.mode})\n\n{table}\n\n'
        f'## 立体声保留\n\n{stereo_table}\n\n## Snap stats\n\n{stats_text}\n',
        encoding='utf-8')

    print('\ntimings:')
    for name, dt in timings:
        print(f'  {name:<12s} {dt:7.2f}s')
    print(f'  {"total":<12s} {sum(dt for _, dt in timings):7.2f}s')
    print(f'output: {out_dir}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
