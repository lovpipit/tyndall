"""Listening demos, "not only in key" (2026-11-09; ARCHITECTURE §12.12): ten candidates for effects
that leave the key, sound like effects, or glitch. The user found the gravity well's fall
inaudible and the glass bland; everything so far stays in key.

How the sound is made (as the third batch, run_fx_demo3.Cloud): the body (the render without its
attacks) is cut into grains, each read from a place shifted at random (+-SPRAY) and placed left or
right at random (x in -1..1); the attacks are added back untouched. The room's objects sit right
of centre, so the left of the image stays dry and the right shows what they do:
- the well at WELL_X, pulling by a bell of width WELL_W (about 60 % of the grains pulled by 0.3 or
  more);
- one glass at GLASS_X, radius GLASS_R (whole inside 70 % of it, fading to its edge; about half
  the grains).
The glitches are per grain, by probability (each grain rolls its own dice).

Candidates:
- well: black hole (Free) - pulled grains live longer (time slows near it), dive up to two
  octaves, slide to it, and near its centre stick and flutter; in-key fall (Key) - pulled grains
  fall by scale steps, read from the engine's own renders moved by scale steps (fxsteps).
- glass: talking (formants sharp, a vowel per eighth note, at full level); frosted (a lasting,
  blurred ghost of each grain); shattered (grains broken into 15-40 ms shards thrown about, some
  reversed or an octave up); shift (every partial moved by the same number of hertz: inharmonic).
- glitch: ratchet (a grain repeated 2-8 times on 1/32 or 1/64 notes; also once with the attacks
  repeated too: in the plug-in they skip the particle effects); jump (grains read from
  anywhere in the phrase); crush (each grain its own sample rate and bit depth); zip (each grain
  sweeps quickly up or down).
For comparison, the plug-in's well (80 ms grains) and glass (vowel a, made up to -3 dB) as they
are now.

Usage: python run_wild_demo.py <stems A> <stems B> <steps A> <steps B> <output folder>
(stems: gss_render_compare fxstems; steps: gss_render_compare fxsteps, as run_fx_demo3.)
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
from scipy.ndimage import uniform_filter1d
from scipy.signal import hilbert

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_fx_demo as fx  # noqa: E402
import run_fx_demo3 as fx3  # noqa: E402
from gss.scale import Key, degree_offset  # noqa: E402

BASE = 0.15    # an untouched grain (s)
SPRAY = 0.06   # its read place shifted by up to this (s)
WELL_X, WELL_W = 0.35, 0.55
GLASS_X, GLASS_R = 0.3, 0.6

place = fx3.place


class Cloud(fx3.Cloud):
    """run_fx_demo3.Cloud, its grains free to run longer than four grain lengths (a pulled grain,
    a ghost, shards, repeats: up to about a second); what runs past the phrase's end is cut."""

    def render(self, grain) -> np.ndarray:
        n = self.n
        out = np.zeros((self.length + 4 * n + int(1.5 * self.sr), 2))
        for k, s in enumerate(self.starts):
            jitter = int(self.rng.integers(-self.spray, self.spray + 1)) if self.spray else 0
            start = int(s - n + self.lead + jitter)
            y, offset = grain(k, start, (s + n / 2 - n) / self.sr)
            a = int(s + offset)
            if a < 0:
                y, a = y[-a:], 0
            y = y[:len(out) - a]
            out[a:a + len(y)] += y
        return out[n:n + self.length] / np.sqrt(1.5)


def cloud(body: np.ndarray, sr: int, seed: int, seconds: float = BASE) -> Cloud:
    return Cloud(body, sr, seconds, seed, spray=SPRAY)


def plain(C: Cloud, s: int) -> np.ndarray:
    return C.slice(s) * C.win[:, None]


def tukey(m: int, rise: float, fall: float) -> np.ndarray:
    """1 in the middle, sin^2 rise over the first `rise` of it and fall over the last `fall` (so the
    end of a grain is heard, unlike under a Hann window)."""
    w = np.ones(m)
    a, b = max(1, int(rise * m)), max(1, int(fall * m))
    w[:a] = np.sin(0.5 * np.pi * np.arange(a) / a) ** 2
    w[m - b:] = np.cos(0.5 * np.pi * (np.arange(b) + 1) / b) ** 2
    return w


def well_q(x: float, well=(WELL_X, WELL_W)) -> float:
    return float(np.exp(-((x - well[0]) / well[1]) ** 2))


def glass_share(x: float, glass=(GLASS_X, GLASS_R)) -> float:
    d = abs(x - glass[0]) / glass[1]
    return 1.0 if d <= 0.7 else max(0.0, (1.0 - d) / 0.3)


def take(src: np.ndarray, start: int, m: int) -> np.ndarray:
    """m samples of a padded source from start (zeros past its end)."""
    y = np.zeros((m, 2))
    a, b = max(0, start), min(len(src), start + m)
    if b > a:
        y[a - start:b - start] = src[a:b]
    return y


# ---- the reference and the plug-in as it is ------------------------------------------------------

def baseline(body: np.ndarray, sr: int) -> np.ndarray:
    C = cloud(body, sr, 20)
    return C.render(lambda _k, s, _t: (place(plain(C, s), C.rng.uniform(-1.0, 1.0)), 0))


def plugin_well(body: np.ndarray, sr: int, well=(WELL_X, WELL_W)) -> np.ndarray:
    """The plug-in's well now (Placement.h): 80 ms grains (shape 0.3), Pull 80 %, the rate down to
    1 - 0.55 q by the end (f^1.3), sliding, fading 1 - 0.6 q f^2, under a Hann window."""
    C = cloud(body, sr, 21, 0.08)
    f = np.arange(C.n) / C.n

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        q = 0.8 * well_q(x, well)
        if q < 0.01:
            return place(plain(C, s), x), 0
        rate = 1.0 - 0.55 * q * f ** 1.3
        y = C.read(s, np.cumsum(rate) - rate[0]) * (C.win * (1.0 - 0.6 * q * f ** 2))[:, None]
        return place(y, x + (well[0] - x) * q * f), 0

    return C.render(grain)


# ---- the well -------------------------------------------------------------------------------------

def matched(power: np.ndarray, n: int) -> float:
    """The gain giving a grain whose window has these squares (summed over its length) the energy
    of an untouched one (n samples under Hann, which the cloud's level assumes): a longer grain or
    a fuller window is not louder, only longer."""
    return float(np.sqrt(0.375 * n / max(float(np.sum(power)), 1e-12)))


def black_hole(body: np.ndarray, sr: int, well=(WELL_X, WELL_W)) -> np.ndarray:
    """A pulled grain lives 1 + 3q times longer (0.6 s at the centre), its rate falling to
    1 - 0.75 q (two octaves down at the centre; f^0.8, so it drops early), sliding to the well and
    fading a little; heard to its end (a short fade-out, not a Hann window); as much energy as an
    untouched grain. Near the centre (q > 0.5) it sticks for the last quarter of its life: two
    heads loop 30 ms of it half a loop apart, each under sin^2 (neither clicks where it jumps
    back), the second at 0.3: a flutter, still sinking."""
    C = cloud(body, sr, 22)
    loop = int(0.03 * sr)

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        q = well_q(x, well)
        if q < 0.05:
            return place(plain(C, s), x), 0
        m = int(C.n * (1.0 + 3.0 * q))
        f = np.arange(m) / m
        rate = 1.0 - 0.75 * q * f ** 0.8
        pos = np.cumsum(rate) - rate[0]
        w = tukey(m, 0.06, 0.12) * (1.0 - 0.35 * q * f ** 2)
        if q <= 0.5:
            return place(C.read(s, pos) * (w * matched(w ** 2, C.n))[:, None], x + (well[0] - x) * q * f), 0
        h = int(0.75 * m)
        k = np.arange(m - h)
        ua, ub = (k + loop // 2) % loop, k % loop  # (head a goes on from where the grain is: at its loudest)
        base, second = pos[h], pos.copy()
        pos[h:] = base + (ua - loop // 2) * rate[h:]
        second[h:] = base + (ub - loop // 2) * rate[h:]
        wa, wb = np.ones(m), np.zeros(m)
        wa[h:] = np.sin(np.pi * ua / loop) ** 2
        wb[h:] = 0.3 * np.sin(np.pi * ub / loop) ** 2
        g = matched((w * wa) ** 2 + (w * wb) ** 2, C.n)
        y = C.read(s, pos) * (g * w * wa)[:, None] + C.read(s, second) * (g * w * wb)[:, None]
        return place(y, x + (well[0] - x) * q * f), 0

    return C.render(grain)


def fall_schedule(m: int, q: float) -> tuple[np.ndarray, int]:
    """Which step each of a pulled grain's m samples is on (0: where it was) and how many it falls
    (1 + 6q: an octave at the centre): each step sooner than the last (as if accelerating), all
    within 80 % of its life, the lowest held for the rest."""
    steps = int(round(1 + 6 * q))
    edges = 0.8 * (np.arange(1, steps + 1) / (steps + 1)) ** 0.6
    return np.searchsorted(edges, np.arange(m) / m, side='right'), steps


def fallen(srcs: dict[int, np.ndarray], s: int, m: int, q: float, xfade: int) -> np.ndarray:
    """A pulled grain's sound (no window yet): step j read from srcs[-j] (the body moved j scale
    steps down), xfade-sample crossfades between steps."""
    at, steps = fall_schedule(m, q)
    y = np.zeros((m, 2))
    for j in range(steps + 1):
        wj = uniform_filter1d((at == j).astype(np.float64), xfade, mode='nearest')
        if wj.max() > 1e-9:
            y += take(srcs[-j], s, m) * wj[:, None]
    return y


def fall_in_key(bodies: dict[int, np.ndarray], sr: int, well=(WELL_X, WELL_W)) -> np.ndarray:
    """bodies[-j]: the body moved j scale steps down by the engine (0..-7). A pulled grain lives
    1 + 3.5q times longer (about 0.68 s at the centre) and falls by fall_schedule, 8 ms crossfades;
    slides to the well; as much energy as an untouched grain."""
    C = cloud(bodies[0], sr, 23)
    lead, tail = C.lead, 2 * C.n + C.spray
    srcs = {j: np.vstack([np.zeros((lead, 2)), b, np.zeros((tail, 2))]) for j, b in bodies.items()}
    xfade = max(1, int(0.008 * sr))

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        q = well_q(x, well)
        if q < 0.05:
            return place(plain(C, s), x), 0
        m = int(C.n * (1.0 + 3.5 * q))
        f = np.arange(m) / m
        w = tukey(m, 0.06, 0.15) * (1.0 - 0.3 * q * f ** 2)
        y = fallen(srcs, s, m, q, xfade) * (w * matched(w ** 2, C.n))[:, None]
        return place(y, x + (well[0] - x) * q * f), 0

    return C.render(grain)


# ---- the glass ------------------------------------------------------------------------------------

VOWELS = {'a': (800, 1150, 2900), 'e': (400, 1600, 2700), 'i': (270, 2140, 2950), 'o': (450, 800, 2830), 'u': (325, 700, 2530)}
TALK = 'aiueo'


def formant_gain(f: np.ndarray, centres, widths, gains, floor: float) -> np.ndarray:
    g = np.full_like(f, floor)
    for c, b, a in zip(centres, widths, gains):
        g += a / (1.0 + ((f - c) / (0.5 * b)) ** 2)
    return g


def filtered_grains(body: np.ndarray, sr: int, seed: int, gain_at, share_of, level: float, glass, even_power: bool) -> np.ndarray:
    """Each grain in the glass filtered by gain_at(t) (its spectrum times it, the grain padded so
    the resonances ring out), each channel's energy made level x the grain's; share_of(g) of it
    replaces the grain (g: how far inside the glass it is). even_power: the two blended by power
    (no dip at the glass's edge), else by amplitude (as the plug-in splits a grain now)."""
    C = cloud(body, sr, seed)
    n, pad = C.n, C.n // 2
    freqs = np.fft.rfftfreq(2 * n, 1.0 / sr)

    def grain(_k, s, t):
        x = C.rng.uniform(-1.0, 1.0)
        share = share_of(glass_share(x, glass))
        buf = np.zeros((2 * n, 2))
        buf[pad:pad + n] = plain(C, s)
        if share <= 0.0:
            return place(buf, x), -pad
        wet = np.fft.irfft(np.fft.rfft(buf, axis=0) * gain_at(t, freqs)[:, None], 2 * n, axis=0)
        e_in, e_out = (buf ** 2).sum(axis=0), (wet ** 2).sum(axis=0)
        wet *= np.where(e_out > 1e-20, np.sqrt(level * e_in / np.maximum(e_out, 1e-30)), 0.0)
        dry_gain, wet_gain = (np.sqrt(1.0 - share), np.sqrt(share)) if even_power else (1.0 - share, share)
        return place(dry_gain * buf + wet_gain * wet, x), -pad

    return C.render(grain)


def plugin_glass(body: np.ndarray, sr: int, glass=(GLASS_X, GLASS_R)) -> np.ndarray:
    """The plug-in's glass now (Glass.h): vowel a (800 / 1150 / 2900 Hz, 80 / 90 / 120 Hz wide, the
    higher ones lighter), made up to about -3 dB of what goes in, Amount 80 % (76 % coloured),
    split by amplitude."""
    a = formant_gain
    gain = lambda _t, f: a(f, VOWELS['a'], (80, 90, 120), (1.0, 0.7, 0.45), 0.0)  # noqa: E731
    return filtered_grains(body, sr, 24, gain, lambda g: 0.76 * g, 0.5, glass, even_power=False)


def talking_vowel(t: float, beat: float) -> np.ndarray:
    """The formants at time t: a vowel per eighth note (a i u e o ...), gliding to it over the
    first 35 % of the eighth."""
    e = beat / 2.0
    i = int(np.floor(t / e))
    glide = min(1.0, (t / e - i) / 0.35)
    glide = glide * glide * (3.0 - 2.0 * glide)
    now, before = np.array(VOWELS[TALK[i % len(TALK)]], float), np.array(VOWELS[TALK[(i - 1) % len(TALK)]], float)
    return before + (now - before) * glide


def talking_glass(body: np.ndarray, sr: int, beat: float, glass=(GLASS_X, GLASS_R)) -> np.ndarray:
    """Sharper vowels that change every eighth note, the grain wholly coloured inside the glass and
    as loud as it came in (blended by power towards the glass's edge)."""
    gain = lambda t, f: formant_gain(f, talking_vowel(max(t, 0.0), beat), (90, 110, 150), (1.0, 0.8, 0.5), 0.01)  # noqa: E731
    return filtered_grains(body, sr, 25, gain, lambda g: g, 1.0, glass, even_power=True)


def frosted(body: np.ndarray, sr: int, glass=(GLASS_X, GLASS_R)) -> np.ndarray:
    """A grain in the glass leaves a ghost: its spectrum blurred (9 bins of 8192), noise of that
    colour (random phases), 40 ms in, dying over 0.3 s (0.9 s long), a little wider; the grain
    itself kept at 1 - 0.6 g."""
    C = cloud(body, sr, 26)
    n = C.n
    nf, nl, ls = 1 << int(np.ceil(np.log2(n))), 1 << 16, int(0.9 * sr)
    fq, fl = np.fft.rfftfreq(nf, 1.0 / sr), np.fft.rfftfreq(nl, 1.0 / sr)
    tt = np.arange(ls) / sr
    env = np.exp(-tt / 0.3) * np.sin(0.5 * np.pi * np.minimum(1.0, tt / 0.04)) ** 2
    late = int(0.03 * sr)

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        g = glass_share(x, glass)
        y = plain(C, s)
        if g < 0.05:
            return place(y, x), 0
        mag = uniform_filter1d(np.abs(np.fft.rfft(y, nf, axis=0)), 9, axis=0)
        ghost = np.empty((ls, 2))
        for c in range(2):
            m = np.interp(fl, fq, mag[:, c])
            ghost[:, c] = np.fft.irfft(m * np.exp(2j * np.pi * C.rng.random(len(m))), nl)[:ls]
        e = (ghost ** 2).mean()
        if e > 1e-20:
            ghost *= np.sqrt((y ** 2).mean() / e)
        out = np.zeros((late + ls, 2))
        out[:n] += place(y * (1.0 - 0.6 * g), x)
        out[late:] += place(ghost * (0.7 * g * env)[:, None], float(np.clip(x + C.rng.uniform(-0.4, 0.4), -1.0, 1.0)))
        return out, 0

    return C.render(grain)


def shattered(body: np.ndarray, sr: int, glass=(GLASS_X, GLASS_R)) -> np.ndarray:
    """A grain in the glass breaks: 0.2 s of its sound cut into 15-40 ms shards (1.5 ms edges, so
    they click a little), each kept with 70 % chance, thrown -20..+300 ms and anywhere left to
    right, +-4 dB, reversed (45 %) or an octave up (20 %); the grain itself kept at 1 - g."""
    C = cloud(body, sr, 27)
    n, piece_len, head = C.n, int(0.2 * sr), int(0.03 * sr)
    edge = max(2, int(0.0015 * sr))

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        g = glass_share(x, glass)
        y = plain(C, s)
        if g < 0.05:
            return place(y, x), 0
        piece = C.read(s, np.arange(piece_len, dtype=np.float64))
        out = np.zeros((head + int(0.35 * sr) + piece_len, 2))
        out[head:head + n] += place(y * (1.0 - g), x)
        a = 0
        while a < piece_len:
            length = min(int(C.rng.uniform(0.015, 0.04) * sr), piece_len - a)
            if length < 4 * edge:
                break
            roll = C.rng.random(4)
            if roll[0] < 0.7:
                shard = C.read(s, a + 2.0 * np.arange(length // 2)) if roll[1] < 0.2 else piece[a:a + length].copy()
                if roll[2] < 0.45:
                    shard = shard[::-1]
                w = np.ones(len(shard))
                w[:edge], w[-edge:] = np.linspace(0.0, 1.0, edge), np.linspace(1.0, 0.0, edge)
                at = head + int(C.rng.uniform(-0.02, 0.3) * sr)
                gain = 0.5 * g * 10.0 ** (C.rng.uniform(-4.0, 4.0) / 20.0)
                out[at:at + len(shard)] += place(shard * (w * gain)[:, None], C.rng.uniform(-1.0, 1.0))
            a += length
        return out, -head

    return C.render(grain)


def shifted(body: np.ndarray, sr: int, hz: float | None, glass=(GLASS_X, GLASS_R)) -> np.ndarray:
    """A grain in the glass has every partial moved by hz (single-sideband, the phase on the
    phrase's clock, so grains together shift alike); hz None: each grain its own, -250..+350 Hz.
    Blended with the grain by power towards the glass's edge."""
    C = cloud(body, sr, 28)
    n, pad = C.n, C.n // 2
    i = np.arange(2 * n) / sr

    def grain(_k, s, t):
        x = C.rng.uniform(-1.0, 1.0)
        g = glass_share(x, glass)
        d = hz if hz is not None else C.rng.uniform(-250.0, 350.0)
        buf = np.zeros((2 * n, 2))
        buf[pad:pad + n] = plain(C, s)
        if g < 0.05:
            return place(buf, x), -pad
        t0 = t - 0.5 * n / sr - pad / sr  # (where the padded grain begins in the phrase)
        moved = np.real(hilbert(buf, axis=0) * np.exp(2j * np.pi * d * (t0 + i))[:, None])
        return place(np.sqrt(1.0 - g) * buf + np.sqrt(g) * moved, x), -pad

    return C.render(grain)


# ---- the glitches (each grain its own dice) -------------------------------------------------------

def ratchet(body: np.ndarray, sr: int, beat: float, p: float = 0.3, attacks: bool = False) -> np.ndarray:
    """With chance p a grain becomes a piece of 60 ms (or 90 % of the step, if shorter: 34 ms on
    1/64 notes at 100 BPM; 5 % edges) played 2-8 times on 1/32 notes (60 %) or 1/64 notes, each
    0.88 of the last, a little left and right in turn. attacks: the attacks'
    stream instead of the body: grains not moved in time nor placed (the attacks as they are where
    no grain repeats), the sum made back to the stream's level."""
    C = Cloud(body, sr, BASE, 29, spray=0.0 if attacks else SPRAY)

    def grain(_k, s, _t):
        x = 0.0 if attacks else C.rng.uniform(-1.0, 1.0)
        if C.rng.random() >= p:
            return place(plain(C, s), x), 0
        times = int(C.rng.integers(2, 9))
        step = beat / 8.0 if C.rng.random() < 0.6 else beat / 16.0
        length = int(min(0.06, 0.9 * step) * sr)
        piece = C.read(s, np.arange(length, dtype=np.float64)) * tukey(length, 0.05, 0.05)[:, None]
        hop = int(step * sr)
        out = np.zeros((hop * (times - 1) + length, 2))
        for r in range(times):
            out[r * hop:r * hop + length] += place(piece * 0.88 ** r, float(np.clip(x + (0.3 if r % 2 else -0.3), -1.0, 1.0)))
        return out, 0

    y = C.render(grain)
    return y * (np.sqrt(1.5) / 2.0) if attacks else y  # (unmoved Hann grains at 75 % add up to 2, coherently)


def jump(body: np.ndarray, sr: int, p: float = 0.35) -> np.ndarray:
    """With chance p a grain (0.2 s, Hann, the energy of an untouched one) is read from anywhere in
    the phrase that sounds (within 30 dB of its loudest 50 ms) instead of from where the phrase is,
    placed anywhere."""
    C = cloud(body, sr, 30)
    m, hop = int(0.2 * sr), int(0.05 * sr)
    frames = len(body) // hop
    power = (body[:frames * hop] ** 2).mean(axis=1).reshape(frames, hop).mean(axis=1)
    loud = np.flatnonzero(power > power.max() * 1e-3) if frames else np.array([0])
    win = np.hanning(m + 1)[:-1]
    win *= matched(win ** 2, C.n)

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        if C.rng.random() >= p:
            return place(plain(C, s), x), 0
        b = int(C.rng.choice(loud)) * hop + int(C.rng.integers(0, hop))
        y = C.read(C.lead + b - m // 2, np.arange(m, dtype=np.float64)) * win[:, None]
        return place(y, C.rng.uniform(-1.0, 1.0)), (C.n - m) // 2

    return C.render(grain)


def crush(body: np.ndarray, sr: int, p: float = 0.4) -> np.ndarray:
    """With chance p a grain is held every D samples (D 3..28, log-even; no filter, so it aliases)
    and kept to 4..9 bits of its own peak."""
    C = cloud(body, sr, 31)
    i = np.arange(C.n)

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        if C.rng.random() >= p:
            return place(plain(C, s), x), 0
        d, bits = np.exp(C.rng.uniform(np.log(3.0), np.log(28.0))), C.rng.uniform(4.0, 9.0)
        held = C.slice(s)[(np.floor(i / d) * d).astype(np.int64)]
        peak = np.abs(held).max()
        if peak > 0.0:
            levels = 2.0 ** (bits - 1.0)
            held = np.round(held / peak * levels) / levels * peak
        return place(held * C.win[:, None], x), 0

    return C.render(grain)


def zip_grains(body: np.ndarray, sr: int, p: float = 0.45) -> np.ndarray:
    """With chance p a grain (0.18 s, heard to its end, the energy of an untouched one) sweeps up or
    down by 7..19 semitones, quicker towards its end (f^1.6)."""
    C = cloud(body, sr, 32)
    m = int(0.18 * sr)
    f = np.arange(m) / m
    w = tukey(m, 0.08, 0.2)
    w *= matched(w ** 2, C.n)

    def grain(_k, s, _t):
        x = C.rng.uniform(-1.0, 1.0)
        if C.rng.random() >= p:
            return place(plain(C, s), x), 0
        semis = (1.0 if C.rng.random() < 0.5 else -1.0) * C.rng.uniform(7.0, 19.0)
        rate = 2.0 ** (semis * f ** 1.6 / 12.0)
        y = C.read(s, np.cumsum(rate) - rate[0]) * w[:, None]
        return place(y, x), (C.n - m) // 2

    return C.render(grain)


# ---- measures --------------------------------------------------------------------------------------

def off_key_share(x: np.ndarray, sr: int, key: Key, cents: float = 35.0) -> float:
    """Of the power in spectral peaks between 80 Hz and 5 kHz, the share of peaks more than `cents`
    from any note of the key. 8192-sample Hann frames, padded to 65536 (a peak's place found
    between bins by a parabola through its log power), both channels' power added (nothing
    cancels between them); peaks within 60 dB of the frame's loudest."""
    n_fft, pad, hop = 8192, 65536, 4096
    if len(x) < n_fft:
        x = np.vstack([x, np.zeros((n_fft - len(x), x.shape[1]))])
    w = np.hanning(n_fft)[:, None]
    bin_hz = sr / pad
    in_key = sorted({(key.root_pc + degree_offset(d, key)) % 12 for d in range(7)})
    lo, hi = int(np.ceil(80.0 / bin_hz)), int(5000.0 / bin_hz)
    total = off = 0.0
    for a in range(0, len(x) - n_fft + 1, hop):
        p = (np.abs(np.fft.rfft(x[a:a + n_fft] * w, pad, axis=0)) ** 2).sum(axis=1)
        k = np.arange(lo, hi)
        k = k[(p[k] > p[k - 1]) & (p[k] >= p[k + 1]) & (p[k] > p.max() * 1e-6)]
        if not len(k):
            continue
        lm, l0, lp = np.log(p[k - 1] + 1e-30), np.log(p[k] + 1e-30), np.log(p[k + 1] + 1e-30)
        den = lm - 2.0 * l0 + lp
        d = np.where(np.abs(den) > 1e-12, 0.5 * (lm - lp) / np.where(np.abs(den) > 1e-12, den, 1.0), 0.0)
        midi = 69.0 + 12.0 * np.log2((k + d) * bin_hz / 440.0)
        nearest = np.round(midi)
        out = (np.abs(midi - nearest) * 100.0 > cents) | ~np.isin(nearest.astype(np.int64) % 12, in_key)
        total += p[k].sum()
        off += p[k][out].sum()
    return off / total if total > 0 else 0.0


# ---- the folders -------------------------------------------------------------------------------------

def load_bodies(steps: Path, attacks: np.ndarray) -> dict[int, np.ndarray]:
    return {-j: fx.read(steps / f'full_step{-j}.wav')[0] - attacks for j in range(8)}


def run(stems: fx.Stems, steps: Path, out: Path) -> list[tuple[str, str, float]]:
    sr, mix, body, attacks, beat, key = stems.sr, stems.mix, stems.body, stems.attacks, stems.beat, stems.key
    step_attacks, _ = fx.read(steps / 'attacks.wav')
    bodies = load_bodies(steps, step_attacks)
    assert np.abs(bodies[0] + step_attacks - mix).max() < 1e-6, 'fxsteps renders do not match the stems'
    measured: list[tuple[str, str, float]] = [(stems.name, '干声', off_key_share(mix, sr, key))]

    def folder(name, items):
        g = fx.Group(out / name, stems, mix)
        for label, make, *own_attacks in items:
            y = make() + (own_attacks[0] if own_attacks else attacks)
            measured.append((stems.name, label, off_key_share(y, sr, key)))
            g.add(label, y)
        g.write()

    folder('00_基准（只重切，不加效果）', [('只重切（颗粒随机摆在左右）', lambda: baseline(body, sr))])
    folder('01_井·黑洞', [('现在插件里的井（颗粒 80 ms）', lambda: plugin_well(body, sr)), ('黑洞', lambda: black_hole(body, sr))])
    folder('02_井·调内坠落', [('调内坠落', lambda: fall_in_key(bodies, sr))])
    folder('03_玻璃·会说话', [('现在插件里的玻璃（元音 a）', lambda: plugin_glass(body, sr)),
                           ('会说话（每八分音符换一个元音）', lambda: talking_glass(body, sr, beat))])
    folder('04_玻璃·磨砂', [('磨砂', lambda: frosted(body, sr))])
    folder('05_玻璃·碎玻璃', [('碎玻璃', lambda: shattered(body, sr))])
    folder('06_玻璃·移频', [('移频（整块玻璃 +150 Hz）', lambda: shifted(body, sr, 150.0)),
                         ('移频（每粒颗粒不同，-250…+350 Hz）', lambda: shifted(body, sr, None))])
    folder('07_故障·连打', [('连打', lambda: ratchet(body, sr, beat)),
                         ('连打（起音也连打）', lambda: ratchet(body, sr, beat), ratchet(attacks, sr, beat, attacks=True))])
    folder('08_故障·跳读', [('跳读', lambda: jump(body, sr))])
    folder('09_故障·降采', [('降采', lambda: crush(body, sr))])
    folder('10_故障·拉链', [('拉链', lambda: zip_grains(body, sr))])
    return measured


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('stems_a', type=Path)
    ap.add_argument('stems_b', type=Path)
    ap.add_argument('steps_a', type=Path)
    ap.add_argument('steps_b', type=Path)
    ap.add_argument('out', type=Path)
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
    print('off-key share of the energy (80 Hz - 5 kHz, > 35 cents from a note of the key):')
    for name, label, share in measured:
        print(f'  {name} {label}: {100.0 * share:.0f} %')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
