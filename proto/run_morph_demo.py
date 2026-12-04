"""Render the A/B probability morph: each grain or tile comes from slot A or slot B."""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parent))

from gss.keydetect import align_shift, align_to_key, detect_key  # noqa: E402
from gss.measure import out_of_key_ratio, pitch_class_profile  # noqa: E402
from gss.nmf import nmf_layers_stereo  # noqa: E402
from gss.scale import Key, parse_key  # noqa: E402
from gss.shape import ShapeProgram, shape_render  # noqa: E402
from run_shape_demo import normalize_gains, write_wav  # noqa: E402

NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']


def key_name(key: Key) -> str:
    return f'{NAMES[key.root_pc]} {key.mode}'


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    script_dir = Path(__file__).resolve().parent
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--a', default=str(script_dir / 'out_stereo' / '02_snapped_full.wav'),
                    help='slot A (already snapped to the target key)')
    ap.add_argument('--b', default=r'E:\01 Sample\我的\sample\melody\Cmaj arp.wav',
                    help='slot B (raw; detected and aligned here)')
    ap.add_argument('--key', default='A')
    ap.add_argument('--mode', default='major')
    ap.add_argument('--b-key', default='C',
                    help="key set by hand for slot B, e.g. 'C'; 'auto' = detection only")
    ap.add_argument('--b-mode', default='major', help='mode of --b-key')
    ap.add_argument('--align', default='relative', choices=('relative', 'tonic', 'none'),
                    help='how slot B is aligned to the target key')
    ap.add_argument('--out', default=str(script_dir / 'out_stereo' / 'morph_demo'))
    ap.add_argument('--seed', type=int, default=7)
    ap.add_argument('--start', type=float, default=4.0)
    ap.add_argument('--seconds', type=float, default=20.0)
    return ap.parse_args(argv)


def ramp(seconds: float):
    """Probability of B rising from 0 to 1 over the render."""
    return lambda t, x: np.clip(np.asarray(t) / seconds, 0.0, 1.0)


def constant(p: float):
    return lambda t, x: np.full(np.shape(t), p)


def b_share_over_time(y: np.ndarray, only_a: np.ndarray, only_b: np.ndarray, sr: int) -> list[float]:
    """Per second, fit the power spectrum as a mix of the A-only and B-only spectra."""
    edges = 60.0 * 2.0 ** (np.arange(0, 49) / 6.0)

    def bands(x: np.ndarray) -> np.ndarray:
        spec = np.abs(np.fft.rfft(x.sum(axis=1) * np.hanning(len(x)))) ** 2
        f = np.fft.rfftfreq(len(x), 1 / sr)
        return np.array([spec[(f >= a) & (f < b)].sum() for a, b in zip(edges[:-1], edges[1:])])

    sa, sb = bands(only_a), bands(only_b)
    sa, sb = sa / sa.sum(), sb / sb.sum()
    shares = []
    for i in range(len(y) // sr):
        target = bands(y[i * sr:(i + 1) * sr])
        target = target / target.sum()
        best = min(np.linspace(0, 1, 101), key=lambda w: np.sum(
            (np.log(target + 1e-9) - np.log((1 - w) * sa + w * sb + 1e-9)) ** 2))
        shares.append(float(best))
    return shares


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    key = parse_key(args.key, args.mode)
    timings: list[tuple[str, float]] = []

    def step(name: str, t0: float) -> None:
        timings.append((name, time.perf_counter() - t0))
        print(f'[{timings[-1][1]:7.2f}s] {name}', flush=True)

    t0 = time.perf_counter()
    a, sr = sf.read(args.a, dtype='float64', always_2d=True)
    b_raw, sr_b = sf.read(args.b, dtype='float64', always_2d=True)
    if sr_b != sr:
        raise SystemExit('the prototype expects both slots at the same sample rate')
    # Mono counts as left = right; more than two channels: the first two.
    a, b_raw = (np.repeat(x, 2, axis=1) if x.shape[1] == 1 else x[:, :2] for x in (a, b_raw))
    # Match slot B's level to slot A at load, so a morph changes timbre, not loudness.
    rms_a, rms_b = (float(np.sqrt(np.mean(x ** 2))) for x in (a, b_raw))
    b_gain = rms_a / rms_b if rms_a > 0.0 and rms_b > 0.0 else 1.0
    b_raw = b_raw * b_gain
    guess = detect_key(b_raw, sr)
    # Key source: set by hand > confident detection > none (no shift, snap directly).
    if args.b_key and args.b_key != 'auto':
        b_key, key_source = parse_key(args.b_key, args.b_mode), 'set by hand'
    elif guess.confident:
        b_key, key_source = guess.key, 'detected'
    else:
        b_key, key_source = None, 'not detected'
    b_aligned = align_to_key(b_raw, sr, b_key, key, args.align)
    manual_c = align_to_key(b_raw, sr, Key(0, 'major'), key)
    step('detect and align B', t0)

    t0 = time.perf_counter()
    modern_a = nmf_layers_stereo(a, sr, k=6)[0]
    modern_b = nmf_layers_stereo(b_aligned, sr, k=6)[0]
    step('nmf', t0)

    n = int(args.seconds * sr)
    half = n // 2
    prog = ShapeProgram(start_s=args.start, speed=1.0, spray_s=0.15, transient_protect=1.0)
    frac = args.start / (len(a) / sr)
    b_start = frac * len(b_raw) / sr
    renders: dict[str, np.ndarray] = {}

    def seg(x: np.ndarray, start_s: float, length: int) -> np.ndarray:
        i = int(start_s * sr)
        return x[i:i + length]

    renders['S1_A_原素材'] = seg(a, args.start, n)
    renders['S2_B_原样'] = seg(b_raw, b_start, n)
    renders['S3_B_对齐后_默认'] = seg(b_aligned, b_start, n)
    renders['S4_B_对齐后_手动按C大调'] = seg(manual_c, b_start, n)

    def render(name, layers_a, layers_b, s, prob, length):
        t1 = time.perf_counter()
        renders[name] = shape_render(layers_a, sr, key, s, prog, args.seed, length,
                                     morph_layers=layers_b, morph_prob=prob)
        step(name, t1)

    classic_a, classic_b = [a], [b_aligned]
    render('M0_modern_只有A', modern_a, modern_b, 0.5, constant(0.0), n)
    render('M0_modern_只有B', modern_a, modern_b, 0.5, constant(1.0), n)
    render('M1_modern_渐变A到B_形状050', modern_a, modern_b, 0.5, ramp(args.seconds), n)
    render('M2_modern_渐变A到B_形状015', modern_a, modern_b, 0.15, ramp(args.seconds), n)
    render('M3_modern_渐变A到B_形状085', modern_a, modern_b, 0.85, ramp(args.seconds), n)
    render('C1_classic_渐变A到B_形状050', classic_a, classic_b, 0.5, ramp(args.seconds), n)
    # Volume crossfade between the A-only and B-only clouds, for comparison.
    w = np.linspace(0.0, 1.0, n)[:, None]
    renders['X1_对比_音量交叉淡化'] = (renders['M0_modern_只有A'] * np.cos(w * np.pi / 2)
                                + renders['M0_modern_只有B'] * np.sin(w * np.pi / 2))
    render('M4_modern_各一半', modern_a, modern_b, 0.5, constant(0.5), half)
    dark_a = [constant(0.0)] * 3 + [constant(1.0)] * 3
    render('M5_modern_暗层取A_亮层取B', modern_a, modern_b, 0.5, dark_a, half)
    render('M6_modern_暗层取B_亮层取A', modern_a, modern_b, 0.5, dark_a[::-1], half)
    low_a = lambda t, x: np.full(np.shape(t), float(np.clip((x - 0.4) / 0.2, 0.0, 1.0)))
    render('C2_classic_低频取A_高频取B', classic_a, classic_b, 0.8, low_a, half)

    t0 = time.perf_counter()
    lines = ['# A/B morph demo', '',
             f'- Target key: `{key_name(key)}`; A: `{args.a}`; B: `{args.b}`',
             f'- B detected: `{key_name(guess.key)}` r = {guess.r:.2f} '
             f'(runner-up `{key_name(guess.runner_up)}` {guess.runner_up_r:.2f}); '
             f'confident: {guess.confident}',
             f'- B key used: ' + ('none' if b_key is None else f'`{key_name(b_key)}`')
             + f' ({key_source}); alignment: '
             + ('no shift, snap directly' if b_key is None else
                f'{args.align}, shift {align_shift(b_key, key, args.align):+d} semitones, then snap'),
             f'- Slot B gain at load: {20 * np.log10(b_gain):+.1f} dB (matched to A)',
             f'- Manual reference: C major shift {align_shift(Key(0, "major"), key):+d} semitones',
             f'- Program: start {args.start} s in A (= {b_start:.2f} s in B, same percentage), '
             'speed 1, spray 0.15 s, transient protection 100%', '']
    lines += ['## Out-of-key partial share', '', '| file | % |', '|---|---:|']
    for name in ('S1_A_原素材', 'S2_B_原样', 'S3_B_对齐后_默认', 'S4_B_对齐后_手动按C大调'):
        prof, _ = pitch_class_profile(renders[name], sr)
        lines.append(f'| {name} | {100 * out_of_key_ratio(prof, key):.1f} |')
    lines += ['', '## Share of B over time (per second, fitted from spectra)', '']
    only_a, only_b = renders['M0_modern_只有A'], renders['M0_modern_只有B']
    for name in ('M1_modern_渐变A到B_形状050', 'X1_对比_音量交叉淡化'):
        shares = b_share_over_time(renders[name], only_a, only_b, sr)
        lines.append(f'- {name}: ' + ' '.join(f'{v:.2f}' for v in shares))
    lines += ['', '## Level per second (dB re. first second)', '']
    for name in ('M1_modern_渐变A到B_形状050', 'M2_modern_渐变A到B_形状015',
                 'M3_modern_渐变A到B_形状085', 'C1_classic_渐变A到B_形状050'):
        y = renders[name]
        rms = [np.sqrt(np.mean(y[i * sr:(i + 1) * sr] ** 2)) for i in range(len(y) // sr)]
        lines.append(f'- {name}: ' + ' '.join(f'{20 * np.log10(r / rms[0]):+.1f}' for r in rms))
    step('metrics', t0)

    levels = {name: (float(np.sqrt(np.mean(y ** 2))), float(np.max(np.abs(y))))
              for name, y in renders.items()}
    gains, target, _ = normalize_gains(levels)
    for name, y in renders.items():
        write_wav(out_dir / f'{name}.wav', y * gains[name], sr)
    lines += ['', f'- All files share one RMS level ({20 * np.log10(target):.1f} dBFS).', '',
              '## Timings', ''] + [f'- {name}: {sec:.1f} s' for name, sec in timings]
    (out_dir / 'metrics.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(f'wrote {len(renders)} files to {out_dir}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
