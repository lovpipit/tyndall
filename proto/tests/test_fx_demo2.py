"""Checks that the second batch of effect demos (run_fx_demo2.py) do what their files are named for,
on synthetic signals."""
from __future__ import annotations

import numpy as np

import run_fx_demo as fx
import run_fx_demo2 as fx2
from gss.scale import Key, freq_to_midi, midi_to_freq

SR = 44100
A_MAJOR = Key(9, 'major')


def stub(mix, notes=((0.0, 4.0, 0, 57),), key=A_MAJOR, beat=0.6):
    s = fx.Stems.__new__(fx.Stems)
    s.name, s.sr, s.key, s.beat, s.mix = 'T', SR, key, beat, mix
    s.notes = list(notes)
    s.starts = np.array([n[0] for n in notes])
    s.steps = np.array([n[2] for n in notes])
    return s


def tone(hz, seconds, total=None):
    n = int((total or seconds) * SR)
    t = np.arange(n) / SR
    y = 0.3 * np.sin(2 * np.pi * hz * t) * (t < seconds)
    return np.stack([y, y], axis=1)


def segment(x, a, b):
    return x[int(a * SR):int(b * SR)]


def peak_hz(x):
    m = x.mean(axis=1) if x.ndim == 2 else x
    spec = np.abs(np.fft.rfft(m * np.hanning(len(m)), n=8 * len(m)))
    return np.fft.rfftfreq(8 * len(m), 1 / SR)[np.argmax(spec)]


def band(x, lo, hi):
    m = x.mean(axis=1)
    p = np.abs(np.fft.rfft(m)) ** 2
    f = np.fft.rfftfreq(len(m), 1 / SR)
    return p[(f > lo) & (f < hi)].sum()


def test_particles_add_back_to_the_dry_exactly():
    x = np.random.default_rng(0).standard_normal((3 * SR, 2)) * 0.1
    for seconds in (0.08, 0.6, 1.0):
        P = fx2.Particles(x, SR, seconds, seed=0)
        y = P.render(lambda _k, s, _t: (P.slice(s) * P.win[:, None], 0))
        assert np.abs(y - x).max() < 1e-9


def test_floor_reflection_gap_shrinks_as_the_particle_falls():
    h = np.linspace(6.0, 0.0, 50)
    tau = fx2.tau_of_height(h)
    assert abs(tau[0] - 0.0062) < 0.0003 and abs(tau[-1]) < 1e-12
    assert np.all(np.diff(tau) < 0)


def test_tuned_gaps_are_periods_of_notes_in_key():
    periods = fx2.scale_periods(A_MAJOR)
    held = fx2.snap_period(np.linspace(0.0005, 0.006, 200), periods)
    midi = freq_to_midi(1.0 / held)
    assert np.allclose(midi, np.round(midi), atol=1e-6)
    assert set(np.round(midi).astype(int) % 12) <= set(A_MAJOR.pcs)


def test_interference_offsets_the_sweep_by_place():
    assert fx2.phaser_centres(1.3, 0.0) == fx2.phaser_centres(1.3, 0.0)
    left, middle = fx2.phaser_centres(1.3, 0.0), fx2.phaser_centres(1.3, np.pi)
    assert abs(np.log2(left[0] / middle[0])) > 0.5
    y = fx2.interference(stub(np.random.default_rng(1).standard_normal((2 * SR, 2)) * 0.1), True)
    assert np.isfinite(y).all() and np.abs(y).max() > 0.01


def test_frequency_shift_moves_a_tone_by_hertz():
    y = fx2.frequency_shift(tone(440.0, 6.0), SR)
    assert abs(peak_hz(segment(y, 4.8, 5.2)) - 590.0) < 4.0  # 150 Hz up at 5 s


def test_staircase_climbs_one_scale_step_per_step():
    st = stub(tone(440.0, 3.5))
    y = fx2.endless_staircase(st)
    for j in range(7):
        pc = int(round(freq_to_midi(peak_hz(segment(y, j * 0.42 + 0.1, j * 0.42 + 0.32))))) % 12
        assert pc == A_MAJOR.pcs[j], (j, pc)


def test_unison_detune_is_pulled_into_tune():
    frac = np.linspace(0.0, 1.0, 11)
    assert abs(fx2.detune_cents(20.0, frac, True)[-1]) < 1e-12
    assert np.all(fx2.detune_cents(20.0, frac, False) == 20.0)


def test_twinkle_is_deeper_far_away():
    assert fx2.twinkle_depth(1.0) > 4 * fx2.twinkle_depth(0.0)


def test_mosaic_cells_are_flat_and_in_steps():
    mag = np.random.default_rng(2).uniform(0.01, 1.0, 12)
    cell = np.array([0, 0, 0, 1, 1, 2, 2, 2, 2, 3, 3, 3])
    counts = np.bincount(cell)
    levels = fx2.cell_levels(mag, cell, counts, 6.0)
    for c in range(4):
        assert np.ptp(levels[cell == c]) < 1e-12
    db = 20 * np.log10(levels)
    assert np.allclose(db / 6.0, np.round(db / 6.0))


def test_in_key_resonance_rests_on_notes_in_key():
    def on_notes_in_key(mc):
        near = np.abs(mc - np.round(mc)) < 0.1
        in_key = np.isin(np.round(mc).astype(int) % 12, A_MAJOR.pcs)
        return np.mean(near & in_key)

    # (about four notes in key a second on the sweep; the 12 ms glide is there within 3 frames)
    assert on_notes_in_key(fx2.resonance_centres(2000, 512, SR, A_MAJOR)) > 0.6
    assert on_notes_in_key(fx2.resonance_centres(2000, 512, SR, None)) < 0.2


def test_gravity_well_pulls_only_the_grains_near_it():
    frac = np.linspace(0.0, 1.0, 11)
    assert fx2.well_pull(0.55) == 1.0 and fx2.well_pull(-0.8) < 1e-5
    assert abs(fx2.well_rate(1.0, frac)[-1] - 0.45) < 1e-12
    assert np.allclose(fx2.well_rate(0.0, frac), 1.0)


def test_orbit_doppler_is_higher_coming_nearer():
    t = np.arange(SR) / SR
    _side, dist = fx2.orbit_path(2.0, 2 * np.pi * 0.5, 0.0, t)
    rate = 1.0 - np.gradient(dist) / fx2.SPEED_OF_SOUND  # read speed with the distance as a delay
    nearer = np.gradient(dist) < 0
    assert np.all(rate[nearer] > 1.0) and np.all(rate[~nearer] <= 1.0 + 1e-12)


def test_sublimation_carries_the_tail_up_an_octave():
    x = tone(440.0, 1.0, total=4.0)
    plain = fx.scatter(x, SR, A_MAJOR)
    risen = fx.scatter(x, SR, A_MAJOR, rise_sec=0.5)
    ratio = lambda y: band(segment(y, 2.0, 3.5), 860, 900) / band(segment(y, 2.0, 3.5), 425, 455)  # noqa: E731
    assert ratio(risen) > 10 * ratio(plain)


def test_density_plan_leaves_the_power_asked_for():
    assert fx2.density_plan(1.0) == (1.0, 1.0)
    for power in (0.5, 0.2, 0.05, 0.01):
        q, w = fx2.density_plan(power)
        assert 0.0 < q <= 1.0 and 0.5 <= w <= 1.0
        assert abs(q * q * w * w + 0.375 * w * q * (1 - q) - power) < 1e-9


def test_density_matches_a_compressors_level_by_thinning():
    assert fx2.kept_power(-30.0, -20.0) == 1.0
    assert abs(fx2.kept_power(0.0, -20.0, 4.0) - 10 ** (-1.5)) < 1e-12
    rng = np.random.default_rng(3)
    quiet = rng.standard_normal((4 * SR, 2)) * 10 ** (-32 / 20)  # 6 dB under the threshold
    loud = rng.standard_normal((4 * SR, 2)) * 10 ** (-14 / 20)   # 12 dB over: a 4:1 compressor takes 9 dB
    x = np.vstack([quiet, loud])
    y = fx2.density(stub(x), threshold=-26.0)
    db = lambda z: 10 * np.log10((z ** 2).mean())  # noqa: E731
    assert abs(db(segment(y, 0.5, 3.5)) - db(segment(x, 0.5, 3.5))) < 0.5
    assert abs(db(segment(y, 4.5, 7.5)) - (db(segment(x, 4.5, 7.5)) - 9.0)) < 1.5
    gaps = np.abs(segment(y, 4.5, 7.5)).max(axis=1) < 1e-9
    assert gaps.mean() > 0.1  # thinned: silent between kept grains
    assert np.abs(y).max() <= np.abs(x).max() * 1.0001  # and no grain louder than it was


def test_tape_stop_slows_down_falls_silent_and_comes_back_without_a_click():
    y = fx2.tape_stop(tone(440.0, 6.0), SR, stops=(3.0,))
    assert peak_hz(segment(y, 2.6, 2.8)) < 400.0
    assert np.abs(segment(y, 2.97, 3.0)).max() < 0.06
    assert abs(peak_hz(segment(y, 3.2, 3.6)) - 440.0) < 3.0
    around = segment(y, 2.99, 3.03)[:, 0]
    assert np.abs(np.diff(around)).max() < 2 * 0.3 * 2 * np.pi * 440 / SR  # no step bigger than the tone's own
    assert len(fx2.tape_stop(tone(440.0, 2.0), SR)) == 2 * SR  # stops past the end are skipped
