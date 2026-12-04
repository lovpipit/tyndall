"""Render fixed and swept grain-shape comparisons for modern and classic layers."""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parent))

from gss.measure import stereo_stats  # noqa: E402
from gss.nmf import nmf_layers_stereo  # noqa: E402
from gss.scale import parse_key  # noqa: E402
from gss.shape import ShapeProgram, shape_render, shape_sweep  # noqa: E402

TARGET_RMS = 10.0 ** (-20.0 / 20.0)
PEAK_LIMIT = 0.99

MetricRow = tuple[str, float, float, float, float, float]


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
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
        default=str(script_dir / 'out_stereo' / 'shape_demo'),
        help='output folder',
    )
    ap.add_argument('--seed', type=int, default=7)
    ap.add_argument('--layers', type=int, default=6, help='NMF layer count')
    ap.add_argument('--fixed-seconds', type=float, default=20.0)
    ap.add_argument('--sweep-seconds', type=float, default=30.0)
    args = ap.parse_args(argv)
    if args.layers < 1:
        ap.error('--layers must be at least 1')
    if args.fixed_seconds <= 0.0:
        ap.error('--fixed-seconds must be positive')
    if args.sweep_seconds <= 0.0:
        ap.error('--sweep-seconds must be positive')
    return args


def write_wav(path: Path, data: np.ndarray, sr: int) -> None:
    sf.write(str(path), np.asarray(data, dtype=np.float32), sr, subtype='FLOAT')


def env_10ms(signal: np.ndarray, sr: int) -> np.ndarray:
    """Return joint-channel RMS values for non-overlapping 10 ms frames."""
    x = np.asarray(signal, dtype=np.float64)
    if x.ndim == 1:
        x = x[:, None]
    if x.ndim != 2:
        raise ValueError('signal must be one- or two-dimensional audio')
    if len(x) == 0:
        return np.empty(0, dtype=np.float64)
    frame = max(1, round(0.01 * sr))
    full_frames, remainder = divmod(len(x), frame)
    envelope = np.empty(full_frames + bool(remainder), dtype=np.float64)
    if full_frames:
        framed = x[:full_frames * frame].reshape(full_frames, frame, x.shape[1])
        power = np.einsum('ijk,ijk->i', framed, framed, dtype=np.float64)
        envelope[:full_frames] = np.sqrt(power / (frame * x.shape[1]))
    if remainder:
        tail = x[full_frames * frame:]
        power = np.einsum('ij,ij->', tail, tail, dtype=np.float64)
        envelope[-1] = np.sqrt(power / tail.size)
    return envelope


def pearson(a: np.ndarray, b: np.ndarray) -> float:
    """Return Pearson correlation, or zero when either input has no variance."""
    x = np.asarray(a, dtype=np.float64).reshape(-1)
    y = np.asarray(b, dtype=np.float64).reshape(-1)
    if x.size == 0 or x.shape != y.shape:
        return 0.0
    x_centered = x - x.mean()
    y_centered = y - y.mean()
    x_power = float(np.dot(x_centered, x_centered))
    y_power = float(np.dot(y_centered, y_centered))
    if x_power <= 0.0 or y_power <= 0.0:
        return 0.0
    return float(np.clip(
        np.dot(x_centered, y_centered) / np.sqrt(x_power * y_power),
        -1.0,
        1.0,
    ))


def normalize_gains(
    levels: dict[str, tuple[float, float]],
    target: float = TARGET_RMS,
    peak_limit: float = PEAK_LIMIT,
) -> tuple[dict[str, float], float, str | None]:
    """Return per-file gains at one RMS target that respects a common peak cap."""
    common_target = target
    limiting_name: str | None = None
    for name, (rms, peak) in levels.items():
        if rms > 0.0 and peak > 0.0:
            safe_target = peak_limit * rms / peak
            if safe_target < common_target:
                common_target = safe_target
                limiting_name = name
    gains = {
        name: common_target / rms if rms > 0.0 else 1.0
        for name, (rms, _peak) in levels.items()
    }
    return gains, common_target, limiting_name


def format_metrics_table(rows: list[MetricRow]) -> str:
    """Format shape-demo measurements as a Markdown table."""
    lines = [
        '| name | lr_corr | side_share | neg_window_share | env_corr | graininess |',
        '|---|---:|---:|---:|---:|---:|',
    ]
    for name, lr_corr, side_share, negative, env_corr, graininess in rows:
        lines.append(
            f'| {name} | {lr_corr:.3f} | {side_share:.3f} | '
            f'{negative:.3f} | {env_corr:.3f} | {graininess:.3f} |'
        )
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
    source_env = env_10ms(x, sr)
    env_frame = max(1, round(0.01 * sr))
    source_env_times = (np.arange(len(source_env)) + 0.5) * env_frame / sr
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

    audio: dict[str, np.ndarray] = {}
    levels: dict[str, tuple[float, float]] = {}
    metrics: dict[str, MetricRow] = {}

    def record(
        name: str,
        signal: np.ndarray,
        start_s: float,
        speed: float,
        *,
        reference: bool = False,
    ) -> None:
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
        own_env = env_10ms(sig, sr)
        if reference:
            env_corr = 1.0
        elif len(source_env):
            output_times = (np.arange(len(own_env)) + 0.5) * env_frame / sr
            source_times = np.clip(
                start_s + speed * output_times,
                0.0,
                len(x) / sr,
            )
            trajectory_env = np.interp(
                source_times,
                source_env_times,
                source_env,
            )
            env_corr = pearson(own_env, trajectory_env)
        else:
            env_corr = 0.0
        env_mean = float(own_env.mean()) if len(own_env) else 0.0
        graininess = float(own_env.std() / env_mean) if env_mean > 0.0 else 0.0
        stats = stereo_stats(sig, sr)
        metrics[name] = (
            name,
            stats['lr_corr'],
            stats['side_share'],
            stats['neg_window_share'],
            env_corr,
            graininess,
        )
        levels[name] = (rms, peak)
        audio[name] = sig.astype(np.float32, copy=True)

    fixed_prog = ShapeProgram(start_s=4.0, speed=1.0, spray_s=0.15)
    fixed_len = round(args.fixed_seconds * sr)
    fixed_points = (0.0, 0.25, 0.5, 0.75, 1.0)
    modern_fixed_names: list[str] = []
    classic_fixed_names: list[str] = []

    for s in fixed_points:
        name = f'modern_s{round(s * 100):03d}'
        modern_fixed_names.append(name)
        t0 = time.perf_counter()
        rendered = shape_render(
            modern_layers, sr, key, s, fixed_prog, args.seed, fixed_len
        )
        record(name, rendered, fixed_prog.start_s, fixed_prog.speed)
        del rendered
        step(name, t0)

    for s in fixed_points:
        name = f'classic_s{round(s * 100):03d}'
        classic_fixed_names.append(name)
        t0 = time.perf_counter()
        rendered = shape_render(
            classic_layers, sr, key, s, fixed_prog, args.seed, fixed_len
        )
        record(name, rendered, fixed_prog.start_s, fixed_prog.speed)
        del rendered
        step(name, t0)

    sweep_prog = ShapeProgram(start_s=2.0, speed=0.8, spray_s=0.15)
    sweep_len = round(args.sweep_seconds * sr)
    s_points = np.linspace(0.0, 1.0, 9)

    modern_sweep_name = 'modern_sweep_0to1'
    t0 = time.perf_counter()
    rendered = shape_sweep(
        modern_layers, sr, key, s_points, sweep_prog, args.seed, sweep_len
    )
    record(
        modern_sweep_name,
        rendered,
        sweep_prog.start_s,
        sweep_prog.speed,
    )
    del rendered, modern_layers
    step(modern_sweep_name, t0)

    classic_sweep_name = 'classic_sweep_0to1'
    t0 = time.perf_counter()
    rendered = shape_sweep(
        classic_layers, sr, key, s_points, sweep_prog, args.seed, sweep_len
    )
    record(
        classic_sweep_name,
        rendered,
        sweep_prog.start_s,
        sweep_prog.speed,
    )
    del rendered, classic_layers
    step(classic_sweep_name, t0)

    reference_name = 'S0_source_4-24s'
    t0 = time.perf_counter()
    start = 4 * sr
    stop = min(24 * sr, len(x))
    reference = x if len(x) <= start else x[start:stop]
    record(reference_name, reference, 4.0, 1.0, reference=True)
    del reference
    step('reference', t0)

    gains, common_target, limiting_name = normalize_gains(levels)
    if limiting_name is not None:
        print(f'  note: {limiting_name}.wav limits the common level')
    print(f'  final common level: {20.0 * np.log10(common_target):.1f} dBFS RMS')

    t0 = time.perf_counter()
    for name, signal in audio.items():
        scaled = signal * np.float32(gains[name])
        write_wav(out_dir / f'{name}.wav', scaled, sr)
        del scaled
    step('write', t0)
    del audio, gains, levels, source_env, source_env_times, x

    row_order = [
        reference_name,
        *modern_fixed_names,
        *classic_fixed_names,
        modern_sweep_name,
        classic_sweep_name,
    ]
    t0 = time.perf_counter()
    table = format_metrics_table([metrics[name] for name in row_order])
    del metrics
    step('metrics', t0)

    total = sum(dt for _, dt in timings)
    timing_text = '\n'.join(f'- {name}: {dt:.2f} s' for name, dt in timings)
    timing_text += f'\n- total: {total:.2f} s'
    report = (
        '# Shape demo metrics\n\n'
        f'- Key: `{args.key} {args.mode}`\n'
        f'- Seed: `{args.seed}`\n'
        f'- Input: `{args.input}`\n'
        '- env_corr: Pearson correlation of the 10 ms RMS envelope with the source read '
        'along the same playhead path (start + speed * t).\n'
        "- graininess: std / mean of the file's own 10 ms RMS envelope.\n"
        '- All files share one RMS level.\n\n'
        f'{table}\n\n'
        f'## Timings\n\n{timing_text}\n'
    )
    (out_dir / 'metrics.md').write_text(report, encoding='utf-8')

    print('\n' + table)
    print('\ntimings:')
    for name, dt in timings:
        print(f'  {name:<24s} {dt:7.2f}s')
    print(f'  {"total":<24s} {total:7.2f}s')
    print(f'output: {out_dir}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
