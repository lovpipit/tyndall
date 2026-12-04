"""Render retune speed and noise / transient snap strength comparisons (stage 1, item 5)."""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.ndimage import median_filter

sys.path.insert(0, str(Path(__file__).resolve().parent))

from gss.keydetect import TRANSIENT_FFT, _snap_part, align_to_key, detect_key  # noqa: E402
from gss.measure import out_of_key_ratio, pitch_class_profile  # noqa: E402
from gss.scale import parse_key  # noqa: E402
from gss.snap import SnapConfig  # noqa: E402
from gss.transient import split_three  # noqa: E402
from run_shape_demo import normalize_gains, write_wav  # noqa: E402

SR = 44100


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--a', default=r'E:\01 Sample\我的\sample\melody\Amaj granular.wav')
    ap.add_argument('--b', default=r'E:\01 Sample\我的\sample\melody\Cmaj arp.wav')
    ap.add_argument('--key', default='A')
    ap.add_argument('--b-key', default='C',
                    help="key set by hand for slot B; 'auto' = detection only")
    ap.add_argument('--out', default=str(Path(__file__).resolve().parent / 'out_stereo' / 'snap_demo'))
    ap.add_argument('--seconds', type=float, default=12.0)
    return ap.parse_args(argv)


def sung_line() -> tuple[np.ndarray, list[tuple[float, float]]]:
    """A sung-like synthetic line: slightly off-pitch notes, delayed vibrato, short glides."""
    notes = [(69, +15), (73, -20), (76, +10), (73, +25), (71, -15), (69, +5)]  # (midi, cents off)
    note_s, glide_s = 1.0, 0.1
    n = int(len(notes) * note_s * SR)
    t = np.arange(n) / SR
    cents = np.zeros(n)
    for i, (m, off) in enumerate(notes):
        a, b = int(i * note_s * SR), int((i + 1) * note_s * SR)
        local = t[a:b] - i * note_s
        vib = 35.0 * np.sin(2 * np.pi * 5.5 * local) * np.clip((local - 0.25) / 0.2, 0, 1)
        cents[a:b] = (m - 69) * 100 + off + vib
    # Glide into each note from the previous one.
    for i in range(1, len(notes)):
        a = int(i * note_s * SR)
        g = int(glide_s * SR)
        cents[a:a + g] = cents[a - 1] + (cents[a + g] - cents[a - 1]) * np.linspace(0, 1, g)
    f = 440.0 * 2 ** (cents / 1200)
    phase = 2 * np.pi * np.cumsum(f) / SR
    y = sum(0.15 * h ** -1.2 * np.sin(h * phase) for h in range(1, 13))
    env = np.minimum(1.0, t / 0.05) * np.minimum(1.0, (t[-1] - t) / 0.2)
    y = y * env
    spans = [(i * note_s + 0.3, (i + 1) * note_s - 0.05) for i in range(len(notes))]
    return np.column_stack([y, y]), spans


def vibrato_depth(y: np.ndarray, spans: list[tuple[float, float]]) -> tuple[float, float]:
    """Mean pitch-track standard deviation and mean distance from the nearest semitone, cents."""
    n, hop = 4096, 256
    w = np.hanning(n)
    f = np.fft.rfftfreq(n, 1 / SR)
    mono = y.mean(axis=1)
    sds, offs = [], []
    for a, b in spans:
        track = []
        for i in range(int(a * SR), int(b * SR) - n, hop):
            spec = np.abs(np.fft.rfft(mono[i:i + n] * w))
            band = np.flatnonzero((f > 380) & (f < 720))
            k = band[np.argmax(spec[band])]
            p, q, r = np.log(spec[k - 1:k + 2] + 1e-12)
            hz = (k + 0.5 * (p - r) / (p - 2 * q + r)) * SR / n
            track.append(1200 * np.log2(hz / 440.0))
        track = np.array(track)
        sds.append(track.std())
        offs.append(abs(track.mean() - 100 * np.round(track.mean() / 100)))
    return float(np.mean(sds)), float(np.mean(offs))


def attack_flux(y: np.ndarray) -> float:
    n, hop = 2048, 441
    w = np.hanning(n)
    frames = 1 + (len(y) - n) // hop
    idx = np.arange(n)[None, :] + hop * np.arange(frames)[:, None]
    power = sum(np.abs(np.fft.rfft(y[idx, c] * w, axis=1)) ** 2 for c in range(y.shape[1]))
    log_p = np.log10(power + 1e-7 * power.mean())
    return float(np.mean(np.maximum(0.0, np.diff(log_p, axis=0)).mean(axis=1)))


def peak_share(y: np.ndarray) -> float:
    """Share of energy in spectral peaks 10 dB above their neighbourhood (how pitched)."""
    mono = y.mean(axis=1)
    n, hop = 8192, 2048
    w = np.hanning(n)
    frames = 1 + (len(mono) - n) // hop
    idx = np.arange(n)[None, :] + hop * np.arange(frames)[:, None]
    power = np.abs(np.fft.rfft(mono[idx] * w, axis=1)) ** 2
    around = median_filter(power, size=(1, 15))
    return float((power * (power > 10 * around)).sum() / power.sum())


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    key = parse_key(args.key)
    n = int(args.seconds * SR)
    renders: dict[str, np.ndarray] = {}
    timings: list[tuple[str, float]] = []

    def step(name: str, t0: float) -> None:
        timings.append((name, time.perf_counter() - t0))
        print(f'[{timings[-1][1]:7.2f}s] {name}', flush=True)

    # 1. Retune speed on a sung-like line.
    t0 = time.perf_counter()
    line, spans = sung_line()
    renders['R1_合成人声线_原样'] = line
    for retune in (0, 60, 200, 600):
        renders[f'R1_合成人声线_吸附速度{retune}ms'] = align_to_key(
            line, SR, key, key, retune_ms=float(retune), snap_fft=4096)
    step('retune on the sung line', t0)

    # 2. Retune speed on slot A.
    t0 = time.perf_counter()
    a, sr = sf.read(args.a, dtype='float64', always_2d=True)
    if sr != SR:
        raise SystemExit(f'the demo expects {SR} Hz material, got {sr} Hz')
    a = a[int(4 * SR):int(4 * SR) + n, :2]
    if len(a) < SR:
        raise SystemExit('slot A is too short for the demo (needs at least 5 s)')
    renders['R2_A_原样'] = a
    renders['R2_A_吸附_长窗口硬吸附'] = align_to_key(a, SR, key, key)
    for retune in (0, 200, 600):
        renders[f'R2_A_吸附速度{retune}ms'] = align_to_key(
            a, SR, key, key, retune_ms=float(retune), snap_fft=4096)
    step('retune on slot A', t0)

    # 3. Noise snap strength on slot A.
    t0 = time.perf_counter()
    for strength in (0, 50, 100):
        renders[f'N1_A_噪声吸附{strength}%'] = align_to_key(a, SR, key, key,
                                                         noise_strength=strength / 100)
    step('noise snap on slot A', t0)

    # 4. Noise and transient snap on slot B (mostly attacks and noise).
    t0 = time.perf_counter()
    b, sr_b = sf.read(args.b, dtype='float64', always_2d=True)
    if sr_b != SR:
        raise SystemExit(f'the demo expects {SR} Hz material, got {sr_b} Hz')
    b = b[:n, :2]
    if len(b) < SR or not np.any(b):
        raise SystemExit('slot B is too short or silent for the demo')
    b = b * np.sqrt(np.mean(a ** 2)) / np.sqrt(np.mean(b ** 2))
    if args.b_key != 'auto':
        b_key = parse_key(args.b_key)
    else:
        guess = detect_key(b, SR)
        b_key = guess.key if guess.confident else None
    renders['N2_B_原样'] = b
    renders['N2_B_对齐_噪声0%'] = align_to_key(b, SR, b_key, key)
    renders['N2_B_对齐_噪声100%'] = align_to_key(b, SR, b_key, key, noise_strength=1.0)
    renders['N2_B_对齐_噪声100%_瞬态100%短窗口'] = align_to_key(
        b, SR, b_key, key, noise_strength=1.0, transient_strength=1.0)
    # Reference: transients snapped with long frames (fully in key, but smeared attacks).
    transient, harmonic, noise = split_three(b, SR)
    long_cfg = SnapConfig(fmin=30.0, fmax=0.45 * SR)
    renders['N2_B_参照_瞬态长窗口吸附'] = (
        align_to_key(harmonic + noise, SR, b_key, key, noise_strength=1.0)
        + _snap_part(transient, SR, key, long_cfg)
    )
    step('noise and transient snap on slot B', t0)

    t0 = time.perf_counter()
    lines = ['# Snap speed and noise snap demo', '',
             f'- Target key: `{args.key} major`; slot B key (set by hand unless auto): {b_key}',
             f'- Transient snap uses {TRANSIENT_FFT}-point frames; retune uses 4096-point frames',
             '', '## Sung-like line: vibrato kept and tuning', '',
             '| file | vibrato sd (cents) | off the nearest semitone (cents) |', '|---|---:|---:|']
    for name in [k for k in renders if k.startswith('R1_')]:
        sd, off = vibrato_depth(renders[name], spans)
        lines.append(f'| {name} | {sd:.1f} | {off:.1f} |')
    lines += ['', '## Slots A and B', '',
              '| file | out of key % | energy in clear peaks | attack flux |',
              '|---|---:|---:|---:|']
    for name in [k for k in renders if not k.startswith('R1_')]:
        prof, _ = pitch_class_profile(renders[name], SR)
        lines.append(f'| {name} | {100 * out_of_key_ratio(prof, key):.1f} | '
                     f'{peak_share(renders[name]):.2f} | {attack_flux(renders[name]):.3f} |')
    step('metrics', t0)

    levels = {k: (float(np.sqrt(np.mean(v ** 2))), float(np.max(np.abs(v)))) for k, v in renders.items()}
    gains, target, _ = normalize_gains(levels)
    for name, y in renders.items():
        write_wav(out_dir / f'{name}.wav', y * gains[name], SR)
    lines += ['', f'- All files share one RMS level ({20 * np.log10(target):.1f} dBFS).', '',
              '## Timings', ''] + [f'- {k}: {v:.1f} s' for k, v in timings]
    (out_dir / 'metrics.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(f'wrote {len(renders)} files to {out_dir}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
