"""Checks for the third batch of effect demos (run_fx_demo3.py): the grain cloud keeps the sound's
level and stereo, and the engine-made staircase climbs a scale step per step."""
from __future__ import annotations

import numpy as np
import soundfile as sf

import run_fx_demo3 as fx3
from gss.scale import Key, degree_offset, freq_to_midi, midi_to_freq

SR = 44100
A_MAJOR = Key(9, 'major')


def segment(x, a, b):
    return x[int(a * SR):int(b * SR)]


def peak_hz(x):
    m = x.mean(axis=1)
    spec = np.abs(np.fft.rfft(m * np.hanning(len(m)), n=8 * len(m)))
    return np.fft.rfftfreq(8 * len(m), 1 / SR)[np.argmax(spec)]


def test_cloud_without_spray_adds_back_to_the_body():
    x = np.random.default_rng(0).standard_normal((2 * SR, 2)) * 0.1
    C = fx3.Cloud(x, SR, 0.5, seed=0, spray=0.0)
    y = C.render(lambda _k, s, _t: (C.slice(s) * C.win[:, None], 0))
    assert np.abs(y - x * 2.0 / np.sqrt(1.5)).max() < 1e-9  # coherent: Hann at 75 % sums to 2


def test_cloud_with_spray_keeps_the_level_of_noise():
    x = np.random.default_rng(1).standard_normal((6 * SR, 2)) * 0.1
    y = fx3.baseline(x, SR)
    db = lambda z: 10 * np.log10((segment(z, 1, 5) ** 2).mean())  # noqa: E731
    assert abs(db(y) - db(x)) < 1.0


def test_placing_keeps_the_grains_stereo():
    y = np.random.default_rng(2).standard_normal((100, 2))
    assert np.allclose(fx3.place(y, 0.0), y)
    left_only = fx3.place(y, -1.0)
    assert np.abs(left_only[:, 1]).max() < 1e-12
    body = np.zeros((3 * SR, 2))
    body[:, 0] = np.random.default_rng(3).standard_normal(3 * SR) * 0.1  # sound on the left only
    out = fx3.floor_reflection(body, SR, A_MAJOR, tuned=False)
    assert (out[:, 1] ** 2).sum() < 1e-12 * (out[:, 0] ** 2).sum()  # (folding to mono would put it on the right too)


def test_staircase_weights_add_to_one_and_follow_the_steps():
    n = 5 * SR
    w = np.stack([fx3.staircase_weights(n, SR, 0.42, s) for s in range(7)])
    assert np.allclose(w.sum(axis=0), 1.0)
    for j in range(9):
        assert np.argmax(w[:, int((j * 0.42 + 0.21) * SR)]) == j % 7


def test_engine_staircase_climbs_a_scale_step_per_step(tmp_path):
    n = int(3.5 * SR)
    t = np.arange(n) / SR
    silent = np.zeros((n, 2))
    sf.write(str(tmp_path / 'attacks.wav'), silent, SR, subtype='FLOAT')
    for d in range(-7, 14):  # what the engine would give: the tone moved d scale steps (here a sine)
        f = midi_to_freq(57 + degree_offset(d, A_MAJOR))
        y = np.stack([0.2 * np.sin(2 * np.pi * f * t)] * 2, axis=1)
        sf.write(str(tmp_path / f'pitched_step{d}.wav'), y, SR, subtype='FLOAT')
        if d == 0:
            sf.write(str(tmp_path / 'full_step0.wav'), y, SR, subtype='FLOAT')
    out = fx3.endless_staircase(fx3.Steps(tmp_path))
    for j in range(7):
        pc = int(round(freq_to_midi(peak_hz(segment(out, j * 0.42 + 0.1, j * 0.42 + 0.32))))) % 12
        assert pc == A_MAJOR.pcs[j], (j, pc)
