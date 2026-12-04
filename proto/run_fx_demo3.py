"""Effect listening demos, third batch (2026-11-06; ARCHITECTURE §11.10): the grain-by-grain effects
and the transposing ones made again, closer to how the plug-in would make them.

What went wrong before (the user heard the texture and the space go):
- Re-cutting a finished render into overlapping grains and moving or delaying each on its own
  sums copies of the same sound a little apart in time: they comb against each other. Each grain
  was also folded to mono before being placed.
- Moving the whole mix with the prototype's partial-tracking transposition resynthesises only the
  partials (the noise and the grain texture go), and five octave copies blurred it further.

Now:
- `Cloud`: only the body (the render without its attacks) is cut, each grain read from a randomly
  shifted place (+-0.12 s, as the engine's own position spray), so grains sounding together are
  different sound and add in power; each grain keeps its stereo and is placed by balance; the
  attacks are added back untouched (in the plug-in they are a stream of their own).
- Transposed copies (staircase, prism) come from the engine itself (gss_render_compare fxsteps):
  the whole phrase moved by scale steps, the unpitched share and the attacks staying where they
  are, so the texture is the engine's own.

Usage: python run_fx_demo3.py <stems A> <stems B> <steps A> <steps B> <output folder>
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
from scipy.ndimage import uniform_filter1d
from scipy.signal import lfilter

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_fx_demo as fx  # noqa: E402
import run_fx_demo2 as fx2  # noqa: E402


class Cloud:
    """The body cut into periodic-Hann grains at 75 % overlap, each read from a place shifted at
    random by up to +-spray; grains sounding together are then different sound and add in power
    (Hann squared at 75 % overlap sums to 1.5, so the sum is divided by its root). render(grain)
    asks grain(k, start, t) for each grain (start: where its sound begins in the padded source,
    t: its centre in seconds) and an offset, and adds them up."""

    def __init__(self, body: np.ndarray, sr: int, seconds: float, seed: int, spray: float = 0.12):
        n = int(round(seconds * sr))
        n -= n % 4
        self.n, self.hop, self.sr, self.length = n, n // 4, sr, len(body)
        self.win = np.hanning(n + 1)[:-1]
        self.spray = int(round(spray * sr))
        self.lead = n + self.spray
        self.src = np.vstack([np.zeros((self.lead, 2)), body, np.zeros((2 * n + self.spray, 2))])
        self.starts = np.arange(0, len(body) + n, self.hop)
        self.rng = np.random.default_rng(seed)

    def slice(self, start: int) -> np.ndarray:
        return self.src[start:start + self.n]

    def read(self, start: int, pos: np.ndarray) -> np.ndarray:
        idx = np.clip(start + pos, 0.0, len(self.src) - 2.0)
        i0 = np.floor(idx).astype(np.int64)
        fr = (idx - i0)[:, None]
        return self.src[i0] * (1.0 - fr) + self.src[i0 + 1] * fr

    def render(self, grain) -> np.ndarray:
        n = self.n
        out = np.zeros((self.length + 4 * n, 2))
        for k, s in enumerate(self.starts):
            jitter = int(self.rng.integers(-self.spray, self.spray + 1)) if self.spray else 0
            start = int(s - n + self.lead + jitter)
            y, offset = grain(k, start, (s + n / 2 - n) / self.sr)
            a = int(s + offset)
            if a < 0:
                y, a = y[-a:], 0
            out[a:a + len(y)] += y
        return out[n:n + self.length] / np.sqrt(1.5)


def place(y: np.ndarray, p) -> np.ndarray:
    """A stereo grain moved left or right by balance (its own width kept); p fixed or per sample."""
    a = (np.asarray(p, dtype=np.float64) + 1.0) * np.pi / 4.0
    g = np.stack([np.cos(a), np.sin(a)], axis=-1) * np.sqrt(2.0)
    return y * g


def one_pole(y: np.ndarray, sr: int, hz: float) -> np.ndarray:
    a = np.exp(-2.0 * np.pi * hz / sr)
    return lfilter([1.0 - a], [1.0, -a], y, axis=0)


# ---- the grain-by-grain effects, on the body --------------------------------------------------

def baseline(body: np.ndarray, sr: int) -> np.ndarray:
    C = Cloud(body, sr, 0.5, seed=10)
    return C.render(lambda _k, s, _t: (C.slice(s) * C.win[:, None], 0))


def floor_reflection(body: np.ndarray, sr: int, key, tuned: bool) -> np.ndarray:
    """1 s grains falling from 3..6 m by 2..4 m; the floor's reflection half as loud as the direct
    sound and darker (the floor takes the highs, 3.5 kHz), its gap from the height (tuned: held on
    periods of notes in key). Stereo kept; each grain placed within +-0.6."""
    C = Cloud(body, sr, 1.0, seed=11)
    i = np.arange(C.n, dtype=np.float64)
    periods = fx2.scale_periods(key)
    a = np.exp(-1.0 / (0.02 * sr))

    def grain(_k, s, _t):
        h0, fall, x = C.rng.uniform(3.0, 6.0), C.rng.uniform(2.0, 4.0), C.rng.uniform(-0.6, 0.6)
        tau = np.maximum(fx2.tau_of_height(np.maximum(0.0, h0 - fall * i / C.n)), 0.00035)
        if tuned:
            held = fx2.snap_period(tau, periods)
            tau = lfilter([1.0 - a], [1.0, -a], held, zi=[held[0] * a])[0]
        reflected = one_pole(C.read(s, i - tau * sr), sr, 3500.0)
        return place((C.slice(s) + 0.5 * reflected) * C.win[:, None], x), 0

    return C.render(grain)


def orbit(body: np.ndarray, sr: int, doppler: bool) -> np.ndarray:
    """0.8 s grains circling a centre 3 m ahead (radius 0.6..1.8 m, 0.3..0.6 turns a second): left
    and right by balance, nearer louder by (3 / distance)^0.7; with Doppler the distance is also a
    delay (nearer: a little higher). Stereo kept."""
    C = Cloud(body, sr, 0.8, seed=12)
    i = np.arange(C.n, dtype=np.float64)

    def grain(_k, s, t):
        start = t - C.n / (2.0 * sr)
        side, dist = fx2.orbit_path(C.rng.uniform(0.6, 1.8), 2.0 * np.pi * C.rng.uniform(0.3, 0.6), C.rng.uniform(0.0, 2.0 * np.pi), start + i / sr)
        pos = i - (dist - 3.0) / fx2.SPEED_OF_SOUND * sr if doppler else i
        y = C.read(s, pos) * (C.win * (3.0 / dist) ** 0.7)[:, None]
        return place(y, np.clip(side / 2.0, -1.0, 1.0)), 0

    return C.render(grain)


def gravity_well(body: np.ndarray, sr: int) -> np.ndarray:
    """As run_fx_demo2.gravity_well, the grains kept in stereo and placed by balance."""
    C = Cloud(body, sr, 0.5, seed=13)
    frac = np.arange(C.n) / C.n

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        q = fx2.well_pull(x)
        rate = fx2.well_rate(q, frac)
        y = C.read(s, np.cumsum(rate) - rate[0]) * (C.win * (1.0 - 0.6 * q * frac ** 2))[:, None]
        return place(y, x + (0.55 - x) * q * frac), 0

    return C.render(grain)


def interference(body: np.ndarray, sr: int, travelling: bool) -> np.ndarray:
    """As run_fx_demo2.interference, each channel of each grain notched (stereo kept)."""
    C = Cloud(body, sr, 0.09, seed=14)
    n2 = 2 * C.n
    f2 = np.fft.rfftfreq(n2, 1.0 / sr)

    def grain(_k, s, t):
        x = C.rng.uniform(-1.0, 1.0)
        buf = np.zeros((n2, 2))
        buf[C.n // 2:C.n // 2 + C.n] = C.slice(s) * C.win[:, None]
        g = fx2.notch_gain(f2, fx2.phaser_centres(t, np.pi * (x + 1.0) if travelling else 0.0))
        return place(np.fft.irfft(np.fft.rfft(buf, axis=0) * g[:, None], n2, axis=0), x), -(C.n // 2)

    return C.render(grain)


def unison(body: np.ndarray, sr: int, converge: bool) -> np.ndarray:
    """As run_fx_demo2.unison, stereo kept."""
    C = Cloud(body, sr, 0.6, seed=15)
    frac = np.arange(C.n) / C.n

    def grain(_k, s, _t):
        c0, x, d = C.rng.normal(0.0, 18.0), C.rng.uniform(-0.8, 0.8), int(C.rng.uniform(0.0, 0.015) * sr)
        rate = 2.0 ** (fx2.detune_cents(c0, frac, converge) / 1200.0)
        pos = np.cumsum(rate) - rate[0]
        pos -= (pos[-1] - (C.n - 1)) / 2.0
        return place(C.read(s, pos) * C.win[:, None], x), d

    return C.render(grain)


def twinkle(body: np.ndarray, sr: int) -> np.ndarray:
    """As run_fx_demo2.twinkle, stereo kept."""
    C = Cloud(body, sr, 0.15, seed=16)
    tt = np.arange(C.n) / sr

    def grain(_k, s, _t):
        z, x = C.rng.uniform(0.0, 1.0), C.rng.uniform(-1.0, 1.0)
        flick = 1.0 + fx2.twinkle_depth(z) * np.sin(2.0 * np.pi * C.rng.uniform(6.0, 14.0) * tt + C.rng.uniform(0.0, 2.0 * np.pi))
        g = 10.0 ** ((C.rng.normal(0.0, 2.0 + 5.0 * z) - 6.0 * z) / 20.0)
        y = one_pole(C.slice(s) * (C.win * flick * g)[:, None], sr, 16000.0 * 0.25 ** z)
        return place(y, x), 0

    return C.render(grain)


# ---- the transposing effects, from the engine's own transposed renders ------------------------

class Steps:
    """The engine's renders of the phrase moved by scale steps (fxsteps): the pitched share of
    each (its attacks taken out) and what does not follow the keys (unpitched share + attacks)."""

    def __init__(self, folder: Path):
        self.folder = folder
        self.attacks, self.sr = fx.read(folder / 'attacks.wav')
        full0, _ = fx.read(folder / 'full_step0.wav')
        self.still = full0 - self.pitched(0)  # the unpitched share and the attacks (they do not move)

    def pitched(self, d: int) -> np.ndarray:
        p, _ = fx.read(self.folder / f'pitched_step{d}.wav')
        return p - self.attacks

    def full(self, d: int) -> np.ndarray:
        return fx.read(self.folder / f'full_step{d}.wav')[0]


def shepard_bell(f: np.ndarray) -> np.ndarray:
    return np.exp(-(np.log2(np.maximum(f, 1.0) / 700.0) / 1.4) ** 2) * (f > 30.0)


def staircase_weights(n: int, sr: int, step_sec: float, s: int) -> np.ndarray:
    """How much of track s (0..6) sounds at each sample: track j % 7 in step j, 60 ms crossfades."""
    j = np.arange(n) // int(step_sec * sr)
    return uniform_filter1d((j % 7 == s).astype(np.float64), int(0.06 * sr), mode='nearest')


def endless_staircase(st: Steps, step_sec: float = 0.42) -> np.ndarray:
    """Track s: the pitched share moved s - 7, s and s + 7 scale steps by the engine, under one bell
    over frequency; every step_sec the next track takes over. The unpitched share and the attacks
    stay as they are, unfiltered (they do not follow the keys in the plug-in either)."""
    sr, n = st.sr, len(st.still)
    bell = shepard_bell(fx.bins(sr, 8192)[0])
    out = st.still.copy()
    for s in range(7):
        y = st.pitched(s - 7) + st.pitched(s) + st.pitched(s + 7)
        y = fx.per_channel(y, 8192, 1024, lambda X, _c: X * bell[:, None])
        out += y * staircase_weights(n, sr, step_sec, s)[:, None]
    return out


def prism(st: Steps, voices: list[tuple[int, float, float, float]]) -> np.ndarray:
    """The phrase as played plus copies of its pitched share moved by scale steps by the engine,
    each placed by balance and a little later: (steps, place, gain, delay ms)."""
    sr = st.sr
    out = st.full(0).copy()
    for steps, p, g, ms in voices:
        out += g * fx.delayed(place(st.pitched(steps), p), int(ms * sr / 1000.0))
    return out


# ---- the folders --------------------------------------------------------------------------------

def run(stems: fx.Stems, st: Steps, out: Path) -> None:
    sr, key, mix, body, attacks = stems.sr, stems.key, stems.mix, stems.body, stems.attacks
    # The engine's renders must be the stems' own phrase (same sample, key and shape): unmoved, it is the mix.
    assert st.sr == sr and len(st.still) == len(mix) and np.abs(st.full(0) - mix).max() < 1e-6, 'fxsteps renders do not match the stems'
    level = fx.gated_rms(mix, sr)

    def folder(name, items):
        g = fx.Group(out / name, stems, mix)
        for label, make in items:
            g.add(label, make())
        g.write()

    def with_attacks(y):
        return y + attacks

    folder('00_新做法基准（只重切，不加效果）', [('只重切（身体按位置抖动重切，起音不动）', lambda: with_attacks(baseline(body, sr)))])
    folder('01_地面反射（新做法）', [('下落镶边', lambda: with_attacks(floor_reflection(body, sr, key, False))),
                                  ('调内版', lambda: with_attacks(floor_reflection(body, sr, key, True)))])
    folder('02_自转与多普勒（新做法）', [('粒子自转（没有多普勒）', lambda: with_attacks(orbit(body, sr, False))),
                                     ('粒子自转加多普勒', lambda: with_attacks(orbit(body, sr, True)))])
    folder('03_引力井（新做法，和第二批对照）', [('引力井（新做法）', lambda: with_attacks(gravity_well(body, sr)))])
    folder('04_干涉条纹（新做法）', [('普通相位（所有粒子同一相位）', lambda: with_attacks(interference(body, sr, False))),
                                  ('干涉条纹', lambda: with_attacks(interference(body, sr, True)))])
    folder('05_齐唱（新做法）', [('粒子各自跑调（不拉准）', lambda: with_attacks(unison(body, sr, False))),
                              ('齐唱（每个粒子慢慢拉准）', lambda: with_attacks(unison(body, sr, True)))])
    folder('06_星光闪烁（新做法）', [('星光闪烁', lambda: with_attacks(twinkle(body, sr)))])
    folder('07_无尽阶梯（引擎移调）', [('无尽阶梯（每 0.42 秒上一级）', lambda: endless_staircase(st))])
    wet = lambda y, amount: fx.scaled_to(y - st.full(0), sr, level * amount) + st.full(0)  # noqa: E731
    folder('08_棱镜（引擎移调）', [('三度在左_五度在右', lambda: wet(prism(st, [(2, -0.75, 1.0, 12.0), (4, 0.75, 1.0, 22.0)]), 0.7)),
                               ('高八度在左_五度在右', lambda: wet(prism(st, [(7, -0.6, 0.9, 15.0), (4, 0.6, 1.0, 25.0)]), 0.6)),
                               ('三度_五度_高八度散开', lambda: wet(prism(st, [(2, -0.8, 1.0, 10.0), (4, 0.8, 1.0, 20.0), (7, 0.0, 0.7, 30.0)]), 0.8))])


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('stems_a', type=Path)
    ap.add_argument('stems_b', type=Path)
    ap.add_argument('steps_a', type=Path)
    ap.add_argument('steps_b', type=Path)
    ap.add_argument('out', type=Path)
    args = ap.parse_args(argv)
    for stems_dir, steps_dir, name in ((args.stems_a, args.steps_a, 'A'), (args.stems_b, args.steps_b, 'B')):
        t0 = time.time()
        stems = fx.Stems(stems_dir, name)
        run(stems, Steps(steps_dir), args.out)
        print(f'{name}: {time.time() - t0:.0f} s')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
