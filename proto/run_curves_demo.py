"""Render per-layer playhead curve comparisons for modern and classic layers."""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parent))

from gss.curves import (  # noqa: E402
    Curve,
    PlayheadCurves,
    band_controls,
)
from gss.measure import (  # noqa: E402
    READ_OFFSET_BANDS,
    ReadOffsetTrack,
    band_envelope,
    envelope_rate,
    stereo_stats,
    track_read_offsets,
)
from gss.nmf import nmf_layers_stereo  # noqa: E402
from gss.scale import parse_key  # noqa: E402
from gss.shape import (  # noqa: E402
    ShapeProgram,
    effective_band_values,
    shape_render,
)
from run_shape_demo import (  # noqa: E402
    PEAK_LIMIT,
    TARGET_RMS,
    normalize_gains,
    write_wav,
)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    """Parse command-line arguments."""
    script_dir = Path(__file__).resolve().parent
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        '--input',
        default=str(script_dir / 'out_stereo' / '02_snapped_full.wav'),
        help='input audio file',
    )
    ap.add_argument('--key', default='A', help='tonic, e.g. A, C#, Bb')
    ap.add_argument('--mode', default='major')
    ap.add_argument(
        '--out',
        default=str(script_dir / 'out_stereo' / 'curves_demo'),
        help='output folder',
    )
    ap.add_argument('--seed', type=int, default=7)
    ap.add_argument('--layers', type=int, default=6, help='NMF layer count')
    ap.add_argument('--seconds', type=float, default=20.0)
    ap.add_argument('--shape', type=float, default=0.8, help='grain shape')
    ap.add_argument('--start', type=float, default=4.0, help='playhead start in seconds')
    ap.add_argument(
        '--window',
        type=float,
        default=3.0,
        help='read-offset tracking window in seconds',
    )
    args = ap.parse_args(argv)
    if args.layers < 1:
        ap.error('--layers must be at least 1')
    if args.seconds <= 0.0:
        ap.error('--seconds must be positive')
    if not 0.0 <= args.shape <= 1.0:
        ap.error('--shape must be within [0, 1]')
    if args.start <= 0.0:
        ap.error('--start must be positive')
    if not args.window > 0.0:
        ap.error('--window must be positive')
    return args


def format_stereo_table(rows: list[tuple[str, float, float, float]]) -> str:
    """Format stereo measurements as a Markdown table."""
    lines = [
        '| name | lr_corr | side_share | neg_window_share |',
        '|---|---:|---:|---:|',
    ]
    for name, lr_corr, side_share, negative in rows:
        lines.append(
            f'| {name} | {lr_corr:.3f} | {side_share:.3f} | '
            f'{negative:.3f} |'
        )
    return '\n'.join(lines)


def format_read_offsets_table(
    rows: list[tuple[str, list[tuple[float, float]]]],
) -> str:
    """Format measured and expected source read offsets."""
    band_labels = tuple(f'{lo:g}-{hi:g}' for lo, hi in READ_OFFSET_BANDS)
    columns = [
        column
        for label in band_labels
        for column in (f'read_{label}_s', f'exp_{label}_s')
    ]
    lines = [
        f'| name | {" | ".join(columns)} | flags |',
        '|---|' + '---:|' * len(columns) + '---|',
    ]
    for name, values in rows:
        flags = [
            label
            for label, (read, expected) in zip(band_labels, values)
            if np.isnan(read)
            or np.isnan(expected)
            or abs(read - expected) > 0.25
        ]
        cells = ' | '.join(
            f'{value:.3f}' for pair in values for value in pair
        )
        lines.append(f'| {name} | {cells} | {";".join(flags) or "ok"} |')
    return '\n'.join(lines)


def main(argv: list[str] | None = None) -> int:
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(errors='replace')
    args = parse_args(argv)
    key = parse_key(args.key, args.mode)
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    timings: list[tuple[str, float]] = []

    def step(name: str, t0: float) -> None:
        timings.append((name, time.perf_counter() - t0))
        print(f'[{timings[-1][1]:7.2f}s] {name}')

    print('=== Per-layer playhead curves demo ===')
    t0 = time.perf_counter()
    data, sr = sf.read(args.input, dtype='float64', always_2d=True)
    if data.shape[1] == 1:
        print('  note: mono input duplicated to two channels')
        x = np.repeat(data, 2, axis=1)
        del data
    elif data.shape[1] > 2:
        print(f'  note: input has {data.shape[1]} channels; using the first two')
        x = np.ascontiguousarray(data[:, :2])
        del data
    else:
        x = data
    print(
        f'input: {args.input}  sr={sr}  {len(x) / sr:.2f}s  '
        f'key={args.key} {args.mode}'
    )
    step('read', t0)

    t0 = time.perf_counter()
    modern_layers, W, H = nmf_layers_stereo(x, sr, k=args.layers)
    del W, H
    classic_layers = [x]
    step('nmf', t0)

    program = ShapeProgram(start_s=args.start, speed=1.0, spray_s=0.15)
    out_len = round(args.seconds * sr)
    scenarios = {
        'P0_flat': PlayheadCurves(),
        'P1_offset_tilt': PlayheadCurves(offset=Curve(tilt=0.75)),
        'P2_freeze_low': PlayheadCurves(freeze=Curve(tilt=-1.0, bend=0.0)),
        'P3_speed_tilt': PlayheadCurves(speed=Curve(tilt=0.5)),
        'P4_spray_tilt': PlayheadCurves(spray=Curve(tilt=1.0)),
    }
    legends = {
        'P0_flat': 'flat playhead controls (baseline)',
        'P1_offset_tilt': (
            'highs / bright layers are heard about 1.5 s later and lows / dark '
            'layers about 1.5 s earlier '
            '(高频 / 亮层晚约 1.5 秒发声，低频 / 暗层早约 1.5 秒)'
        ),
        'P2_freeze_low': 'low half frozen into a drone',
        'P3_speed_tilt': 'lows run at 0.5x; highs run at 2x',
        'P4_spray_tilt': 'lows are steady (0.25x spray); highs are very scattered (4x)',
    }

    audio: dict[str, np.ndarray] = {}
    levels: dict[str, tuple[float, float]] = {}
    stereo_metrics: dict[str, dict[str, float]] = {}

    def record(name: str, signal: np.ndarray) -> None:
        sig = np.asarray(signal, dtype=np.float64)
        if sig.ndim != 2 or sig.shape[1] != 2:
            raise ValueError(f'{name} must have shape (n, 2)')
        if sig.size:
            energy = float(np.einsum('ij,ij->', sig, sig, dtype=np.float64))
            rms = float(np.sqrt(energy / sig.size))
            peak = float(np.max(np.abs(sig)))
        else:
            rms = 0.0
            peak = 0.0
        stereo_metrics[name] = stereo_stats(sig, sr)
        levels[name] = (rms, peak)
        audio[name] = sig.astype(np.float32, copy=True)

    scenario_names: list[str] = []
    for scenario, curves in scenarios.items():
        print(f'  {scenario}: {legends[scenario]}')
        modern_name = f'modern_{scenario}'
        t0 = time.perf_counter()
        rendered = shape_render(
            modern_layers,
            sr,
            key,
            args.shape,
            program,
            args.seed,
            out_len,
            layer_curves=curves,
        )
        record(modern_name, rendered)
        del rendered
        step(modern_name, t0)

        classic_name = f'classic_{scenario}'
        t0 = time.perf_counter()
        rendered = shape_render(
            classic_layers,
            sr,
            key,
            args.shape,
            program,
            args.seed,
            out_len,
            curves=curves,
        )
        record(classic_name, rendered)
        del rendered
        step(classic_name, t0)
        scenario_names.extend((modern_name, classic_name))

    shape_names: list[str] = []
    p1_curves = scenarios['P1_offset_tilt']
    for shape in (0.0, 0.4, 1.0):
        name = f'classic_P1_shape{round(shape * 100):03d}'
        shape_names.append(name)
        t0 = time.perf_counter()
        rendered = shape_render(
            classic_layers,
            sr,
            key,
            shape,
            program,
            args.seed,
            out_len,
            curves=p1_curves,
        )
        record(name, rendered)
        del rendered
        step(name, t0)

    reference_name = (
        f'S0_source_{args.start:g}-{args.start + args.seconds:g}s'
    )
    t0 = time.perf_counter()
    start = round(args.start * sr)
    stop = min(round((args.start + args.seconds) * sr), len(x))
    reference = x if len(x) <= start else x[start:stop]
    record(reference_name, reference)
    del reference
    step('reference', t0)

    gains, common_target, limiting_name = normalize_gains(
        levels,
        target=TARGET_RMS,
        peak_limit=PEAK_LIMIT,
    )
    if limiting_name is not None:
        print(f'  note: {limiting_name}.wav limits the common level')
    print(f'  final common level: {20.0 * np.log10(common_target):.1f} dBFS RMS')

    t0 = time.perf_counter()
    for name, signal in audio.items():
        scaled = signal * np.float32(gains[name])
        write_wav(out_dir / f'{name}.wav', scaled, sr)
        del scaled
    step('write', t0)
    del gains, levels

    row_order = [reference_name, *scenario_names, *shape_names]
    read_order = [
        'modern_P0_flat',
        'classic_P0_flat',
        'modern_P1_offset_tilt',
        'classic_P1_offset_tilt',
        'modern_P3_speed_tilt',
        'classic_P3_speed_tilt',
        *shape_names,
    ]

    t0 = time.perf_counter()
    rate = envelope_rate(sr)
    source_band_envelopes = {
        band: band_envelope(x, sr, *band) for band in READ_OFFSET_BANDS
    }
    modern_band_weights: dict[tuple[float, float], np.ndarray] = {}
    for band in READ_OFFSET_BANDS:
        powers = []
        for layer in modern_layers:
            layer_envelope = band_envelope(layer, sr, *band)
            powers.append(float(np.mean(layer_envelope * layer_envelope)))
            del layer_envelope
        band_powers = np.asarray(powers, dtype=np.float64)
        total_power = float(np.sum(band_powers))
        if total_power == 0.0:
            modern_band_weights[band] = np.full(
                len(modern_layers), 1.0 / len(modern_layers), dtype=np.float64
            )
        else:
            modern_band_weights[band] = band_powers / total_power

    layer_positions = (
        np.arange(len(modern_layers), dtype=np.float64)
        / (len(modern_layers) - 1)
        if len(modern_layers) > 1
        else np.zeros(1, dtype=np.float64)
    )
    classic_shapes = {
        'classic_P0_flat': args.shape,
        'classic_P1_offset_tilt': args.shape,
        'classic_P3_speed_tilt': args.shape,
        'classic_P1_shape000': 0.0,
        'classic_P1_shape040': 0.4,
        'classic_P1_shape100': 1.0,
    }
    read_metrics: dict[str, list[tuple[float, float]]] = {}
    p1_classic_offsets: list[float] = []

    for name in read_order:
        is_modern = name.startswith('modern_')
        if is_modern:
            scenario = name.removeprefix('modern_')
            curves = scenarios[scenario]
        elif name in shape_names:
            curves = p1_curves
        else:
            scenario = name.removeprefix('classic_')
            curves = scenarios[scenario]

        values: list[tuple[float, float]] = []
        for band in READ_OFFSET_BANDS:
            if is_modern:
                weights = modern_band_weights[band]
                offsets = np.asarray(
                    [band_controls(curves, float(x_value))[0]
                     for x_value in layer_positions],
                    dtype=np.float64,
                )
                speed_multipliers = np.asarray(
                    [band_controls(curves, float(x_value))[1]
                     for x_value in layer_positions],
                    dtype=np.float64,
                )
                offset_s = float(weights @ offsets)
                speed_mult = float(weights @ speed_multipliers)
            else:
                freqs = np.geomspace(band[0], band[1], 9)
                shape = classic_shapes[name]
                offset_s = float(np.mean(effective_band_values(
                    lambda x_value: band_controls(curves, x_value)[0],
                    shape,
                    sr,
                    key,
                    freqs,
                )))
                speed_mult = float(np.mean(effective_band_values(
                    lambda x_value: band_controls(curves, x_value)[1],
                    shape,
                    sr,
                    key,
                    freqs,
                )))

            def expected_s(
                time_s: float,
                offset: float = offset_s,
                multiplier: float = speed_mult,
            ) -> float:
                return offset + program.speed * (multiplier - 1.0) * time_s

            output_envelope = band_envelope(audio[name], sr, *band)
            track: ReadOffsetTrack = track_read_offsets(
                output_envelope,
                source_band_envelopes[band],
                rate,
                start_s=args.start,
                speed=program.speed,
                window_s=args.window,
                search_s=2.5,
                expected_s=expected_s,
                rel_speed=speed_mult,
            )
            if track.times_s.size:
                expected_values = np.asarray(
                    [expected_s(float(value)) for value in track.times_s],
                    dtype=np.float64,
                )
                expected = float(np.median(expected_values))
            else:
                expected = float('nan')
            values.append((track.median_offset_s, expected))
            if name == 'classic_P1_offset_tilt':
                p1_classic_offsets.append(offset_s)
            del output_envelope, track
        read_metrics[name] = values
    step('read offsets', t0)

    del source_band_envelopes, modern_band_weights
    del modern_layers, classic_layers, audio, x

    t0 = time.perf_counter()
    stereo_table = format_stereo_table([
        (
            name,
            stereo_metrics[name]['lr_corr'],
            stereo_metrics[name]['side_share'],
            stereo_metrics[name]['neg_window_share'],
        )
        for name in row_order
    ])
    read_table = format_read_offsets_table(
        [(name, read_metrics[name]) for name in read_order]
    )
    band_labels = tuple(f'{lo:g}-{hi:g}' for lo, hi in READ_OFFSET_BANDS)
    analytic_offsets = ', '.join(
        f'{label} Hz: {offset:+.3f} s'
        for label, offset in zip(band_labels, p1_classic_offsets)
    )
    expectation = (
        f'P1 Classic analytic source offsets at the run\'s shape '
        f'(s={args.shape:g}) are {analytic_offsets}. For P1, read < 0 for the '
        'high band means it is heard later, while read > 0 for the low band means '
        'it is heard earlier. The vertical shape (s=0) reads the curve at one '
        'centre (x = 0.5), so its offsets should be near 0. Wider-band (smaller s) '
        'rows are expected to show weaker / split offsets because each frequency '
        'is shared between overlapping bands.'
    )
    read_definition = (
        f'`read` = median over {args.window:g} s windows of the source offset '
        '(seconds, relative to the main playhead path `start + speed*t`) whose band '
        'envelope best matches the output band envelope, searched within +-2.5 s; '
        'positive = the band reads LATER in the source (heard earlier), negative = '
        'reads EARLIER (heard later). `exp` is the analytic expectation (median of '
        'the per-window expectation, same windows).'
    )
    del stereo_metrics, read_metrics
    step('metrics', t0)

    total = sum(dt for _, dt in timings)
    timing_text = '\n'.join(f'- {name}: {dt:.2f} s' for name, dt in timings)
    timing_text += f'\n- total: {total:.2f} s'
    report = (
        '# Curves demo metrics\n\n'
        f'- Key: `{args.key} {args.mode}`\n'
        f'- Seed: `{args.seed}`\n'
        f'- Input: `{args.input}`\n'
        f'- Shape: `{args.shape}`\n'
        '- All files share one RMS level.\n\n'
        '## Stereo\n\n'
        'lr_corr, side_share, and neg_window_share describe stereo behavior.\n\n'
        f'{stereo_table}\n\n'
        f'## Read offsets\n\n{read_definition}\n\n{read_table}\n\n'
        f'{expectation}\n\n'
        f'## Timings\n\n{timing_text}\n'
    )
    (out_dir / 'metrics.md').write_text(report, encoding='utf-8')

    print('\nStereo')
    print(stereo_table)
    print('\nRead offsets')
    print(read_definition)
    print(read_table)
    print('\n' + expectation)
    print('\ntimings:')
    for name, dt in timings:
        print(f'  {name:<28s} {dt:7.2f}s')
    print(f'  {"total":<28s} {total:7.2f}s')
    print(f'output: {out_dir}')
    print(f'wrote {len(row_order)} WAV files and {out_dir / "metrics.md"}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
