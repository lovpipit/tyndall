"""Effect listening demos (effects under discussion, 2026-11-06; ARCHITECTURE §11.10).

Input: the stems gss_render_compare's fxstems mode renders, one folder per sample (mix.wav,
layer<k>.wav, attacks.wav, phrase.txt). Output: one folder per effect with the dry phrase and the
effect's variants for each sample. Every file of a sample is matched to that sample's dry phrase
in loudness (gated RMS); a sample's files in a folder are then turned up or down together until
the loudest peak sits at -1 dBFS.

Prototypes for listening only: they show what each effect would do to the instrument's sound,
not how the plug-in would compute it.

Usage: python run_fx_demo.py <stems A> <stems B> <output folder>
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.ndimage import maximum_filter1d, minimum_filter1d, uniform_filter1d
from scipy.signal import fftconvolve, lfilter

sys.path.insert(0, str(Path(__file__).resolve().parent))

from gss.scale import MODES, Key, degree_offset, freq_to_midi, midi_to_freq, snap_midi_array  # noqa: E402
from gss.stft import istft, stft  # noqa: E402
from gss.transpose import transpose_diatonic  # noqa: E402

MODE_NAMES = list(MODES)  # in the order of the C++ Mode enum


# ---- input and output ----------------------------------------------------------------------

def read(path: Path) -> tuple[np.ndarray, int]:
    x, sr = sf.read(str(path), dtype='float64', always_2d=True)
    if x.shape[1] == 1:
        x = np.repeat(x, 2, axis=1)
    return x[:, :2], sr


class Stems:
    """One sample's renders and its phrase."""

    def __init__(self, folder: Path, name: str):
        self.name = name
        self.mix, self.sr = read(folder / 'mix.wav')
        self.attacks, _ = read(folder / 'attacks.wav')
        info: dict[str, list[str]] = {}
        self.notes: list[tuple[float, float, int, int]] = []
        for line in (folder / 'phrase.txt').read_text(encoding='utf-8').splitlines():
            parts = line.split()
            if not parts:
                continue
            if parts[0] == 'note':
                self.notes.append((float(parts[1]), float(parts[2]), int(parts[3]), int(parts[4])))
            else:
                info[parts[0]] = parts[1:]
        self.key = Key(int(info['key'][0]), MODE_NAMES[int(info['key'][1])])
        self.beat = float(info['beat'][0])
        self.layers = [read(folder / f'layer{k}.wav')[0] for k in range(int(info['layers'][0]))]
        self.body = self.mix - self.attacks  # (the attacks render sample for sample as in the mix)
        self.starts = np.array([n[0] for n in self.notes])
        self.steps = np.array([n[2] for n in self.notes])

    def steps_at(self, t: np.ndarray) -> np.ndarray:
        """Scale steps of the note sounding (or last let go) at each time in seconds."""
        i = np.clip(np.searchsorted(self.starts, t, side='right') - 1, 0, len(self.starts) - 1)
        return self.steps[i]

    def triads_at(self, t: np.ndarray) -> np.ndarray:
        """Pitch classes of the triad on the sounding note's degree, shape (len(t), 3).

        The instrument plays one note at a time, the whole sample moved by scale steps: an A major
        pad played two steps up sounds as the triad on the third degree.
        """
        s = self.steps_at(t)
        out = np.empty((len(s), 3), dtype=np.int64)
        for v in np.unique(s):
            out[s == v] = [(self.key.root_pc + degree_offset(int(v) + d, self.key)) % 12 for d in (0, 2, 4)]
        return out


def gated_rms(x: np.ndarray, sr: int) -> float:
    """RMS over the 50 ms frames within 40 dB of the loudest."""
    n = int(0.05 * sr)
    frames = len(x) // n
    p = (x[:frames * n] ** 2).mean(axis=1).reshape(frames, n).mean(axis=1)
    keep = p > p.max() * 1e-4
    return float(np.sqrt(p[keep].mean())) if keep.any() else 0.0


def scaled_to(x: np.ndarray, sr: int, level: float) -> np.ndarray:
    r = gated_rms(x, sr)
    return x * (level / r) if r > 0 else x


def limit(x: np.ndarray, sr: int, ceiling: float) -> tuple[np.ndarray, float]:
    """Brief peaks above the ceiling taken down (5 ms look-around, gain eased over 5 ms; a hard
    clip at the ceiling catches what is left). Returns the signal and the most it took off (dB)."""
    peak = np.abs(x).max(axis=1)
    if peak.max() <= ceiling:
        return x, 0.0
    k = max(1, int(0.005 * sr))
    need = np.minimum(1.0, ceiling / np.maximum(maximum_filter1d(peak, 2 * k + 1), 1e-12))
    gain = uniform_filter1d(minimum_filter1d(need, k), k)
    return np.clip(x * gain[:, None], -ceiling, ceiling), float(-20.0 * np.log10(need.min()))


class Group:
    """One sample's files in one effect folder: the dry phrase turned to peak at -1 dBFS, the others
    matched to its loudness (gated RMS) with the same gain, and any peak of theirs above -1 dBFS
    limited (so a spiky effect does not turn the whole folder down)."""

    def __init__(self, folder: Path, stems: Stems, dry: np.ndarray, dry_label: str = '干声'):
        self.folder, self.stems = folder, stems
        self.level = gated_rms(dry, stems.sr)
        self.items: list[tuple[str, np.ndarray]] = [(dry_label, dry)]

    def add(self, label: str, x: np.ndarray) -> None:
        self.items.append((label, scaled_to(x, self.stems.sr, self.level)))

    def write(self) -> None:
        self.folder.mkdir(parents=True, exist_ok=True)
        ceiling = 10 ** (-1 / 20)
        g = ceiling / max(float(np.abs(self.items[0][1]).max()), 1e-12)
        for i, (label, x) in enumerate(self.items, 1):
            name = f'{self.stems.name}_{i}_{label}.wav'
            y, taken = limit(x * g, self.stems.sr, ceiling)
            sf.write(str(self.folder / name), y.astype(np.float32), self.stems.sr, subtype='PCM_24')
            print(f'  {self.folder.name}/{name}: rms {20 * np.log10(gated_rms(y, self.stems.sr) + 1e-12):.1f} dBFS, '
                  f'peak {20 * np.log10(np.abs(y).max() + 1e-12):.1f} dBFS' + (f', peaks limited up to {taken:.1f} dB' if taken > 0.05 else ''))


# ---- small helpers ---------------------------------------------------------------------------

def pan(mono: np.ndarray, p: float) -> np.ndarray:
    """Equal-power pan, p from -1 (left) to 1 (right); centre keeps the level."""
    a = (p + 1.0) * np.pi / 4.0
    return np.stack([mono * np.cos(a), mono * np.sin(a)], axis=1) * np.sqrt(2.0)


def balance(x: np.ndarray, p: float) -> np.ndarray:
    a = (p + 1.0) * np.pi / 4.0
    return x * (np.array([np.cos(a), np.sin(a)]) * np.sqrt(2.0))


def lowpass(x: np.ndarray, sr: int, hz: float) -> np.ndarray:
    a = np.exp(-2.0 * np.pi * min(hz, 0.45 * sr) / sr)
    return lfilter([1.0 - a], [1.0, -a], x, axis=0)


def highpass(x: np.ndarray, sr: int, hz: float) -> np.ndarray:
    return x - lowpass(x, sr, hz)


def delayed(x: np.ndarray, samples: int) -> np.ndarray:
    out = np.zeros_like(x)
    if samples < len(x):
        out[samples:] = x[:len(x) - samples]
    return out


def bins(sr: int, n_fft: int) -> tuple[np.ndarray, np.ndarray]:
    """Bin frequencies (Hz) and their pitches (fractional MIDI)."""
    f = np.arange(n_fft // 2 + 1) * sr / n_fft
    return f, freq_to_midi(np.maximum(f, 1.0))


def per_channel(x: np.ndarray, n_fft: int, hop: int, fn) -> np.ndarray:
    """Runs fn(X, channel) -> Y on each channel's STFT; returns the resynthesised signal."""
    out = np.zeros_like(x)
    for c in range(x.shape[1]):
        out[:, c] = istft(fn(stft(x[:, c], n_fft, hop), c), n_fft, hop, len(x))
    return out


class Transposer:
    """The prototype's in-key transposition (every partial by the same number of scale steps),
    kept per number of steps."""

    def __init__(self, stems: Stems, x: np.ndarray):
        self.stems, self.x, self.cache = stems, x, {}

    def __call__(self, steps: int) -> np.ndarray:
        if steps == 0:
            return self.x
        if steps not in self.cache:
            self.cache[steps] = transpose_diatonic(self.x, self.stems.sr, self.stems.key, steps)[:len(self.x)]
        return self.cache[steps]


# ---- the effects -----------------------------------------------------------------------------

def plain_reverb(x: np.ndarray, sr: int, seed: int = 2) -> np.ndarray:
    """A plain hall for comparison: lows ring 2.4 s, highs 1.0 s (air takes the highs)."""
    n_fft, hop, n = 2048, 512, int(4.0 * sr)
    f, _ = bins(sr, n_fft)
    h = np.clip(np.log2(np.maximum(f, 1.0) / 120.0) / np.log2(9000.0 / 120.0), 0.0, 1.0)
    t60 = 2.4 * (1.0 / 2.4) ** h
    rng = np.random.default_rng(seed)
    out = np.zeros_like(x)
    for c in range(2):
        noise = stft(rng.standard_normal(n), n_fft, hop)
        t = np.arange(noise.shape[1]) * hop / sr
        ir = istft(noise * 10.0 ** (-3.0 * t[None, :] / t60[:, None]), n_fft, hop, n)
        ir = np.concatenate([np.zeros(int(0.02 * sr)), ir / np.sqrt((ir ** 2).sum())])
        out[:, c] = fftconvolve(x[:, c], ir)[:len(x)]
    return out


def scatter(x: np.ndarray, sr: int, key: Key, pull: bool = True, seed: int = 1, rise_sec: float = 0.0) -> np.ndarray:
    """Scattering (Tyndall): a spectral fog, after a 70 ms predelay. Each bin's power rings with its own decay, highs far
    longer than lows (0.5 s at 120 Hz to 7 s at 9 kHz) and a little brighter, the lows mostly passing
    by; the phases wander, the more so the higher (diffuse). With pull the energy off the key moves
    to the nearest note in key (time constant 0.7 s), so the longer the fog rings the more it is in
    key. With rise_sec > 0 (sublimation) the fog's energy also climbs an octave at a time (to the
    bin at twice the frequency, which keeps it in key) with that time constant."""
    n_fft, hop = 4096, 512
    f, m = bins(sr, n_fft)
    h = np.clip(np.log2(np.maximum(f, 1.0) / 120.0) / np.log2(9000.0 / 120.0), 0.0, 1.0)
    t60 = 0.5 * (7.0 / 0.5) ** h
    decay = 10.0 ** (-6.0 * hop / (sr * t60))                    # power, per hop
    inject = (1.0 - decay) * 10.0 ** ((-6.0 + 9.0 * h) / 10.0)  # steady-state gain -6 dB (lows) .. +3 dB (highs)
    jitter = 0.2 + 2.2 * h                                       # radians per hop
    target = snap_midi_array(m, key)
    moves = np.clip((np.abs(m - target) - 0.12) / 0.3, 0.0, 1.0) * (f > 80.0)
    to_bin = np.clip(np.round(midi_to_freq(target) * n_fft / sr).astype(np.int64), 0, len(f) - 1)
    rate = (1.0 - np.exp(-hop / (sr * 0.7))) if pull else 0.0
    advance = 2.0 * np.pi * np.arange(len(f)) * hop / n_fft
    up_bin = np.minimum(2 * np.arange(len(f)), len(f) - 1)
    # (bins whose octave would be past Nyquist stay where they are)
    rise = ((1.0 - np.exp(-hop / (sr * rise_sec))) * (2 * np.arange(len(f)) < len(f))) if rise_sec > 0.0 else 0.0
    rng = np.random.default_rng(seed)

    def fog(X: np.ndarray, _c: int) -> np.ndarray:
        power_in = np.abs(X) ** 2
        p = np.zeros(len(f))
        phase = rng.uniform(0.0, 2.0 * np.pi, len(f))
        Y = np.empty_like(X)
        for j in range(X.shape[1]):
            p = p * decay + inject * power_in[:, j]
            if rate:
                moved = p * moves * rate
                p -= moved
                np.add.at(p, to_bin, moved * 0.95)
            if rise_sec > 0.0:
                up = p * rise
                p -= up
                np.add.at(p, up_bin, up * 0.9)
            phase = phase + advance + jitter * rng.standard_normal(len(f))
            Y[:, j] = np.sqrt(p) * np.exp(1j * phase)
        return Y

    # The analysis window reaches half its length ahead of its centre and the synthesis window as
    # far again: the fog three quarters of a window later (a 70 ms predelay at 44.1 kHz), so what
    # still comes before the sound it is made from is more than 40 dB down (masked).
    return delayed(per_channel(x, n_fft, hop, fog), 3 * n_fft // 4)


def strings(excite: np.ndarray, stems: Stems, follow_chord: bool) -> np.ndarray:
    """Sympathetic strings tuned to the key: one string per scale note from E2 to E6, each six
    modal partials (higher partials and higher strings die sooner; about 3 s at A3). With
    follow_chord only the strings on the sounding note's triad take up energy (they keep ringing
    when the chord moves on)."""
    sr, key = stems.sr, stems.key
    mono = excite.mean(axis=1)
    n = len(mono)
    gate_of_pc: dict[int, np.ndarray] = {}
    if follow_chord:
        block = 256
        t = np.arange(0, n, block) / sr
        tri = stems.triads_at(t)
        a = np.exp(-block / (0.02 * sr))
        for pc in range(12):
            on = (tri == pc).any(axis=1).astype(np.float64)
            smooth = lfilter([1.0 - a], [1.0, -a], on)
            gate_of_pc[pc] = np.repeat(smooth, block)[:n]
    out = np.zeros((n, 2))
    notes = [m for m in range(40, 89) if m % 12 in key.pcs]
    for i, note in enumerate(notes):
        e = mono * gate_of_pc[note % 12] if follow_chord else mono
        f0 = float(midi_to_freq(note))
        y = np.zeros(n)
        for k in range(1, 7):
            fk = k * f0
            if fk > 0.42 * sr:
                break
            t60 = 3.0 * (f0 / 220.0) ** -0.35 / k ** 0.6
            r = 10.0 ** (-3.0 / (sr * t60))
            w = 2.0 * np.pi * fk / sr
            y += lfilter([1.0 - r, 0.0, -(1.0 - r)], [1.0, -2.0 * r * np.cos(w), r * r], e) / k
        out += pan(y, ((i * 0.618) % 1.0) * 1.4 - 0.7)
    return out


def step_echo(tr: Transposer, sr: int, step: int, delay: float, feedback: float = 0.55, repeats: int = 5) -> np.ndarray:
    """Echoes left and right in turn, each darker; repeat k moved k x step scale steps (each from
    the original, so the moves do not pile up artefacts). step 0: a plain echo."""
    x = tr.x
    out = np.zeros_like(x)
    d = int(round(delay * sr))
    for k in range(1, repeats + 1):
        y = lowpass(tr(step * k), sr, 7000.0 * 0.8 ** (k - 1))
        out += feedback ** k * balance(delayed(y, k * d), -0.5 if k % 2 else 0.5)
    return out


def harmonics(x: np.ndarray, sr: int, drive: float = 6.0) -> np.ndarray:
    """What a slightly biased tanh adds to the signal above 250 Hz (odd and even overtones and
    their intermodulation), the straight part taken out."""
    xh = highpass(x, sr, 250.0)
    r = gated_rms(xh, sr)
    u = xh * (0.1 / r)
    bias = 0.15
    y = (np.tanh(drive * (u + bias)) - np.tanh(drive * bias)) / drive
    y -= u * (1.0 - np.tanh(drive * bias) ** 2)
    return y * (r / 0.1)


def keep_in_key(x: np.ndarray, sr: int, key: Key, width: float = 0.25) -> np.ndarray:
    """Only what lies within about a quarter tone of a note in key (all of it below 120 Hz)."""
    n_fft, hop = 8192, 1024
    f, m = bins(sr, n_fft)
    mask = np.exp(-((m - snap_midi_array(m, key)) / width) ** 2)
    mask[f < 120.0] = 1.0
    return per_channel(x, n_fft, hop, lambda X, _c: X * mask[:, None])


def sub_root(stems: Stems, like: np.ndarray) -> np.ndarray:
    """A sine (and a little of its octave) on the root of the sounding note's triad, A1..G#2,
    gliding 10 ms between roots, its level following the dry phrase's envelope."""
    sr, key = stems.sr, stems.key
    n = len(like)
    t = np.arange(n) / sr
    s = stems.steps_at(t)
    root = np.empty(n)
    for v in np.unique(s):
        pc = (key.root_pc + degree_offset(int(v), key)) % 12
        root[s == v] = 33 + (pc - 9) % 12
    a = np.exp(-1.0 / (0.01 * sr))
    pitch = lfilter([1.0 - a], [1.0, -a], root, zi=[root[0] * a])[0]
    phase = 2.0 * np.pi * np.cumsum(midi_to_freq(pitch)) / sr
    win = np.hanning(int(0.08 * sr))
    env = np.sqrt(np.maximum(fftconvolve((like ** 2).mean(axis=1), win / win.sum(), mode='same'), 0.0))
    y = (np.sin(phase) + 0.2 * np.sin(2.0 * phase)) * env
    return np.stack([y, y], axis=1)


def prism(tr: Transposer, sr: int, voices: list[tuple[int, float, float, float]]) -> np.ndarray:
    """Copies of the sound moved by scale steps, each placed at its own side and a little later:
    (steps, pan, gain, delay ms)."""
    out = np.zeros_like(tr.x)
    for steps, p, g, ms in voices:
        out += g * delayed(pan(tr(steps).mean(axis=1), p), int(ms * sr / 1000.0))
    return out


def spectral_arp(x: np.ndarray, stems: Stems, rising: bool) -> np.ndarray:
    """A held sound let through one chord tone at a time, a sixteenth each (plucked: the tone
    fades to the floor over the step), the rest 30 dB down, below 140 Hz untouched. Cycle: the
    triad's pitch classes 1-3-5-3 (every octave of them). Rising: one chord tone and its octave
    at a time, up through two octaves from A3."""
    sr = stems.sr
    n_fft, hop = 8192, 512
    f, m = bins(sr, n_fft)
    frames = -(-len(x) // hop) + 1
    t = np.arange(frames) * hop / sr
    tri = stems.triads_at(t)
    step_len = stems.beat / 4.0
    k = (t / step_len).astype(np.int64)
    pluck = np.exp(-2.5 * (t / step_len - k))
    floor = 10.0 ** (-30.0 / 20.0)
    gain = np.empty((len(f), frames))
    for j in range(frames):
        if rising:
            tones = [v for v in range(57, 81) if v % 12 in tri[j]]
            target = tones[k[j] % len(tones)]
            mask = np.exp(-((m - target) / 0.4) ** 2) + 0.6 * np.exp(-((m - target - 12) / 0.4) ** 2)
        else:
            pc = tri[j][(0, 1, 2, 1)[k[j] % 4]]
            mask = np.exp(-((((m - pc + 6.0) % 12.0) - 6.0) / 0.4) ** 2)
        gain[:, j] = floor + (1.0 - floor) * np.minimum(mask, 1.0) * pluck[j]
    gain[f < 140.0] = 1.0
    return per_channel(x, n_fft, hop, lambda X, _c: X * gain[:, :X.shape[1]])


def disperse(x: np.ndarray, sr: int, ms_per_semitone: float, low_first: bool, repeats: int = 0, gap: float = 0.0,
             feedback: float = 0.55) -> np.ndarray:
    """Dispersion: each bin later by ms_per_semitone per semitone from E2 (low first) or from E7
    down (high first), so a chord's notes arrive one after another, as a strum. With repeats, a
    cascade: the dry sound plus repeats r = 1.. at r x (gap + the spread), each feedback^r.

    An all-pass with that group delay: each bin moved by whole frames (the nearest) and turned
    so its phase is the delay's integral over frequency, phi(f) = 2 pi int tau df. Moved bins
    alone (phase f x tau) would leave neighbouring bins of one partial out of phase, a comb of
    sr / hop that took up to 14 dB off steady tones."""
    n_fft, hop = 4096, 256
    f, m = bins(sr, n_fft)
    m = np.clip(m, 40.0, 100.0)
    spread = ms_per_semitone * ((m - 40.0) if low_first else (100.0 - m)) / 1000.0
    shifts = [(spread, 1.0)] if repeats == 0 else [(r * (gap + spread), feedback ** r) for r in range(1, repeats + 1)]
    longest = max(float(s.max()) for s, _ in shifts)
    plans = []
    for tau, g in shifts:
        moved = np.round(tau * sr / hop).astype(np.int64)
        phi = 2.0 * np.pi * np.cumsum(tau) * sr / n_fft
        plans.append((moved, g * np.exp(-1j * (phi - 2.0 * np.pi * f * moved * hop / sr))))

    def shifted(X: np.ndarray, _c: int) -> np.ndarray:
        cols = X.shape[1] + int(np.ceil(longest * sr / hop)) + 2
        Y = np.zeros((X.shape[0], cols), dtype=np.complex128)
        for moved, turn in plans:
            for b in range(X.shape[0]):
                s = moved[b]
                Y[b, s:s + X.shape[1]] += turn[b] * X[b]
        return Y

    out = per_channel(x, n_fft, hop, shifted)  # (what is pushed past the end is left out)
    return out if repeats == 0 else x + out


def centroid(x: np.ndarray, sr: int) -> float:
    spec = np.abs(np.fft.rfft(x.mean(axis=1))) ** 2
    f = np.fft.rfftfreq(len(x), 1.0 / sr)
    return float((spec * f).sum() / (spec.sum() + 1e-30))


def place(stems: Stems, pans: list[float], distances: list[float]) -> np.ndarray:
    """Each layer at its own side and distance, darkest layer first in the lists: far means
    quieter (-9 dB at 1), darker (16 kHz down to 2.4 kHz), narrower, later (25 ms) and more of it
    in the scattering fog."""
    sr = stems.sr
    order = np.argsort([centroid(layer, sr) for layer in stems.layers])
    dry = np.zeros_like(stems.mix)
    send = np.zeros_like(stems.mix)
    for rank, k in enumerate(order):
        y = stems.layers[k]
        p, d = pans[rank], distances[rank]
        if d > 0.0:
            mid, side = y.mean(axis=1), (y[:, 0] - y[:, 1]) / 2.0 * (1.0 - 0.7 * d)
            y = np.stack([mid + side, mid - side], axis=1)
            y = lowpass(y, sr, 16000.0 * 0.15 ** d)
            y = delayed(y, int(0.025 * d * sr)) * 10.0 ** (-9.0 * d / 20.0)
        y = balance(y, p)
        dry += y
        send += y * d
    if not any(distances):
        return dry
    fog = scatter(send, sr, stems.key)
    return dry + scaled_to(fog, sr, gated_rms(dry, sr) * 0.6 * float(np.mean(distances)) / 0.5)


# ---- the folders -----------------------------------------------------------------------------

def run(stems: Stems, out: Path) -> None:
    sr, key, mix = stems.sr, stems.key, stems.mix
    level = gated_rms(mix, sr)
    wet = lambda y, amount=0.5: scaled_to(y, sr, level * amount)  # noqa: E731
    tr = Transposer(stems, mix)

    g = Group(out / '01_散射', stems, mix)
    g.add('普通混响（对照）', mix + wet(plain_reverb(mix, sr)))
    g.add('散射_只有高音拖得更长', mix + wet(scatter(mix, sr, key, pull=False)))
    g.add('散射_完整（高音更长+尾巴吸进调里）', mix + wet(scatter(mix, sr, key)))
    g.add('散射_完整_更湿', mix + wet(scatter(mix, sr, key), 0.9))
    g.write()

    g = Group(out / '02_跟调共鸣弦', stems, mix)
    g.add('弦在所有调内音上', mix + wet(strings(mix, stems, follow_chord=False)))
    g.add('弦只跟当前音的三和弦', mix + wet(strings(mix, stems, follow_chord=True)))
    g.add('只有起音去敲弦', mix + wet(strings(stems.attacks, stems, follow_chord=False)))
    g.write()

    beat = stems.beat
    g = Group(out / '03_阶梯回声', stems, mix)
    g.add('普通回声（对照）', mix + wet(step_echo(tr, sr, 0, 0.75 * beat), 0.6))
    g.add('每次往上一个音级', mix + wet(step_echo(tr, sr, 1, 0.75 * beat), 0.6))
    g.add('每次往上三度（两个音级）', mix + wet(step_echo(tr, sr, 2, 0.75 * beat), 0.6))
    g.add('每次往下一个音级', mix + wet(step_echo(tr, sr, -1, 0.75 * beat), 0.6))
    g.write()

    g = Group(out / '04_调内激励', stems, mix)
    added = harmonics(mix, sr)
    in_key = keep_in_key(added, sr, key)
    amount = level * 0.35
    g.add('普通激励（对照，加的量一样）', mix + scaled_to(added, sr, amount))
    g.add('调内激励（只留调内的泛音）', mix + scaled_to(in_key, sr, amount))
    g.add('补根音', mix + scaled_to(sub_root(stems, mix), sr, level * 0.4))
    g.add('调内激励+补根音', mix + scaled_to(in_key, sr, amount) + scaled_to(sub_root(stems, mix), sr, level * 0.4))
    g.write()

    g = Group(out / '05_棱镜', stems, mix)
    g.add('三度在左_五度在右', mix + wet(prism(tr, sr, [(2, -0.75, 1.0, 12.0), (4, 0.75, 1.0, 22.0)]), 0.7))
    g.add('高八度在左_五度在右', mix + wet(prism(tr, sr, [(7, -0.6, 0.9, 15.0), (4, 0.6, 1.0, 25.0)]), 0.6))
    g.add('三度_五度_高八度散开', mix + wet(prism(tr, sr, [(2, -0.8, 1.0, 10.0), (4, 0.8, 1.0, 20.0), (7, 0.0, 0.7, 30.0)]), 0.8))
    g.write()

    g = Group(out / '06_频谱琶音', stems, mix)
    g.add('和弦音轮流透出（1-3-5-3）', spectral_arp(mix, stems, rising=False))
    g.add('一个个往上走（跨两个八度）', spectral_arp(mix, stems, rising=True))
    g.write()

    g = Group(out / '07_色散', stems, mix)
    g.add('低音先到（往上扫）', disperse(mix, sr, 5.0, low_first=True))
    g.add('高音先到（往下扫）', disperse(mix, sr, 5.0, low_first=False))
    g.add('瀑布（一遍遍往上扫）', disperse(mix, sr, 5.0, low_first=True, repeats=4, gap=0.5 * beat))
    g.write()

    layers_dry = sum(stems.layers)
    n = len(stems.layers)
    spread = [0.0, 0.0, -0.4, 0.4, -0.85, 0.85][:n] if n <= 6 else list(np.linspace(-0.85, 0.85, n))
    far = list(np.linspace(0.0, 1.0, n))
    g = Group(out / '08_层的站位', stems, layers_dry, '干声（各层相加）')
    g.add('左右排开（都在近处）', place(stems, spread, [0.0] * n))
    g.add('前后排开（越亮的层越远、雾越浓）', place(stems, [0.0] * n, far))
    g.add('左右加前后', place(stems, spread, far))
    g.write()

    fog_mix = scatter(mix, sr, key, seed=3)
    fog_body = scatter(stems.body, sr, key, seed=3)
    g = Group(out / '09_起音另走一路', stems, mix)
    g.add('全部进雾（起音也进）', mix + wet(fog_mix, 0.8))
    g.add('起音不进雾', mix + wet(fog_body, 0.8))
    g.add('只有起音是干的_身体全在雾里', stems.attacks + scaled_to(fog_body, sr, gated_rms(stems.body, sr)))
    g.add('起音只去敲共鸣弦', mix + wet(strings(stems.attacks, stems, follow_chord=False)))
    g.write()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('stems_a', type=Path)
    ap.add_argument('stems_b', type=Path)
    ap.add_argument('out', type=Path)
    args = ap.parse_args(argv)
    for folder, name in ((args.stems_a, 'A'), (args.stems_b, 'B')):
        t0 = time.time()
        stems = Stems(folder, name)
        print(f'{name}: {folder}, key {stems.key.root_pc} {stems.key.mode}, {len(stems.mix) / stems.sr:.1f} s at {stems.sr} Hz')
        run(stems, args.out)
        print(f'{name}: {time.time() - t0:.0f} s')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
