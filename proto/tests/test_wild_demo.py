"""Checks for the "not only in key" listening demos (run_wild_demo.py): each candidate does what its
listening notes say, on synthetic sounds."""
from __future__ import annotations

import numpy as np

import run_wild_demo as wd
from gss.scale import Key, degree_offset

SR = 44100
A_MAJOR = Key(9, 'major')
EVERYWHERE = (0.0, 100.0)  # (a well or glass reaching every grain)


def tone(hz, sec, start=0.0, total=None):
    total = total if total is not None else sec + start
    x = np.zeros((int(total * SR), 2))
    t = np.arange(int(sec * SR)) / SR
    a = int(start * SR)
    x[a:a + len(t)] = (0.3 * np.sin(2 * np.pi * hz * t))[:, None]
    return x


def burst(at, sec, total):
    x = np.zeros((int(total * SR), 2))
    a = int(at * SR)
    x[a:a + int(sec * SR)] = np.random.default_rng(5).standard_normal((int(sec * SR), 2)) * 0.2
    return x


def spectrum(x, a=0.5, b=None):
    m = x[int(a * SR):int(b * SR) if b else None].mean(axis=1)
    return np.fft.rfftfreq(len(m), 1 / SR), np.abs(np.fft.rfft(m * np.hanning(len(m)))) ** 2


def energy(x, a, b):
    return float((x[int(a * SR):int(b * SR)] ** 2).sum())


def mean_semitones(x, ref=440.0):
    f, p = spectrum(x, 0.5, 3.5)
    band = (f > 50) & (f < 1000)
    return float((12 * np.log2(f[band] / ref) * p[band]).sum() / p[band].sum())


def test_the_measure_of_off_key_energy():
    for hz in (110.0, 220.0, 440.0, 1318.5):  # (A2, A3, A4, E6: in A major, low notes too)
        assert wd.off_key_share(tone(hz, 3.0), SR, A_MAJOR) < 0.03, hz
    assert wd.off_key_share(tone(466.16, 3.0), SR, A_MAJOR) > 0.9  # (A#: not in A major)
    assert wd.off_key_share(tone(116.54, 3.0), SR, A_MAJOR) > 0.9  # (A#2)
    assert wd.off_key_share(tone(440.0 * 2 ** (0.5 / 12), 3.0), SR, A_MAJOR) > 0.9  # (a quarter tone above A4)
    assert wd.off_key_share(tone(440.0, 0.05), SR, A_MAJOR) < 0.03  # (shorter than a frame: no error)


def noise(sec, seed=1):
    return np.random.default_rng(seed).standard_normal((int(sec * SR), 2)) * 0.1


def level_db(z):
    return 10 * np.log10((z[SR:-SR] ** 2).mean())


def test_the_cloud_keeps_the_level_and_lets_long_grains_run_out():
    x = noise(6)
    db = lambda z: 10 * np.log10((z[SR:5 * SR] ** 2).mean())  # noqa: E731
    assert abs(db(wd.baseline(x, SR)) - db(x)) < 1.0
    assert wd.black_hole(x[:2 * SR], SR, EVERYWHERE).shape == (2 * SR, 2)  # (0.6 s grains near the end: cut, not an error)


def test_longer_grains_are_not_louder():
    # (noise below 3 kHz, as music mostly is: reading between samples, as the slowed and swept
    # grains do, takes about 1.8 dB off white noise's top octaves, not off this)
    x = noise(5)
    spec = np.fft.rfft(x, axis=0)
    spec[np.fft.rfftfreq(len(x), 1 / SR) > 3000] = 0
    x = np.fft.irfft(spec, len(x), axis=0)
    base = level_db(wd.baseline(x, SR))
    louder = {
        'black hole': level_db(wd.black_hole(x, SR, EVERYWHERE)) - base,
        'fall': level_db(wd.fall_in_key({-j: x for j in range(8)}, SR, EVERYWHERE)) - base,
        'zip': level_db(wd.zip_grains(x, SR, p=1.0)) - base,
        'jump': level_db(wd.jump(x, SR, p=1.0)) - base,
    }
    assert all(abs(v) < 1.5 for v in louder.values()), louder


def test_black_hole_dives_much_further_than_the_plugin_well():
    x = tone(440.0, 4.0)
    now, hole = mean_semitones(wd.plugin_well(x, SR, EVERYWHERE)), mean_semitones(wd.black_hole(x, SR, EVERYWHERE))
    assert -5.0 < now < -1.0  # (the plug-in now: about -3 semitones, a blur)
    assert hole < now - 4.0
    f, p = spectrum(wd.black_hole(x, SR, EVERYWHERE), 0.5, 3.5)
    assert p[(f > 50) & (f < 440 * 2 ** (-12 / 12))].sum() > 0.12 * p.sum()  # (an octave and more down: a good share)


def test_fall_in_key_lands_on_notes_of_the_key():
    hz = lambda d: 440.0 * 2 ** (degree_offset(d, A_MAJOR) / 12)  # noqa: E731  (A4 moved d scale steps)
    bodies = {-j: tone(hz(-j), 4.0) for j in range(8)}
    y = wd.fall_in_key(bodies, SR, EVERYWHERE)
    f, p = spectrum(y, 0.5, 3.5)
    near = lambda h: p[np.abs(12 * np.log2(np.maximum(f, 1) / h)) < 0.3].sum() / p.sum()  # noqa: E731
    on = sum(near(440.0 * 2 ** (s / 12)) for s in range(-12, 1) if (9 + s) % 12 in {9, 11, 1, 2, 4, 6, 8})
    off = sum(near(440.0 * 2 ** (s / 12)) for s in range(-12, 1) if (9 + s) % 12 not in {9, 11, 1, 2, 4, 6, 8})
    assert off < 0.05 * on  # (on the notes of A major, not between them)
    assert near(hz(-3)) > 0.03 and near(hz(-7)) > 0.03  # (E4 and A3 are reached)


def test_the_fall_goes_down_ever_sooner_and_lands_on_the_lowest_step():
    m = 30000
    for q in (0.3, 1.0):
        at, steps = wd.fall_schedule(m, q)
        assert steps == int(round(1 + 6 * q)) and at[0] == 0 and at[-1] == steps
        assert np.all(np.diff(at) >= 0)  # (only ever down)
        changes = np.flatnonzero(np.diff(at)) + 1
        gaps = np.diff(np.concatenate([[0], changes]))
        assert np.all(np.diff(gaps) <= 1)  # (each step comes sooner than the last)
        assert (at == steps).mean() > 0.19  # (held on the lowest: about the last fifth or more)
    # Step j is read from the body moved j steps down: bodies made of their own step numbers.
    srcs = {-j: np.full((50000, 2), float(j)) for j in range(8)}
    y = wd.fallen(srcs, 1000, m, 1.0, 50)
    at, _ = wd.fall_schedule(m, 1.0)
    assert np.all(np.diff(y[:, 0]) >= -1e-12) and y[0, 0] == 0.0 and y[-1, 0] == 7.0
    assert np.abs(y[:, 0] - at).max() <= 1.0  # (crossfades only between neighbours)


def test_talking_vowels_change_every_eighth_note():
    assert np.allclose(wd.talking_vowel(0.2, 0.6), wd.VOWELS['a'])
    assert np.allclose(wd.talking_vowel(0.5, 0.6), wd.VOWELS['i'])
    halfway = wd.talking_vowel(0.3 * (1 + 0.175), 0.6)  # (half the glide from a to i: smoothstep(0.5) = 0.5)
    assert np.allclose(halfway, (np.array(wd.VOWELS['a']) + np.array(wd.VOWELS['i'])) / 2)
    f = np.array([800.0, 1400.0])
    g = wd.formant_gain(f, wd.VOWELS['a'], (90, 110, 150), (1.0, 0.8, 0.5), 0.01)
    assert g[0] > 10 * g[1]


def test_talking_glass_is_as_loud_as_what_goes_in_and_the_plugin_glass_is_not():
    x = noise(4, 2)
    db = lambda z: 10 * np.log10((z[SR:3 * SR] ** 2).mean())  # noqa: E731
    base = db(wd.baseline(x, SR))
    assert abs(db(wd.talking_glass(x, SR, 0.6, EVERYWHERE)) - base) < 1.5
    half = (100.0, 100.0 / 0.85)  # (every grain about halfway out of the glass: share 0.47 .. 0.53)
    assert all(0.45 < wd.glass_share(v, half) < 0.55 for v in (-1.0, 0.0, 1.0))
    assert abs(db(wd.talking_glass(x, SR, 0.6, half)) - base) < 1.5  # (no dip at the edge)
    assert db(wd.plugin_glass(x, SR, EVERYWHERE)) < base - 1.5


def test_frosted_glass_leaves_a_ghost_after_the_sound():
    x = burst(1.0, 0.2, 3.0)
    late = lambda y: energy(y, 1.5, 2.0) / energy(y, 0.8, 1.4)  # noqa: E731
    assert late(wd.baseline(x, SR)) < 1e-8
    assert late(wd.frosted(x, SR, EVERYWHERE)) > 1e-3  # (within 30 dB)


def test_shattered_glass_throws_shards_late():
    x = burst(1.0, 0.03, 3.0)  # (plain grains carry it until about 1.2 s; shards up to 0.3 s later)
    late = lambda y: energy(y, 1.25, 1.45) / energy(y, 0.8, 1.25)  # noqa: E731
    assert late(wd.baseline(x, SR)) < 1e-8
    assert late(wd.shattered(x, SR, EVERYWHERE)) > 1e-3


def test_shift_moves_every_partial_by_the_same_hertz():
    x = tone(440.0, 3.0) + tone(880.0, 3.0)
    f, p = spectrum(wd.shifted(x, SR, 150.0, EVERYWHERE), 0.5, 2.5)
    peaks = sorted(f[np.argsort(p)[-200:]])
    lo = [h for h in peaks if h < 800]
    hi = [h for h in peaks if h > 800]
    assert abs(np.median(lo) - 590.0) < 5.0 and abs(np.median(hi) - 1030.0) < 5.0  # (not 590 x 2: inharmonic)


def test_ratchet_repeats_after_the_sound():
    x = burst(1.0, 0.03, 3.0)
    late = lambda y: energy(y, 1.3, 1.7) / energy(y, 0.85, 1.25)  # noqa: E731
    assert late(wd.baseline(x, SR)) < 1e-8
    assert late(wd.ratchet(x, SR, 0.6, p=1.0)) > 1e-3


def test_ratchet_on_the_attacks_leaves_them_as_they_are_where_nothing_repeats():
    x = burst(1.0, 0.03, 3.0) + burst(2.0, 0.03, 3.0)
    y = wd.ratchet(x, SR, 0.6, p=0.0, attacks=True)
    assert np.abs(y[SR // 2:-SR // 2] - x[SR // 2:-SR // 2]).max() < 1e-9
    late = lambda z: energy(z, 1.1, 1.6) / energy(x, 0.9, 1.1)  # noqa: E731
    assert late(wd.ratchet(x, SR, 0.6, p=1.0, attacks=True)) > 0.05  # (the first attack repeats after itself)


def test_jump_reads_from_elsewhere_in_the_phrase():
    x = tone(440.0, 3.0, 0.0, 6.0) + tone(660.0, 3.0, 3.0, 6.0)
    share = lambda y: (lambda f, p: p[np.abs(f - 660) < 10].sum() / p[np.abs(f - 440) < 10].sum())(*spectrum(y, 0.5, 2.5))  # noqa: E731
    assert share(wd.jump(x, SR, p=0.0)) < 0.01
    assert share(wd.jump(x, SR, p=1.0)) > 0.2


def test_crush_adds_what_was_not_there():
    x = tone(440.0, 3.0)
    high = lambda y: (lambda f, p: p[f > 3000].sum() / p.sum())(*spectrum(y, 0.5, 2.5))  # noqa: E731
    assert high(wd.crush(x, SR, p=0.0)) < 1e-3
    assert high(wd.crush(x, SR, p=1.0)) > 0.02


def test_zip_sweeps_the_grains_away_from_their_pitch():
    x = tone(440.0, 3.0)
    away = lambda y: (lambda f, p: p[np.abs(12 * np.log2(np.maximum(f, 1) / 440)) > 1].sum() / p.sum())(*spectrum(y, 0.5, 2.5))  # noqa: E731
    assert away(wd.zip_grains(x, SR, p=0.0)) < 0.05
    assert away(wd.zip_grains(x, SR, p=1.0)) > 0.5
