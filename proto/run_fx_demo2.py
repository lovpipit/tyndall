"""Effect listening demos, second batch (2026-11-06; ARCHITECTURE §11.10): plain effects and their
versions for this plug-in, side by side.

The plug-in's versions mostly work grain by grain, which an offline render of the engine does not
expose. So the engine's dry render is cut again into Hann-windowed grains at 75 % overlap (which add
back to it exactly, `Particles`), and each grain gets its own treatment: its own place, height,
motion, detune, filter. The plain versions are applied to the dry render as a whole.

Input: the stems of gss_render_compare's fxstems mode (as run_fx_demo.py). Output: one folder per
effect, each sample's files matched in loudness and peaking at -1 dBFS together (run_fx_demo.Group).

Usage: python run_fx_demo2.py <stems A> <stems B> <output folder>
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
from scipy.ndimage import uniform_filter1d
from scipy.signal import hilbert, lfilter

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_fx_demo as fx  # noqa: E402
from gss.scale import Key, midi_to_freq, snap_midi_array  # noqa: E402
from gss.transpose import transpose_chromatic, transpose_diatonic  # noqa: E402

SPEED_OF_SOUND = 343.0


# ---- grains ----------------------------------------------------------------------------------

class Particles:
    """The dry phrase cut into periodic-Hann grains at 75 % overlap, which add back to it exactly.
    render(grain) asks grain(k, start, t) for each grain's samples (start in padded coordinates, t
    the grain's centre in seconds) and an offset, and adds them up."""

    def __init__(self, x: np.ndarray, sr: int, seconds: float, seed: int):
        n = int(round(seconds * sr))
        n -= n % 4
        self.n, self.hop, self.sr, self.length = n, n // 4, sr, len(x)
        self.win = np.hanning(n + 1)[:-1]
        self.src = np.vstack([np.zeros((n, 2)), x, np.zeros((2 * n, 2))])
        self.starts = np.arange(0, len(x) + n, self.hop)
        self.rng = np.random.default_rng(seed)

    def slice(self, start: int) -> np.ndarray:
        return self.src[start:start + self.n]

    def read(self, start: int, pos: np.ndarray) -> np.ndarray:
        """The source at fractional sample positions start + pos (linear interpolation)."""
        idx = np.clip(start + pos, 0.0, len(self.src) - 2.0)
        i0 = np.floor(idx).astype(np.int64)
        fr = (idx - i0)[:, None]
        return self.src[i0] * (1.0 - fr) + self.src[i0 + 1] * fr

    def render(self, grain) -> np.ndarray:
        n = self.n
        out = np.zeros((len(self.src) + 4 * n, 2))
        for k, s in enumerate(self.starts):
            y, offset = grain(k, int(s), (s + n / 2 - n) / self.sr)
            a = int(s + offset)
            if a < 0:
                y, a = y[-a:], 0
            out[a:a + len(y)] += y
        return out[n:n + self.length] / 2.0  # periodic Hann at 75 % overlap adds up to 2


def pan_moving(mono: np.ndarray, p) -> np.ndarray:
    """Equal-power pan with a fixed or per-sample position, -1 left .. 1 right."""
    a = (np.asarray(p, dtype=np.float64) + 1.0) * np.pi / 4.0
    return np.stack([mono * np.cos(a), mono * np.sin(a)], axis=1) * np.sqrt(2.0)


def read_at(x: np.ndarray, pos: np.ndarray) -> np.ndarray:
    """A whole signal (n,) or (n, 2) at fractional sample positions (0 outside)."""
    idx = np.clip(pos, 0.0, len(x) - 2.0)
    i0 = np.floor(idx).astype(np.int64)
    fr = idx - i0
    if x.ndim == 2:
        fr = fr[:, None]
    y = x[i0] * (1.0 - fr) + x[i0 + 1] * fr
    outside = (pos < 0) | (pos > len(x) - 1)
    y[outside] = 0.0
    return y


def scale_periods(key: Key, lo: float = 150.0, hi: float = 2600.0) -> np.ndarray:
    """Periods (s) of the notes in key between lo and hi Hz."""
    f = np.array([midi_to_freq(m) for m in range(24, 112) if m % 12 in key.pcs])
    return np.sort(1.0 / f[(f >= lo) & (f <= hi)])


def snap_period(tau: np.ndarray, periods: np.ndarray) -> np.ndarray:
    return periods[np.argmin(np.abs(np.log(tau[:, None] / periods[None, :])), axis=1)]


# ---- 01 interference (phaser) ------------------------------------------------------------------

def phaser_centres(t: float, phase: float) -> list[float]:
    """Four notches, the lowest swept from 260 Hz up 2.3 octaves and back at 0.22 Hz."""
    base = 260.0 * 2.0 ** (2.3 * (0.5 + 0.5 * np.sin(2.0 * np.pi * 0.22 * t + phase)))
    return [base * (1.0 + 0.6 * k) for k in range(4)]


def notch_gain(f: np.ndarray, centres: list[float], depth: float = 0.92, width: float = 0.13) -> np.ndarray:
    g = np.ones_like(f)
    for fc in centres:
        g *= 1.0 - depth * np.exp(-(np.log2(np.maximum(f, 1.0) / fc) / width) ** 2)
    return g


def interference(stems: fx.Stems, travelling: bool) -> np.ndarray:
    """Grains at random places left to right, each with a phaser's notches at its moment. Plain:
    every grain's sweep in step. Interference: the sweep's phase follows the grain's place (a full
    cycle from left to right), so the notches travel across the field like a fringe."""
    sr = stems.sr
    P = Particles(stems.mix, sr, 0.09, seed=1)
    n2 = 2 * P.n
    f2 = np.fft.rfftfreq(n2, 1.0 / sr)

    def grain(_k, s, t):
        x = P.rng.uniform(-1.0, 1.0)
        buf = np.zeros(n2)
        buf[P.n // 2:P.n // 2 + P.n] = P.slice(s).mean(axis=1) * P.win
        g = notch_gain(f2, phaser_centres(t, np.pi * (x + 1.0) if travelling else 0.0))
        return pan_moving(np.fft.irfft(np.fft.rfft(buf) * g, n2), x), -(P.n // 2)

    return P.render(grain)


# ---- 02 floor reflection (flanger) -----------------------------------------------------------

def tau_of_height(h: np.ndarray) -> np.ndarray:
    """The reflection off the floor against the direct sound (s): a source h metres up, 3 m away,
    heard at 1.2 m."""
    return (np.sqrt(9.0 + (h + 1.2) ** 2) - np.sqrt(9.0 + (h - 1.2) ** 2)) / SPEED_OF_SOUND


def flanger_plain(x: np.ndarray, sr: int) -> np.ndarray:
    t = np.arange(len(x)) / sr
    tau = 0.0004 + 0.0058 * (0.5 + 0.5 * np.sin(2.0 * np.pi * 0.2 * t))
    return 0.5 * (x + read_at(x, np.arange(len(x)) - tau * sr))


def floor_reflection(stems: fx.Stems, tuned: bool) -> np.ndarray:
    """1 s grains, each falling from 3..6 m by 2..4 m over its life: the direct sound plus the floor's
    reflection, their gap from the height (a comb sweeping up as it falls). Tuned: the gap held on
    the period of a note in key (20 ms glides), so the comb's teeth sit on that note's harmonics."""
    sr = stems.sr
    P = Particles(stems.mix, sr, 1.0, seed=2)
    i = np.arange(P.n, dtype=np.float64)
    periods = scale_periods(stems.key)
    a = np.exp(-1.0 / (0.02 * sr))

    def grain(_k, s, _t):
        h0, fall, x = P.rng.uniform(3.0, 6.0), P.rng.uniform(2.0, 4.0), P.rng.uniform(-0.7, 0.7)
        tau = np.maximum(tau_of_height(np.maximum(0.0, h0 - fall * i / P.n)), 0.00035)
        if tuned:
            held = snap_period(tau, periods)
            tau = lfilter([1.0 - a], [1.0, -a], held, zi=[held[0] * a])[0]
        y = 0.5 * (P.slice(s).mean(axis=1) + P.read(s, i - tau * sr).mean(axis=1)) * P.win
        return pan_moving(y, x), 0

    return P.render(grain)


# ---- 03 endless staircase (frequency shifter) --------------------------------------------------

def frequency_shift(x: np.ndarray, sr: int) -> np.ndarray:
    """A plain frequency shifter: every partial up by the same Hz, 0 -> 150 -> 0 every 10 s."""
    t = np.arange(len(x)) / sr
    hz = 150.0 * (0.5 - 0.5 * np.cos(2.0 * np.pi * t / 10.0))
    phase = 2.0 * np.pi * np.cumsum(hz) / sr
    return np.real(hilbert(x, axis=0) * np.exp(1j * phase)[:, None])


def shepard_bell(f: np.ndarray) -> np.ndarray:
    return np.exp(-(np.log2(np.maximum(f, 1.0) / 600.0) / 1.4) ** 2) * (f > 30.0)


def endless_staircase(stems: fx.Stems, step_sec: float = 0.42) -> np.ndarray:
    """A Shepard staircase in key: track s (s = 0..6) is the sound moved s, s +- 7, s +- 14 scale
    steps, all under one bell-shaped level over frequency; every step_sec the next track takes over
    (60 ms crossfades), so the sound climbs a scale step at a time forever while its spread over
    frequency stays put."""
    sr, x = stems.sr, stems.mix
    bell = shepard_bell(fx.bins(sr, 8192)[0])
    n, seg, fade = len(x), int(step_sec * sr), int(0.06 * sr)
    out = np.zeros_like(x)
    t = np.arange(n)
    for s in range(7):
        y = np.zeros_like(x)
        for k in (-2, -1, 0, 1, 2):
            moved = transpose_diatonic(x, sr, stems.key, s + 7 * k)[:n]
            y[:len(moved)] += moved
        y = fx.per_channel(y, 8192, 1024, lambda X, _c: X * bell[:, None])
        j = t // seg
        w = (j % 7 == s).astype(np.float64)
        w = uniform_filter1d(w, fade, mode='nearest')  # crossfades at the steps
        out += y * w[:, None]
    return out


# ---- 04 unison (chorus) --------------------------------------------------------------------

def chorus_plain(x: np.ndarray, sr: int) -> np.ndarray:
    mono, t, out = x.mean(axis=1), np.arange(len(x)) / sr, 0.6 * x
    for rate, ph, p in ((0.31, 0.0, -0.7), (0.47, 2.1, 0.0), (0.63, 4.2, 0.7)):
        tau = 0.02 + 0.004 * np.sin(2.0 * np.pi * rate * t + ph)
        out = out + 0.4 * pan_moving(read_at(mono, np.arange(len(x)) - tau * sr), p)
    return out


def detune_cents(c0: float, frac: np.ndarray, converge: bool) -> np.ndarray:
    """A grain's detune over its life: c0 throughout, or from c0 to 0 (pulled into tune)."""
    return c0 * (1.0 - frac) ** 2 if converge else np.full_like(frac, c0)


def unison(stems: fx.Stems, converge: bool) -> np.ndarray:
    """0.6 s grains, each out of tune by a random few cents (sd 18), placed at random and up to
    15 ms late; converging, each is pulled back into tune over its life."""
    sr = stems.sr
    P = Particles(stems.mix, sr, 0.6, seed=3)
    frac = np.arange(P.n) / P.n

    def grain(_k, s, _t):
        c0, x, d = P.rng.normal(0.0, 18.0), P.rng.uniform(-0.8, 0.8), int(P.rng.uniform(0.0, 0.015) * sr)
        rate = 2.0 ** (detune_cents(c0, frac, converge) / 1200.0)
        pos = np.cumsum(rate) - rate[0]
        pos -= (pos[-1] - (P.n - 1)) / 2.0  # centred: the grain stays where it was
        return pan_moving(P.read(s, pos).mean(axis=1) * P.win, x), d

    return P.render(grain)


# ---- 05 twinkle (tremolo, autopan) -------------------------------------------------------------

def tremolo_autopan(x: np.ndarray, sr: int) -> np.ndarray:
    t = np.arange(len(x)) / sr
    trem = 1.0 - 0.5 * (0.5 + 0.5 * np.sin(2.0 * np.pi * 5.0 * t))
    return pan_moving(x.mean(axis=1) * trem, 0.7 * np.sin(2.0 * np.pi * 0.25 * t))


def twinkle_depth(z: float) -> float:
    return 0.15 + 0.7 * z


def twinkle(stems: fx.Stems) -> np.ndarray:
    """0.15 s grains, each at a random place and distance, each flickering at its own rate
    (6..14 Hz) and level; the farther, the deeper the flicker (stars through more air), and a
    little quieter and darker."""
    sr = stems.sr
    P = Particles(stems.mix, sr, 0.15, seed=4)
    tt = np.arange(P.n) / sr

    def grain(_k, s, _t):
        z, x = P.rng.uniform(0.0, 1.0), P.rng.uniform(-1.0, 1.0)
        flick = 1.0 + twinkle_depth(z) * np.sin(2.0 * np.pi * P.rng.uniform(6.0, 14.0) * tt + P.rng.uniform(0.0, 2.0 * np.pi))
        g = 10.0 ** ((P.rng.normal(0.0, 2.0 + 5.0 * z) - 6.0 * z) / 20.0)
        y = P.slice(s).mean(axis=1) * P.win * flick * g
        a = np.exp(-2.0 * np.pi * 16000.0 * 0.25 ** z / sr)
        return pan_moving(lfilter([1.0 - a], [1.0, -a], y), x), 0

    return P.render(grain)


# ---- 06 spectral mosaic (bitcrusher) -----------------------------------------------------------

def bitcrush(x: np.ndarray, bits: int = 6, hold: int = 8) -> np.ndarray:
    peak = np.abs(x).max() or 1.0
    levels = 2 ** (bits - 1)
    y = np.round(x / peak * levels) / levels * peak
    return np.repeat(y[::hold], hold, axis=0)[:len(x)]


def cell_levels(mag: np.ndarray, cell: np.ndarray, counts: np.ndarray, step_db: float) -> np.ndarray:
    """Each bin at its cell's mean level, rounded to step_db steps."""
    mean = (np.bincount(cell, weights=mag, minlength=len(counts)) / counts)[cell]
    return 10.0 ** (np.round(20.0 * np.log10(np.maximum(mean, 1e-9)) / step_db) * step_db / 20.0)


def mosaic(x: np.ndarray, sr: int, key: Key, coarse: bool) -> np.ndarray:
    """The spectrum in coarse cells: each cell one note in key (coarse: two neighbouring notes), its
    bins all at the cell's mean level, held 2 frames (coarse 4, ~93 ms), levels in 6 dB steps
    (coarse 10 dB); phases kept. Below 100 Hz every bin is its own cell."""
    n_fft, hop = 4096, 1024
    f, m = fx.bins(sr, n_fft)
    target = snap_midi_array(m, key)
    degree = np.unique(target, return_inverse=True)[1]
    cell = (degree // 2 if coarse else degree).astype(np.int64)
    cell = np.where(f < 100.0, -1 - np.arange(len(f)), cell)
    inv = np.unique(cell, return_inverse=True)[1]
    cells = inv.max() + 1
    hold, step = (4, 10.0) if coarse else (2, 6.0)
    counts = np.maximum(np.bincount(inv, minlength=cells), 1)

    def fn(X, _c):
        mag = np.abs(X)
        Y = np.empty_like(X)
        levels = None
        for j in range(X.shape[1]):
            if j % hold == 0:
                levels = cell_levels(mag[:, j], inv, counts, step)
            Y[:, j] = levels * np.exp(1j * np.angle(X[:, j]))
        return Y

    return fx.per_channel(x, n_fft, hop, fn)


# ---- 07 in-key resonance (filter sweep) --------------------------------------------------------

def resonance_centres(frames: int, hop: int, sr: int, key: Key | None) -> np.ndarray:
    """The resonance's pitch per frame: MIDI 52 up to 88 and back every 9.6 s (about four notes in
    key a second); with a key, held on the nearest note in key and gliding there in 12 ms."""
    t = np.arange(frames) * hop / sr
    mc = 52.0 + 36.0 * (0.5 - 0.5 * np.cos(2.0 * np.pi * t / 9.6))
    if key is None:
        return mc
    held = snap_midi_array(mc, key).astype(np.float64)
    a = np.exp(-hop / (0.012 * sr))
    return lfilter([1.0 - a], [1.0, -a], held, zi=[held[0] * a])[0]


def resonance(x: np.ndarray, sr: int, key: Key | None) -> np.ndarray:
    n_fft, hop = 4096, 512
    _f, m = fx.bins(sr, n_fft)
    mc = resonance_centres(-(-len(x) // hop) + 1, hop, sr, key)
    k = np.arange(len(m), dtype=np.float64)
    # 0.45 semitones wide, but never narrower than the bins (below ~200 Hz a bin is over a semitone)
    width = np.maximum(0.45, 0.8 * 12.0 * np.log2((k + 1.0) / np.maximum(k, 1.0)))[:, None]
    return fx.per_channel(x, n_fft, hop, lambda X, _c: X * (0.3 + 3.2 * np.exp(-((m[:, None] - mc[None, :X.shape[1]]) / width) ** 2)))


# ---- 08 gravity well (tape stop) ---------------------------------------------------------------

def tape_stop(x: np.ndarray, sr: int, stops=(4.8, 9.6, 15.6)) -> np.ndarray:
    """The whole sound slowing to a stop over the 0.6 s before each of these times, then playing on
    from there (faded back in over 20 ms)."""
    t = np.arange(len(x)) / sr
    pos, gain = t * sr, np.ones(len(x))
    for ts in stops:
        a, b = int((ts - 0.6) * sr), min(int(ts * sr), len(x))
        if b <= a:
            continue
        r = (1.0 - (t[a:b] - t[a]) / 0.6) ** 1.5
        pos[a:b] = a + np.cumsum(r) - r[0]
        gain[a:b] = np.sqrt(r)
        c = min(len(x), b + int(0.02 * sr))
        gain[b:c] *= np.linspace(0.0, 1.0, c - b, endpoint=False)
    return read_at(x, pos) * gain[:, None]


def well_pull(x: float, well: float = 0.55, width: float = 0.28) -> float:
    return float(np.exp(-((x - well) / width) ** 2))


def well_rate(q: float, frac: np.ndarray) -> np.ndarray:
    """A grain's playback rate over its life at pull q: down to 1 - 0.55 q by its end."""
    return 1.0 - 0.55 * q * frac ** 1.3


def gravity_well(stems: fx.Stems) -> np.ndarray:
    """0.5 s grains at random places; a well to the right (0.55). The nearer a grain, the more it
    slows (to 0.45 of its speed by its end, its pitch some 14 semitones down), slides towards the
    well and fades, as if pulled in;
    grains far from it play on unchanged."""
    sr = stems.sr
    P = Particles(stems.mix, sr, 0.5, seed=5)
    frac = np.arange(P.n) / P.n

    def grain(_k, s, _t):
        x = P.rng.uniform(-1.0, 1.0)
        q = well_pull(x)
        rate = well_rate(q, frac)
        y = P.read(s, np.cumsum(rate) - rate[0]).mean(axis=1) * P.win * (1.0 - 0.6 * q * frac ** 2)
        return pan_moving(y, x + (0.55 - x) * q * frac), 0

    return P.render(grain)


# ---- 09 orbit and Doppler (rotary speaker) -----------------------------------------------------

def leslie(x: np.ndarray, sr: int) -> np.ndarray:
    t = np.arange(len(x)) / sr
    th = 2.0 * np.pi * 5.7 * t
    y = read_at(x.mean(axis=1), np.arange(len(x)) - (0.0012 + 0.0004 * np.sin(th)) * sr) * (1.0 + 0.25 * np.sin(th))
    return pan_moving(y, 0.6 * np.cos(th))


def orbit_path(r: float, w: float, ph: float, t: np.ndarray, d0: float = 3.0):
    """A point circling at radius r (m) and w (rad/s) round a centre d0 m ahead: its sideways place
    and its distance."""
    th = ph + w * t
    side, ahead = r * np.cos(th), d0 + r * np.sin(th)
    return side, np.hypot(side, ahead)


def orbit(stems: fx.Stems, doppler: bool) -> np.ndarray:
    """0.8 s grains, each circling the cloud's centre 3 m ahead at its own radius (0.6..1.8 m),
    speed (0.3..0.6 turns a second) and phase: it moves left and right and nearer and farther
    (louder and quieter); with Doppler its distance is also a delay, so coming nearer it is a
    little higher, going away a little lower."""
    sr = stems.sr
    P = Particles(stems.mix, sr, 0.8, seed=6)
    i = np.arange(P.n, dtype=np.float64)

    def grain(_k, s, t):
        start = t - P.n / (2.0 * sr)
        side, dist = orbit_path(P.rng.uniform(0.6, 1.8), 2.0 * np.pi * P.rng.uniform(0.3, 0.6), P.rng.uniform(0.0, 2.0 * np.pi), start + i / sr)
        pos = i - (dist - 3.0) / SPEED_OF_SOUND * sr if doppler else i
        y = P.read(s, pos).mean(axis=1) * P.win * (3.0 / dist)
        return pan_moving(y, np.clip(side / 2.5, -1.0, 1.0)), 0

    return P.render(grain)


# ---- 10 fog sublimation (shimmer) ---------------------------------------------------------------

def shimmer_plain(x: np.ndarray, sr: int, level: float) -> np.ndarray:
    rev = fx.plain_reverb(x, sr)
    octave = transpose_chromatic(rev, sr, 12)[:len(x)]
    return x + fx.scaled_to(rev, sr, level * 0.5) + fx.scaled_to(octave, sr, level * 0.35)


# ---- 11 density compression (compressor) ---------------------------------------------------------

def frame_levels(x: np.ndarray, sr: int) -> np.ndarray:
    n = int(0.05 * sr)
    frames = len(x) // n
    return 10.0 * np.log10((x[:frames * n] ** 2).mean(axis=1).reshape(frames, n).mean(axis=1) + 1e-12)


def compressor(x: np.ndarray, sr: int, threshold: float, ratio: float = 4.0) -> np.ndarray:
    """A plain compressor (RMS over 64 samples, 10 ms attack, 150 ms release)."""
    block = 64
    blocks = len(x) // block
    level = 10.0 * np.log10((x[:blocks * block] ** 2).mean(axis=1).reshape(blocks, block).mean(axis=1) + 1e-12)
    want = np.maximum(0.0, level - threshold) * (1.0 - 1.0 / ratio)
    att, rel = np.exp(-block / (0.01 * sr)), np.exp(-block / (0.15 * sr))
    gr, g = np.empty(blocks), 0.0
    for b in range(blocks):
        c = att if want[b] > g else rel
        g = c * g + (1.0 - c) * want[b]
        gr[b] = g
    gain = np.interp(np.arange(len(x)), np.arange(blocks) * block + block / 2, 10.0 ** (-gr / 20.0))
    return x * gain[:, None]


def kept_power(level: float, threshold: float, ratio: float = 4.0) -> float:
    """The share of the power a compressor would leave at this level (dB)."""
    return float(10.0 ** (-max(0.0, level - threshold) * (1.0 - 1.0 / ratio) / 10.0))


def density_plan(power: float) -> tuple[float, float]:
    """For a share `power` of the power to keep, no grain made louder: the share of grains kept (q)
    and each kept grain's window width (w, a share of the full length). Hann windows of width w
    kept at random at 75 % overlap leave q^2 w^2 + 0.375 w q (1 - q) of the power on average (the
    steady part plus the gaps'); w = max(0.5, power^0.25) and q solves that."""
    if power >= 1.0:
        return 1.0, 1.0
    w = max(0.5, power ** 0.25)
    a2, b = w * w - 0.375 * w, 0.375 * w
    q = (-b + np.sqrt(b * b + 4.0 * a2 * power)) / (2.0 * a2)
    return float(min(1.0, q)), float(w)


def density(stems: fx.Stems, threshold: float, ratio: float = 4.0) -> np.ndarray:
    """80 ms grains; above the threshold fewer grains are kept and the kept ones are shorter
    (density_plan), leaving on average the power a compressor would, with no grain louder than it
    was: the loud parts thin out instead of being pressed down."""
    sr = stems.sr
    P = Particles(stems.mix, sr, 0.08, seed=7)

    def grain(_k, s, _t):
        seg = P.slice(s)
        keep, width = density_plan(kept_power(10.0 * np.log10((seg ** 2).mean() + 1e-12), threshold, ratio))
        if P.rng.random() > keep:
            return np.zeros((1, 2)), 0
        m = max(8, int(P.n * width))
        w = np.zeros(P.n)
        a = (P.n - m) // 2
        w[a:a + m] = np.hanning(m + 1)[:-1]
        return seg * w[:, None], 0

    return P.render(grain)


# ---- the folders ---------------------------------------------------------------------------------

def run(stems: fx.Stems, out: Path) -> None:
    sr, key, mix = stems.sr, stems.key, stems.mix
    level = fx.gated_rms(mix, sr)

    def wet(y, amount=0.5):
        return fx.scaled_to(y, sr, level * amount)

    def folder(name, items):
        g = fx.Group(out / name, stems, mix)
        for label, make in items:
            g.add(label, make())
        g.write()

    folder('01_干涉条纹（相位器）', [('普通相位（所有粒子同一相位）', lambda: interference(stems, False)),
                                  ('干涉条纹（相位随左右位置错开）', lambda: interference(stems, True))])
    folder('02_地面反射（镶边）', [('普通镶边', lambda: flanger_plain(mix, sr)),
                                ('下落镶边（每个粒子从高处落下）', lambda: floor_reflection(stems, False)),
                                ('调内版（时间差对准调内音）', lambda: floor_reflection(stems, True))])
    folder('03_无尽阶梯（移频）', [('普通移频', lambda: frequency_shift(mix, sr)),
                                ('无尽阶梯（每 0.42 秒上一级）', lambda: endless_staircase(stems))])
    folder('04_齐唱（合唱）', [('普通合唱', lambda: chorus_plain(mix, sr)),
                              ('粒子各自跑调（不拉准）', lambda: unison(stems, False)),
                              ('齐唱（每个粒子慢慢拉准）', lambda: unison(stems, True))])
    folder('05_星光闪烁（颤音和自动声像）', [('普通颤音加自动声像', lambda: tremolo_autopan(mix, sr)),
                                       ('星光闪烁', lambda: twinkle(stems))])
    folder('06_频谱马赛克（比特破碎）', [('普通比特破碎', lambda: bitcrush(mix)),
                                     ('频谱马赛克（细）', lambda: mosaic(mix, sr, key, False)),
                                     ('频谱马赛克（粗）', lambda: mosaic(mix, sr, key, True))])
    folder('07_调内共振（滤波扫频）', [('普通扫频', lambda: resonance(mix, sr, None)),
                                    ('调内共振（只停在调内音上）', lambda: resonance(mix, sr, key))])
    folder('08_引力井（磁带停止）', [('普通磁带停止', lambda: tape_stop(mix, sr)),
                                  ('引力井（只有靠近井的粒子被吸走）', lambda: gravity_well(stems))])
    folder('09_自转与多普勒（旋转扬声器）', [('普通旋转扬声器', lambda: leslie(mix, sr)),
                                       ('粒子自转（没有多普勒）', lambda: orbit(stems, False)),
                                       ('粒子自转加多普勒', lambda: orbit(stems, True))])
    folder('10_雾的升华（闪光混响）', [('普通混响加闪光', lambda: shimmer_plain(mix, sr, level)),
                                    ('雾（不升华，对照）', lambda: mix + wet(fx.scatter(mix, sr, key), 0.7)),
                                    ('雾的升华', lambda: mix + wet(fx.scatter(mix, sr, key, rise_sec=1.5), 0.7))])
    levels = frame_levels(mix, sr)
    threshold = float(np.percentile(levels[levels > levels.max() - 40.0], 70)) - 6.0
    folder('11_密度压缩（压缩器）', [('普通压缩（被压扁、有呼吸感）', lambda: compressor(mix, sr, threshold)),
                                  ('密度压缩（变稀疏）', lambda: density(stems, threshold))])


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('stems_a', type=Path)
    ap.add_argument('stems_b', type=Path)
    ap.add_argument('out', type=Path)
    args = ap.parse_args(argv)
    for folder, name in ((args.stems_a, 'A'), (args.stems_b, 'B')):
        t0 = time.time()
        stems = fx.Stems(folder, name)
        print(f'{name}: {folder}, key {stems.key.root_pc} {stems.key.mode}, {len(stems.mix) / stems.sr:.1f} s at {stems.sr} Hz')
        run(stems, args.out)
        print(f'{name}: {time.time() - t0:.0f} s')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
