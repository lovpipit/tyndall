"""Checks that the effect listening prototypes (run_fx_demo.py) do what their files are named for,
on synthetic signals: the pitches they move to, the delays they spread, the energy they keep in key."""
from __future__ import annotations

import numpy as np
import soundfile as sf

import run_fx_demo as fx
from gss.scale import Key, freq_to_midi, midi_to_freq, snap_midi_array

SR = 44100
A_MAJOR = Key(9, 'major')


def stub(notes=((0.0, 4.0, 0, 57),), key: Key = A_MAJOR, beat: float = 0.6) -> fx.Stems:
    s = fx.Stems.__new__(fx.Stems)
    s.name, s.sr, s.key, s.beat = 'T', SR, key, beat
    s.notes = list(notes)
    s.starts = np.array([n[0] for n in notes])
    s.steps = np.array([n[2] for n in notes])
    return s


def tone(hz, seconds, start=0.0, total=None, sr=SR):
    n = int((total if total is not None else start + seconds) * sr)
    t = np.arange(n) / sr
    on = (t >= start) & (t < start + seconds)
    env = np.zeros(n)
    k = int(0.01 * sr)
    seg = np.ones(on.sum())
    seg[:k] = np.linspace(0, 1, k)
    seg[-k:] = np.linspace(1, 0, k)
    env[on] = seg
    y = 0.3 * np.sin(2 * np.pi * np.outer(t, np.atleast_1d(hz))).sum(axis=1) * env
    return np.stack([y, y], axis=1)


def segment(x, a, b, sr=SR):
    return x[int(a * sr):int(b * sr)]


def peak_hz(x, sr=SR):
    m = x.mean(axis=1) if x.ndim == 2 else x
    spec = np.abs(np.fft.rfft(m * np.hanning(len(m)), n=8 * len(m)))
    return np.fft.rfftfreq(8 * len(m), 1 / sr)[np.argmax(spec)]


def off_key_fraction(x, key, lo=150.0, hi=5000.0, sr=SR):
    m = x.mean(axis=1) if x.ndim == 2 else x
    p = np.abs(np.fft.rfft(m * np.hanning(len(m)))) ** 2
    f = np.fft.rfftfreq(len(m), 1 / sr)
    sel = (f > lo) & (f < hi)
    midi = freq_to_midi(f[sel])
    off = np.abs(midi - snap_midi_array(midi, key)) > 0.3
    return p[sel][off].sum() / p[sel].sum()


def test_triads_follow_the_scale_steps():
    s = stub(((0.0, 1.0, 0, 57), (1.0, 1.0, 5, 66), (2.0, 1.0, 4, 64)))
    tri = s.triads_at(np.array([0.5, 1.5, 2.5, 9.0]))
    assert [set(r) for r in tri] == [{9, 1, 4}, {6, 9, 1}, {4, 8, 11}, {4, 8, 11}]


def test_step_echo_moves_each_repeat_by_scale_steps():
    x = tone(440.0, 1.0, total=5.0)
    out = fx.step_echo(fx.Transposer(stub(), x), SR, 1, 1.5, repeats=2)
    assert abs(peak_hz(segment(out, 1.7, 2.3)) - midi_to_freq(71)) < 3.0  # A4 -> B4
    assert abs(peak_hz(segment(out, 3.2, 3.8)) - midi_to_freq(73)) < 3.0  # -> C#5 (in key)
    left, right = segment(out, 1.7, 2.3), segment(out, 3.2, 3.8)
    assert np.abs(left[:, 0]).sum() > 2 * np.abs(left[:, 1]).sum()   # left, then right
    assert np.abs(right[:, 1]).sum() > 2 * np.abs(right[:, 0]).sum()


def test_disperse_delays_by_pitch():
    burst = tone([220.0, 1760.0], 0.04, start=0.5, total=2.0)
    out = fx.disperse(burst, SR, 5.0, low_first=True)

    def arrival(hz):
        n = int(0.005 * SR)
        band = np.abs(np.fft.rfft(out.mean(axis=1)[:len(out) // n * n].reshape(-1, n * 1), axis=1))
        k = int(round(hz * n / SR))
        return np.argmax(band[:, k]) * n / SR

    # low first: 5 ms a semitone above E2 (MIDI 40): A3 (57) 85 ms later, A6 (93) 265 ms
    assert abs((arrival(220.0) - 0.52) - 0.085) < 0.02
    assert abs((arrival(1760.0) - 0.52) - 0.265) < 0.02


def test_disperse_keeps_steady_tones_at_their_level():
    t = np.arange(3 * SR) / SR
    for hz in (110.0, 220.0, 247.0, 262.0, 294.0, 440.0, 880.0, 3520.0):
        x = np.sin(2 * np.pi * hz * t) * 0.3
        x = np.stack([x, x], axis=1)
        for low_first in (True, False):
            y = fx.disperse(x, SR, 5.0, low_first=low_first)
            change = 10 * np.log10((segment(y, 1.2, 2.2) ** 2).mean() / (segment(x, 1.2, 2.2) ** 2).mean())
            assert abs(change) < 1.0, (hz, low_first, change)


def test_scatter_comes_after_the_sound_not_before():
    x = np.zeros((3 * SR, 2))
    x[SR:SR + 64] = 0.5  # a click at 1 s
    y = fx.scatter(x, SR, A_MAJOR)
    before = (segment(y, 0.8, 1.0) ** 2).sum()
    after = (segment(y, 1.0, 2.0) ** 2).sum()
    assert before < after * 1e-4  # 40 dB down


def test_keep_in_key_takes_out_what_is_off_the_key():
    rng = np.random.default_rng(0)
    noise = rng.standard_normal((4 * SR, 2)) * 0.1
    assert off_key_fraction(noise, A_MAJOR) > 0.3
    assert off_key_fraction(fx.keep_in_key(noise, SR, A_MAJOR), A_MAJOR) < 0.05


def test_in_key_exciter_drops_off_key_products():
    two = tone([440.0, 493.88], 3.0)  # A4 + B4: their sum tone 934 Hz (A#5) is off the key
    added = fx.harmonics(two, SR)
    kept = fx.keep_in_key(added, SR, A_MAJOR)

    def at(x, hz):
        m = segment(x, 0.5, 2.5).mean(axis=1)
        spec = np.abs(np.fft.rfft(m * np.hanning(len(m))))
        f = np.fft.rfftfreq(len(m), 1 / SR)
        return spec[np.abs(f - hz) < 3.0].max()

    assert at(added, 933.88) > 10 * at(added, 1200.0)            # the plain exciter makes it
    assert at(kept, 933.88) < at(added, 933.88) / 10 ** (15 / 20)  # the in-key one leaves it out
    assert at(kept, 1320.0) > at(added, 1320.0) * 0.5              # 3 x A4 = E6, in key: kept


def test_scatter_pulls_its_tail_into_the_key():
    x = tone(466.16, 1.0, total=4.5)  # A#4, off the key of A major
    free = fx.scatter(x, SR, A_MAJOR, pull=False)
    pulled = fx.scatter(x, SR, A_MAJOR, pull=True)
    assert off_key_fraction(segment(free, 2.0, 3.5), A_MAJOR) > 0.5
    assert off_key_fraction(segment(pulled, 2.0, 3.5), A_MAJOR) < 0.2


def test_scatter_rings_highs_longer_than_lows():
    rng = np.random.default_rng(1)
    x = np.zeros((4 * SR, 2))
    x[:int(0.3 * SR)] = rng.standard_normal((int(0.3 * SR), 2)) * 0.2
    y = fx.scatter(x, SR, A_MAJOR, pull=False)

    def band(z, lo, hi):
        p = np.abs(np.fft.rfft(z.mean(axis=1))) ** 2
        f = np.fft.rfftfreq(len(z), 1 / SR)
        return p[(f > lo) & (f < hi)].mean()

    def fall(lo, hi):
        return band(segment(y, 0.3, 0.6), lo, hi) / band(segment(y, 1.8, 2.1), lo, hi)

    assert fall(150, 250) > 100 * fall(5000, 7000)


def test_strings_ring_on_the_scale_only():
    x = np.zeros((3 * SR, 2))
    x[100] = 1.0
    out = fx.strings(x, stub(), follow_chord=False)
    assert off_key_fraction(segment(out, 0.1, 1.5), A_MAJOR, lo=80.0) < 0.05


def test_strings_follow_the_sounding_triad():
    rng = np.random.default_rng(2)
    x = rng.standard_normal((3 * SR, 2)) * 0.05
    out = fx.strings(x, stub(((0.0, 3.0, 0, 57),)), follow_chord=True).mean(axis=1)
    p = np.abs(np.fft.rfft(out)) ** 2
    f = np.fft.rfftfreq(len(out), 1 / SR)
    sel = (f > 70) & (f < 1500)  # the fundamentals and low partials
    pc = np.round(freq_to_midi(f[sel])).astype(int) % 12
    assert p[sel][np.isin(pc, [9, 1, 4])].sum() > 0.9 * p[sel].sum()


def test_spectral_arp_lets_one_chord_tone_through_at_a_time():
    chord = tone(midi_to_freq(np.array([57, 61, 64, 69, 73, 76])), 2.0)
    out = fx.spectral_arp(chord, stub(), rising=False)
    for k, pc in enumerate((9, 1, 4, 1)):
        seg = segment(out, k * 0.15 + 0.03, k * 0.15 + 0.08).mean(axis=1)
        p = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n=16 * len(seg))) ** 2
        f = np.fft.rfftfreq(16 * len(seg), 1 / SR)
        sel = (f > 200) & (f < 800)
        pcs = np.round(freq_to_midi(f[sel])).astype(int) % 12
        energy = {c: p[sel][pcs == c].sum() for c in (9, 1, 4)}
        assert max(energy, key=energy.get) == pc


def test_sub_root_plays_the_root_of_the_sounding_note():
    s = stub(((0.0, 1.0, 0, 57), (1.0, 1.0, 5, 66)))
    like = np.random.default_rng(3).standard_normal((2 * SR, 2)) * 0.1
    sub = fx.sub_root(s, like)
    assert abs(peak_hz(segment(sub, 0.3, 0.8)) - 55.0) < 1.5            # A1
    assert abs(peak_hz(segment(sub, 1.3, 1.8)) - midi_to_freq(42)) < 1.5  # F#2: the vi chord's root


def test_prism_puts_each_copy_at_its_side():
    x = tone(440.0, 2.0)
    out = fx.prism(fx.Transposer(stub(), x), SR, [(2, -1.0, 1.0, 10.0), (4, 1.0, 1.0, 20.0)])
    seg = segment(out, 0.5, 1.5)
    assert abs(peak_hz(seg[:, 0]) - midi_to_freq(73)) < 3.0  # left: C#5, a third up in key
    assert abs(peak_hz(seg[:, 1]) - midi_to_freq(76)) < 3.0  # right: E5, a fifth up


def test_group_matches_loudness_and_keeps_peaks_at_minus_one(tmp_path):
    s = stub()
    dry = tone(440.0, 2.0)
    g = fx.Group(tmp_path, s, dry)
    g.add('louder', dry * 4.0)
    spiky = tone(660.0, 2.0) * 0.1
    spiky[SR // 2:SR // 2 + 10] *= 10.0  # a brief spike (1 % of the power): limited, the rest left alone
    g.add('spiky', spiky)
    g.write()
    files = sorted(tmp_path.glob('*.wav'))
    assert len(files) == 3
    read = [sf.read(str(p), always_2d=True)[0] for p in files]
    levels = [fx.gated_rms(x, SR) for x in read]
    assert max(levels) / min(levels) < 1.05
    assert abs(20 * np.log10(np.abs(read[0]).max()) + 1.0) < 0.01  # the dry peaks at -1 dBFS
    assert max(np.abs(x).max() for x in read) < 10 ** (-0.99 / 20)


def test_limit_only_touches_the_peaks():
    x = tone(440.0, 1.0) * 2.0  # peaks 0.6
    x[SR // 2:SR // 2 + 30] *= 3.0  # 1.8 there: 6 dB over a 0.9 ceiling
    y, taken = fx.limit(x, SR, 0.9)
    assert np.abs(y).max() <= 0.9 + 1e-9 and abs(taken - 6.02) < 0.1
    far = slice(int(0.2 * SR), int(0.45 * SR))  # (more than 10 ms from the spike)
    assert np.array_equal(y[far], x[far])
