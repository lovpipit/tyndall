"""Listening demos, "not only in key" part two (2026-11-09; ARCHITECTURE §12.12): the user wants every
candidate of the first part, each off-key one also in an in-key ("Key") version. These are the Key
versions not heard yet, each next to its free one from the first part:

- zip, Key: instead of sliding, a grain runs 3-6 scale steps up or down in 0.18 s, quicker towards
  its end, each step read from the engine's own render moved by that many scale steps (fxsteps);
- shift, Key: the free shift (+150 Hz), then the glass's sound moved into the key frame by frame
  (into_key: each partial's peak region moved onto its nearest note of the key, phase kept from
  frame to frame: metallic, but in key). (Shifting by multiples of
  the note's root, tried first, keeps a single note harmonic but not chords: 37 % off key on A,
  as the free shift; this: 15 %, as the dry sound);
- crush, Key: each grain sampled exactly k times a period of the played note (P / k apart, read
  between samples) and held: what it folds back lands on harmonics of the note's root;
- frost, Key: the ghost's power moved to the nearest note of the key (within a few hertz), so the
  ghost is a chord of the key, not a blur.

Usage: python run_wild_demo2.py <stems A> <stems B> <steps A> <steps B> <output folder>
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d, uniform_filter1d
from scipy.signal import hilbert

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_fx_demo as fx  # noqa: E402
import run_wild_demo as wd  # noqa: E402
from gss.scale import Key, degree_offset  # noqa: E402

place = wd.place


def root_hz(stems: fx.Stems):
    """The sounding (or last played) note's root frequency at time t (s)."""
    starts = np.array([n[0] for n in stems.notes])
    midis = np.array([n[3] for n in stems.notes], dtype=np.float64)

    def at(t: float) -> float:
        i = int(np.clip(np.searchsorted(starts, t, side='right') - 1, 0, len(starts) - 1))
        return float(440.0 * 2.0 ** ((midis[i] - 69.0) / 12.0))

    return at


def padded(C: wd.Cloud, bodies: dict[int, np.ndarray]) -> dict[int, np.ndarray]:
    lead, tail = C.lead, 2 * C.n + C.spray
    return {j: np.vstack([np.zeros((lead, 2)), b, np.zeros((tail, 2))]) for j, b in bodies.items()}


def run_schedule(m: int, steps: int) -> np.ndarray:
    """Which step of a run each of m samples is on: 0 .. steps, quicker towards the end (f^1.6, as
    the free zip's sweep)."""
    f = np.arange(m) / m
    return np.minimum(steps, np.floor((steps + 1) * f ** 1.6)).astype(np.int64)


def ran(srcs: dict[int, np.ndarray], s: int, m: int, steps: int, direction: int, xfade: int) -> np.ndarray:
    """A run's sound (no window yet): step j read from srcs[direction x j] (the body moved that many
    scale steps), xfade-sample crossfades."""
    at = run_schedule(m, steps)
    y = np.zeros((m, 2))
    for j in range(steps + 1):
        wj = uniform_filter1d((at == j).astype(np.float64), xfade, mode='nearest')
        y += wd.take(srcs[direction * j], s, m) * wj[:, None]
    return y


def zip_key(bodies: dict[int, np.ndarray], sr: int, p: float = 0.45) -> np.ndarray:
    """bodies[d]: the body moved d scale steps (-6..6). With chance p a grain (0.18 s, heard to its
    end, the energy of an untouched one) runs 3-6 scale steps up or down (4 ms crossfades)."""
    C = wd.cloud(bodies[0], sr, 33)
    srcs = padded(C, bodies)
    m = int(0.18 * sr)
    w = wd.tukey(m, 0.08, 0.2)
    w *= wd.matched(w ** 2, C.n)
    xfade = max(1, int(0.004 * sr))

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        if C.rng.random() >= p:
            return place(wd.plain(C, s), x), 0
        direction = 1 if C.rng.random() < 0.5 else -1
        y = ran(srcs, s, m, int(C.rng.integers(3, 7)), direction, xfade)
        return place(y * w[:, None], x), (C.n - m) // 2

    return C.render(grain)


def key_notes_hz(key: Key) -> np.ndarray:
    pcs = {(key.root_pc + degree_offset(d, key)) % 12 for d in range(7)}
    return np.array([440.0 * 2.0 ** ((m - 69.0) / 12.0) for m in range(12, 128) if m % 12 in pcs])


def into_key(y: np.ndarray, sr: int, key: Key, n_fft: int = 16384, hop: int = 2048, lo: float = 60.0, hi: float = 8000.0) -> np.ndarray:
    """Every partial moved onto the nearest note of the key, frame by frame (peak-region shifting,
    Laroche & Dolson): each spectral peak between lo and hi (placed between bins by a parabola) and
    the bins around it, up to the valleys either side, move by the whole number of bins that lands
    it nearest its note (bins 2.7 Hz apart at 44.1 kHz: within 1.35 Hz), turned by 2 pi x shift x
    hop / n_fft a frame so the moved partial keeps its phase from frame to frame. Peaks within 60 dB
    of the frame's loudest; the rest stays. The result brought back to the input's level."""
    from scipy.signal import istft, stft
    bin_hz = sr / n_fft
    notes = key_notes_hz(key)
    out = np.empty_like(y)
    for c in range(y.shape[1]):
        _, _, Z = stft(y[:, c], sr, nperseg=n_fft, noverlap=n_fft - hop)
        moved = np.zeros_like(Z)
        mag = np.abs(Z)
        for m in range(Z.shape[1]):
            a = mag[:, m]
            if a.max() <= 0.0:
                continue
            k = np.flatnonzero((a[1:-1] > a[:-2]) & (a[1:-1] >= a[2:]) & (a[1:-1] > a.max() * 1e-3)) + 1
            if not len(k):
                moved[:, m] = Z[:, m]
                continue
            edges = [0] + [int(p + np.argmin(a[p:q])) for p, q in zip(k[:-1], k[1:])] + [len(a)]
            la = np.log(a[np.clip(np.concatenate([k - 1, k, k + 1]), 0, len(a) - 1)] + 1e-30).reshape(3, -1)
            den = la[0] - 2.0 * la[1] + la[2]
            frac = np.where(np.abs(den) > 1e-12, 0.5 * (la[0] - la[2]) / np.where(np.abs(den) > 1e-12, den, 1.0), 0.0)
            for r, p in enumerate(k):
                f = (p + frac[r]) * bin_hz
                shift = 0 if not lo <= f <= hi else int(round((notes[np.argmin(np.abs(notes - f))] - f) / bin_hz))
                a0, a1 = edges[r], edges[r + 1]
                b0, b1 = max(0, a0 + shift), min(len(a), a1 + shift)
                if b1 > b0:
                    moved[b0:b1, m] += Z[b0 - shift:b1 - shift, m] * np.exp(2j * np.pi * shift * hop * m / n_fft)
        _, z = istft(moved, sr, nperseg=n_fft, noverlap=n_fft - hop)
        out[:, c] = z[:len(y)] if len(z) >= len(y) else np.pad(z, (0, len(y) - len(z)))
    e_in, e_out = (y ** 2).sum(), (out ** 2).sum()
    return out * np.sqrt(e_in / e_out) if e_out > 0.0 else out


def shifted_key_snapped(body: np.ndarray, sr: int, hz: float, key: Key, glass=(wd.GLASS_X, wd.GLASS_R)) -> np.ndarray:
    """The free shift (hz), but the glass's sound (the shifted share, by power) then moved into the
    key frame by frame (into_key): still the shift's new partials, each landing on a note of the
    key. The grains outside the glass, and the unshifted share of those at its edge, untouched."""
    C = wd.cloud(body, sr, 28)
    n, pad = C.n, C.n // 2
    i = np.arange(2 * n) / sr
    wet = []

    def grain(_k, s, t):
        x = C.rng.uniform(-1.0, 1.0)
        g = wd.glass_share(x, glass)
        buf = np.zeros((2 * n, 2))
        buf[pad:pad + n] = wd.plain(C, s)
        if g < 0.05:
            wet.append(None)
            return place(buf, x), -pad
        t0 = t - 0.5 * n / sr - pad / sr
        moved = np.real(hilbert(buf, axis=0) * np.exp(2j * np.pi * hz * (t0 + i))[:, None])
        wet.append(place(np.sqrt(g) * moved, x))
        return place(np.sqrt(1.0 - g) * buf, x), -pad

    dry = C.render(grain)
    it = iter(wet)
    C2 = wd.cloud(body, sr, 28)  # (the same draws again: the glass's share alone)
    glass_bus = C2.render(lambda _k, _s, _t: ((lambda w: (np.zeros((2 * n, 2)) if w is None else w, -pad))(next(it))))
    return dry + into_key(glass_bus, sr, key)


def crush_key(body: np.ndarray, sr: int, root, p: float = 0.4) -> np.ndarray:
    """With chance p a grain is sampled exactly k times per period of the note (P / k apart, P its
    period, a fraction of a sample in general: each value read between samples at its exact
    instant; k making the hold about 3..28 samples, aimed at a log-even draw) and held until the
    next: the sampled values repeat every period, so what folds back, and the rounding to 6..10
    bits of its own peak, land on the note's harmonics (the hold's edges fall on whole samples,
    up to one sample late: a little noise). Locked to the played note's root as written in the
    phrase (not measured from the sound): a chord's other notes fold onto the root's lower
    harmonics, mostly in key."""
    C = wd.cloud(body, sr, 31)
    i = np.arange(C.n)

    def grain(_k, s, t):
        x = C.rng.uniform(-1.0, 1.0)
        if C.rng.random() >= p:
            return place(wd.plain(C, s), x), 0
        period = sr / root(max(t, 0.0))
        aim, bits = np.exp(C.rng.uniform(np.log(3.0), np.log(28.0))), C.rng.uniform(6.0, 10.0)
        d = period / max(1, int(round(period / aim)))
        held = C.read(s, np.floor(i / d) * d)
        peak = np.abs(held).max()
        if peak > 0.0:
            levels = 2.0 ** (bits - 1.0)
            held = np.round(held / peak * levels) / levels * peak
        return place(held * C.win[:, None], x), 0

    return C.render(grain)


def key_bins(freqs: np.ndarray, key: Key, lo: float = 60.0, hi: float = 8000.0) -> np.ndarray:
    """For each bin, the bin of the nearest note of the key (bins outside lo..hi: themselves)."""
    pcs = {(key.root_pc + degree_offset(d, key)) % 12 for d in range(7)}
    notes = np.array([m for m in range(12, 128) if m % 12 in pcs], dtype=np.float64)
    out = np.arange(len(freqs))
    band = (freqs >= lo) & (freqs <= hi)
    midi = 69.0 + 12.0 * np.log2(freqs[band] / 440.0)
    nearest = notes[np.argmin(np.abs(midi[:, None] - notes[None, :]), axis=1)]
    target = 440.0 * 2.0 ** ((nearest - 69.0) / 12.0)
    out[band] = np.round(target / (freqs[1] - freqs[0])).astype(np.int64)
    return out


def frosted_key(body: np.ndarray, sr: int, key: Key, glass=(wd.GLASS_X, wd.GLASS_R), into: float = 0.85) -> np.ndarray:
    """As run_wild_demo.frosted, the ghost's power (`into` of it) moved to the nearest note of the
    key, spread by a Gaussian of 2 Hz (sigma); the rest stays blurred."""
    C = wd.cloud(body, sr, 26)
    n = C.n
    nf, nl, ls = 1 << int(np.ceil(np.log2(n))), 1 << 16, int(0.9 * sr)
    fq, fl = np.fft.rfftfreq(nf, 1.0 / sr), np.fft.rfftfreq(nl, 1.0 / sr)
    to = key_bins(fl, key)
    spread = 2.0 / (fl[1] - fl[0])
    tt = np.arange(ls) / sr
    env = np.exp(-tt / 0.3) * np.sin(0.5 * np.pi * np.minimum(1.0, tt / 0.04)) ** 2
    late = int(0.03 * sr)

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        g = wd.glass_share(x, glass)
        y = wd.plain(C, s)
        if g < 0.05:
            return place(y, x), 0
        mag = uniform_filter1d(np.abs(np.fft.rfft(y, nf, axis=0)), 9, axis=0)
        ghost = np.empty((ls, 2))
        for c in range(2):
            power = np.interp(fl, fq, mag[:, c]) ** 2
            pulled = gaussian_filter1d(np.bincount(to, weights=power, minlength=len(fl))[:len(fl)], spread)
            m = np.sqrt((1.0 - into) * power + into * pulled * (power.sum() / max(pulled.sum(), 1e-30)))
            ghost[:, c] = np.fft.irfft(m * np.exp(2j * np.pi * C.rng.random(len(m))), nl)[:ls]
        e = (ghost ** 2).mean()
        if e > 1e-20:
            ghost *= np.sqrt((y ** 2).mean() / e)
        out = np.zeros((late + ls, 2))
        out[:n] += place(y * (1.0 - 0.6 * g), x)
        out[late:] += place(ghost * (0.7 * g * env)[:, None], float(np.clip(x + C.rng.uniform(-0.4, 0.4), -1.0, 1.0)))
        return out, 0

    return C.render(grain)


def run(stems: fx.Stems, steps: Path, out: Path) -> list[tuple[str, str, float]]:
    sr, mix, body, attacks, key = stems.sr, stems.mix, stems.body, stems.attacks, stems.key
    step_attacks, _ = fx.read(steps / 'attacks.wav')
    bodies = {d: fx.read(steps / f'full_step{d}.wav')[0] - step_attacks for d in range(-6, 7)}
    assert np.abs(bodies[0] + step_attacks - mix).max() < 1e-6, 'fxsteps renders do not match the stems'
    root = root_hz(stems)
    measured = [(stems.name, '干声', wd.off_key_share(mix, sr, key))]

    def folder(name, items):
        g = fx.Group(out / name, stems, mix)
        for label, make in items:
            y = make() + attacks
            measured.append((stems.name, label, wd.off_key_share(y, sr, key)))
            g.add(label, y)
        g.write()

    folder('01_拉链（自由 · 调内）', [('拉链·自由（同第一批）', lambda: wd.zip_grains(body, sr)),
                                ('拉链·调内（沿音阶快跑 3–6 级）', lambda: zip_key(bodies, sr))])
    folder('02_移频（自由 · 调内）', [('移频·自由（+150 Hz，同第一批）', lambda: wd.shifted(body, sr, 150.0)),
                                ('移频·调内（移完再拉进调里）', lambda: shifted_key_snapped(body, sr, 150.0, key))])
    folder('03_降采（自由 · 调内）', [('降采·自由（同第一批）', lambda: wd.crush(body, sr)),
                                ('降采·调内（跟着音的周期）', lambda: crush_key(body, sr, root))])
    folder('04_磨砂（自由 · 调内）', [('磨砂·自由（同第一批）', lambda: wd.frosted(body, sr)),
                                ('磨砂·调内（残影拉进调里）', lambda: frosted_key(body, sr, key))])
    return measured


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ('stems_a', 'stems_b', 'steps_a', 'steps_b', 'out'):
        ap.add_argument(name, type=Path)
    ap.add_argument('--rewrite', action='store_true',
                    help='write into an existing folder (only one made in this session and not yet handed to the user)')
    args = ap.parse_args(argv)
    if args.out.exists() and not args.rewrite:
        raise SystemExit(f'{args.out} exists: listening folders are never written over (pick a new one)')
    measured = []
    for stems_dir, steps_dir, name in ((args.stems_a, args.steps_a, 'A'), (args.stems_b, args.steps_b, 'B')):
        t0 = time.time()
        measured += run(fx.Stems(stems_dir, name), steps_dir, args.out)
        print(f'{name}: {time.time() - t0:.0f} s')
    print('off-key share of the peaks (80 Hz - 5 kHz, > 35 cents from a note of the key):')
    for name, label, share in measured:
        print(f'  {name} {label}: {100.0 * share:.0f} %')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
