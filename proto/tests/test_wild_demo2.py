"""Checks for the in-key versions (run_wild_demo2.py): each stays on the key or on the note's
harmonics where its free version does not."""
from __future__ import annotations

import numpy as np

import run_wild_demo as wd
import run_wild_demo2 as wd2
from gss.scale import Key, degree_offset

SR = 44100
A_MAJOR = Key(9, 'major')
EVERYWHERE = (0.0, 100.0)
A_MAJOR_PCS = {9, 11, 1, 2, 4, 6, 8}


def tone(hz, sec):
    t = np.arange(int(sec * SR)) / SR
    return np.repeat((0.3 * np.sin(2 * np.pi * hz * t))[:, None], 2, axis=1)


def spectrum(x, a=0.5, b=2.5):
    m = x[int(a * SR):int(b * SR)].sum(axis=1)
    return np.fft.rfftfreq(len(m), 1 / SR), np.abs(np.fft.rfft(m * np.hanning(len(m)))) ** 2


def near_multiples(f, p, base, lo=150.0, hi=5000.0, tol=3.0):
    """Of the power between lo and hi, the share within tol Hz of a multiple of base."""
    band = (f > lo) & (f < hi)
    d = np.abs(f[band] - base * np.round(f[band] / base))
    return p[band][d < tol].sum() / p[band].sum()


def level_db(z):
    return 10 * np.log10((z[SR:3 * SR] ** 2).mean())


def test_a_run_goes_step_by_step_quicker_towards_its_end():
    at = wd2.run_schedule(8000, 5)
    assert at[0] == 0 and at[-1] == 5 and np.all(np.diff(at) >= 0)
    lengths = np.bincount(at)
    assert lengths[0] > lengths[-2]  # (the first step the longest)


def test_a_run_reads_each_step_in_order_and_both_ways():
    srcs = {d: np.full((40000, 2), float(d)) for d in range(-6, 7)}  # (each body: its own step number)
    for direction in (1, -1):
        y = wd2.ran(srcs, 1000, 8000, 5, direction, 40)[:, 0] * direction
        assert y[0] == 0.0 and y[-1] == 5.0 and np.all(np.diff(y) >= -1e-12)


def test_zip_key_runs_on_notes_of_the_key():
    hz = lambda d: 440.0 * 2 ** (degree_offset(d, A_MAJOR) / 12)  # noqa: E731
    bodies = {d: tone(hz(d), 3.0) for d in range(-6, 7)}
    y = wd2.zip_key(bodies, SR, p=1.0)
    f, p = spectrum(y)
    near = lambda h: p[np.abs(12 * np.log2(np.maximum(f, 1) / h)) < 0.3].sum() / p.sum()  # noqa: E731
    on = sum(near(440 * 2 ** (s / 12)) for s in range(-12, 13) if (9 + s) % 12 in A_MAJOR_PCS)
    off = sum(near(440 * 2 ** (s / 12)) for s in range(-12, 13) if (9 + s) % 12 not in A_MAJOR_PCS)
    assert off < 0.2 * on  # (steps of 16-54 ms spread a little onto their neighbours; a slide fills them)
    assert near(hz(3)) > 0.02 and near(hz(-3)) > 0.02  # (runs both ways, three steps and more)
    free = wd.zip_grains(tone(440.0, 3.0), SR, p=1.0)
    assert wd.off_key_share(free, SR, A_MAJOR) > 2 * wd.off_key_share(y, SR, A_MAJOR)


def test_into_key_moves_each_partial_onto_its_nearest_note_and_keeps_the_level():
    x = tone(427.2, 4.0) + tone(479.6, 4.0) + tone(370.0, 4.0)  # (A, C#, E + 150 Hz: two off A major)
    y = wd2.into_key(x, SR, A_MAJOR)
    f, p = spectrum(y, 1.0, 3.0)
    near = lambda h: p[np.abs(f - h) < 4.0].sum() / p.sum()  # noqa: E731
    assert near(415.3) > 0.2 and near(493.9) > 0.2 and near(370.0) > 0.2  # (G#, B, F#)
    assert near(427.2) < 0.01 and near(479.6) < 0.01
    assert abs(level_db(y) - level_db(x)) < 1.0
    f, p = spectrum(wd2.into_key(tone(113.0, 4.0), SR, A_MAJOR), 1.0, 3.0)  # (low notes too: onto A2)
    assert abs(f[np.argmax(p)] - 110.0) < 1.5


def test_shift_key_lands_the_new_partials_on_the_key_as_loud_as_the_free_shift():
    x = tone(220.0, 4.0) + tone(277.18, 4.0) + tone(329.63, 4.0)  # (A, C#, E)
    keyed = wd2.shifted_key_snapped(x, SR, 150.0, A_MAJOR, EVERYWHERE)
    free = wd.shifted(x, SR, 150.0, EVERYWHERE)
    f, p = spectrum(keyed, 1.0, 3.0)
    near = lambda h: p[np.abs(f - h) < 6.0].sum() / p.sum()  # noqa: E731
    assert near(427.2) + near(479.6) < 0.1 * (near(415.3) + near(493.9))
    assert abs(level_db(keyed) - level_db(free)) < 1.0


def test_crush_key_folds_onto_the_notes_harmonics_whatever_the_note():
    for hz in (220.0, 246.94, 277.18, 329.63, 392.0):
        x = tone(hz, 3.0)
        keyed = near_multiples(*spectrum(wd2.crush_key(x, SR, lambda _t, h=hz: h, p=1.0)), hz, lo=500.0, tol=12.0)
        free = near_multiples(*spectrum(wd.crush(x, SR, p=1.0)), hz, lo=500.0, tol=12.0)
        assert keyed > 0.5 and keyed > free + 0.3, (hz, keyed, free)


def test_frost_key_pulls_the_ghost_into_the_key():
    x = np.random.default_rng(3).standard_normal((4 * SR, 2)) * 0.1
    keyed = wd2.frosted_key(x, SR, A_MAJOR, EVERYWHERE)
    free = wd.frosted(x, SR, EVERYWHERE)
    assert wd.off_key_share(keyed, SR, A_MAJOR) < 0.5 * wd.off_key_share(free, SR, A_MAJOR)
