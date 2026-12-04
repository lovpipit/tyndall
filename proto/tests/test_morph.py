"""A/B probability morph: each grain or tile comes from slot A or slot B."""
import numpy as np
import pytest

from gss.granular import GrainParams, granulate
from gss.keydetect import align_shift, align_to_key, detect_key, key_scores
from gss.measure import pitch_class_profile
from gss.scale import Key, parse_key
from gss.shape import Morph, ShapeProgram, shape_cloud, shape_render

SR = 44100
KEY = parse_key('A')


def _tone(freq, seconds, amp=0.2):
    t = np.arange(int(seconds * SR)) / SR
    y = sum(amp / h * np.sin(2 * np.pi * freq * h * t) for h in (1, 2, 3))
    return np.column_stack([y, y])


def _share_b(y, fa=440.0, fb=659.26, width=8.0):
    """Power near B's fundamental over power near both fundamentals."""
    spec = np.abs(np.fft.rfft(y.sum(axis=1) * np.hanning(len(y)))) ** 2
    f = np.fft.rfftfreq(len(y), 1 / SR)
    pa = spec[(f > fa - width) & (f < fa + width)].sum()
    pb = spec[(f > fb - width) & (f < fb + width)].sum()
    return pb / (pa + pb)


A = _tone(440.0, 8.0)
B = _tone(659.26, 8.0)
PROG = ShapeProgram(start_s=1.0, spray_s=0.1)


@pytest.mark.parametrize('s', [0.2, 0.5, 0.8])
@pytest.mark.parametrize('p', [0.0, 0.25, 0.5, 1.0])
def test_constant_probability_sets_the_mix(s, p):
    # Equal-level sources: the share of B's power follows the probability. One render is a
    # random draw (few long tiles per band at large s), so average a few seeds.
    shares, levels = [], []
    for seed in range(4):
        y = shape_cloud(A, SR, KEY, s, PROG, seed, 4 * SR,
                        morph=Morph(B, lambda t, x: np.full_like(t, p)))
        shares.append(_share_b(y))
        levels.append(np.sqrt(np.mean(y ** 2)) / np.sqrt(np.mean(A ** 2)))
    assert abs(np.mean(shares) - p) < 0.1
    assert 0.85 < np.mean(levels) < 1.15


@pytest.mark.parametrize('s', [0.2, 0.8])
def test_probability_can_change_over_time(s):
    ramp = lambda t, x: np.clip(np.asarray(t) / 4.0, 0.0, 1.0)  # A -> B over 4 s
    y = shape_cloud(A, SR, KEY, s, PROG, 5, 4 * SR, morph=Morph(B, ramp))
    first, last = _share_b(y[:SR]), _share_b(y[-SR:])
    assert first < 0.3 and last > 0.7
    if s < 0.4:
        # Short grains: the level stays steady through the change (equal-level sources).
        # Long tiles switch whole bands at a time, so their level wobbles more.
        rms = [np.sqrt(np.mean(y[i * SR // 2:(i + 1) * SR // 2] ** 2)) for i in range(1, 7)]
        assert max(rms) / min(rms) < 1.6


def test_band_axis_can_pick_sources_by_frequency():
    # Classic "source A<->B" curve: low bands from A, high bands from B.
    low_a = _tone(220.0, 8.0)
    high_b = _tone(220.0, 8.0) + _tone(3520.0, 8.0, amp=0.05)
    curve = lambda t, x: np.full_like(t, 1.0 if x > 0.5 else 0.0)
    y = shape_cloud(low_a, SR, KEY, 0.8, PROG, 4, 4 * SR, morph=Morph(high_b, curve))
    spec = np.abs(np.fft.rfft(y.sum(axis=1))) ** 2
    f = np.fft.rfftfreq(len(y), 1 / SR)
    assert spec[(f > 3400) & (f < 3650)].sum() > 0.01 * spec[(f > 200) & (f < 240)].sum()


def test_playheads_follow_by_percentage():
    # A marker half way through each source: A is 8 s long, B 4 s.
    a = np.zeros((8 * SR, 2))
    b = np.zeros((4 * SR, 2))
    t = np.arange(int(0.3 * SR)) / SR
    mark = 0.3 * np.sin(2 * np.pi * 1000.0 * t)[:, None] * np.hanning(len(t))[:, None]
    a[4 * SR:4 * SR + len(t)] += mark
    b[2 * SR:2 * SR + len(t)] += mark
    a += 1e-4
    b += 1e-4
    prog = ShapeProgram(start_s=3.9, speed=1.0, spray_s=0.0)
    y = shape_cloud(a, SR, KEY, 0.2, prog, 2, SR, morph=Morph(b, lambda t, x: np.ones_like(t)))
    env = np.sqrt(np.convolve(y.sum(axis=1) ** 2, np.ones(441) / 441, mode='same'))
    # 3.9 s of 8 s is 1.95 s of 4 s, and B moves at half speed (same percentage per second),
    # so B's marker centre (2.15 s) arrives after (2.15 - 1.95) / 0.5 = 0.4 s.
    peak_t = np.argmax(env) / SR
    assert 0.3 < peak_t < 0.55


def test_morph_needs_flat_playhead_curves():
    from gss.curves import Curve, PlayheadCurves
    with pytest.raises(NotImplementedError):
        shape_cloud(A, SR, KEY, 0.5, PROG, 1, SR, PlayheadCurves(offset=Curve(tilt=0.5)),
                    Morph(B, lambda t, x: np.full_like(t, 0.5)))


def test_render_pairs_layers_and_takes_one_probability_per_layer():
    sine = lambda f: np.column_stack([0.2 * np.sin(2 * np.pi * f * np.arange(8 * SR) / SR)] * 2)
    layers_a = [sine(440.0), sine(2000.0)]
    layers_b = [sine(659.26), sine(3000.0)]
    probs = [lambda t, x: np.zeros_like(t), lambda t, x: np.ones_like(t)]
    y = shape_render(layers_a, SR, KEY, 0.5, PROG, 7, 3 * SR, morph_layers=layers_b,
                     morph_prob=probs)
    spec = np.abs(np.fft.rfft(y.sum(axis=1))) ** 2
    f = np.fft.rfftfreq(len(y), 1 / SR)
    near = lambda f0: spec[(f > f0 - 8) & (f < f0 + 8)].sum()
    assert near(440.0) > 20 * near(659.26)    # layer 1 stays on A
    assert near(3000.0) > 20 * near(2000.0)   # layer 2 moved to B
    with pytest.raises(ValueError):
        shape_render(layers_a, SR, KEY, 0.5, PROG, 7, SR, morph_layers=layers_b[:1],
                     morph_prob=probs)


def test_morph_works_with_transient_protection():
    prog = ShapeProgram(start_s=1.0, spray_s=0.15, transient_protect=1.0)
    y = shape_cloud(A, SR, KEY, 0.5, prog, 3, 3 * SR, morph=Morph(B, lambda t, x: np.full_like(t, 0.5)))
    assert abs(_share_b(y) - 0.5) < 0.15


def test_grain_keep_thins_the_stream():
    src = np.random.default_rng(0).standard_normal(4 * SR) * 0.1
    params = GrainParams(grain_ms=20.0, density=200.0, pos_jitter_s=0.0, pan_spread=0.0,
                         degree_jitter=0, octave_prob=0.0)
    full = granulate(src, SR, 2 * SR, lambda r: [0], params, np.random.default_rng(1))
    half = granulate(src, SR, 2 * SR, lambda r: [0],
                     GrainParams(**{**params.__dict__, 'keep': lambda t: np.full_like(t, 0.5)}),
                     np.random.default_rng(1))
    ratio = np.mean(half ** 2) / np.mean(full ** 2)
    assert 0.4 < ratio < 0.6


# --- key detection and slot B alignment ---

def test_key_scores_find_a_plain_scale():
    profile = np.zeros(12)
    for pc, w in zip(KEY.pcs, (3, 1, 2, 1, 2.5, 1, 1)):
        profile[pc] = w
    best = key_scores(profile)[0][1]
    assert best == KEY


def test_detect_key_on_a_chord_progression():
    t = np.arange(2 * SR) / SR
    chords = [(57, 61, 64), (50, 54, 57), (52, 56, 59), (57, 61, 64)]
    y = np.concatenate([
        sum(0.1 * np.sin(2 * np.pi * 440.0 * 2 ** ((m - 69) / 12) * t) for m in ch)
        for ch in chords
    ])
    guess = detect_key(y, SR)
    assert guess.key == KEY and guess.confident


@pytest.mark.parametrize('src, dst, mode, shift', [
    (Key(5, 'minor'), Key(0, 'major'), 'relative', 4),   # F minor -> A minor -> C major
    (Key(0, 'major'), Key(9, 'major'), 'relative', -3),  # C major -> A major
    (Key(0, 'minor'), Key(9, 'major'), 'relative', -6),  # C minor (= Eb major set) -> A major
    (Key(0, 'major'), Key(9, 'major'), 'tonic', -3),
    (Key(0, 'minor'), Key(9, 'major'), 'tonic', -3),
    (Key(0, 'major'), Key(9, 'major'), 'none', 0),
])
def test_align_shift(src, dst, mode, shift):
    assert align_shift(src, dst, mode) == shift


def test_align_to_key_moves_c_major_into_a_major():
    t = np.arange(3 * SR) / SR
    c_major = sum(0.1 * np.sin(2 * np.pi * 440.0 * 2 ** ((m - 69) / 12) * t) for m in (60, 64, 67))
    y = align_to_key(np.column_stack([c_major, c_major]), SR, Key(0, 'major'), KEY)
    prof, _ = pitch_class_profile(y, SR)
    # C E G moved down 3 semitones = A C# E: all in A major, and those three dominate.
    assert prof[[9, 1, 4]].sum() > 0.9


def test_align_without_a_key_snaps_without_shifting():
    t = np.arange(3 * SR) / SR
    off = 0.1 * np.sin(2 * np.pi * 440.0 * 2 ** ((70.3 - 69) / 12) * t)   # A#+30 cents
    y = align_to_key(off, SR, None, KEY)
    prof, _ = pitch_class_profile(y, SR)
    assert np.argmax(prof) in (9, 11)  # snapped to a neighbouring A-major note


# --- review round: levels, band axis in both engines, independence, edge cases ---

def _sine(freq, amp, seconds=8.0):
    y = amp * np.sin(2 * np.pi * freq * np.arange(int(seconds * SR)) / SR)
    return np.column_stack([y, y])


def _rms(y):
    return float(np.sqrt(np.mean(y ** 2)))


@pytest.mark.parametrize('s', [0.2, 0.8])
def test_mix_level_with_unequal_sources(s):
    a, b = _sine(440.0, 0.02), _sine(659.26, 0.2)
    levels = [_rms(shape_cloud(a, SR, KEY, s, PROG, seed, 3 * SR,
                               morph=Morph(b, lambda t, x: np.full_like(t, 0.5))))
              for seed in range(3)]
    expected = np.sqrt(0.5 * (_rms(a) ** 2 + _rms(b) ** 2))
    assert abs(20 * np.log10(np.mean(levels) / expected)) < 1.5


@pytest.mark.parametrize('s', [0.2, 0.8])
@pytest.mark.parametrize('b_high', [True, False])
def test_frequency_curve_keeps_the_level_of_what_it_picks(s, b_high):
    # A: loud low, quiet high. B: quiet low, loud high. Both have the same RMS.
    a = _sine(220.0, 0.2) + _sine(5000.0, 0.02)
    b = _sine(220.0, 0.02) + _sine(5000.0, 0.2)
    curve = (lambda t, x: np.full_like(t, 1.0 if x > 0.5 else 0.0)) if b_high else \
        (lambda t, x: np.full_like(t, 0.0 if x > 0.5 else 1.0))
    y = shape_cloud(a, SR, KEY, s, PROG, 3, 3 * SR, morph=Morph(b, curve))
    # Picking loud low (A) + loud high (B) sounds like 0.2 + 0.2; the reverse like 0.02 + 0.02.
    expected = _rms(_sine(220.0, 0.2) + _sine(5000.0, 0.2)) if b_high else \
        _rms(_sine(220.0, 0.02) + _sine(5000.0, 0.02))
    assert abs(20 * np.log10(_rms(y) / expected)) < 2.0


@pytest.mark.parametrize('s', [0.2, 0.8])
def test_band_axis_works_in_both_engines(s):
    # At s = 0.2 the time engine's bands are about 4 octaves wide and 58 ms grains blur
    # +-17 Hz, so the pairs sit far apart: 55 / 110 Hz (low band) and 8 / 9 kHz (high band).
    a = _sine(55.0, 0.2) + _sine(8000.0, 0.05)
    b = _sine(110.0, 0.2) + _sine(9000.0, 0.05)
    curve = lambda t, x: np.full_like(t, 1.0 if x > 0.5 else 0.0)  # high bands from B
    y = shape_cloud(a, SR, KEY, s, PROG, 4, 3 * SR, morph=Morph(b, curve))
    spec = np.abs(np.fft.rfft(y.sum(axis=1))) ** 2
    f = np.fft.rfftfreq(len(y), 1 / SR)
    near = lambda f0: spec[(f > f0 - 15) & (f < f0 + 15)].sum()
    # Wide bands overlap: about 30% of 110 Hz sits in the band above x = 0.5 at s = 0.2.
    margin = 2.0 if s < 0.4 else 10.0
    assert near(55.0) > margin * near(110.0)       # low band stays on A
    assert near(9000.0) > 10 * near(8000.0)        # high band moved to B


@pytest.mark.parametrize('s', [0.2, 0.8])
@pytest.mark.parametrize('b_seconds', [4, 16])
def test_playheads_follow_by_percentage_in_both_engines(s, b_seconds):
    a = np.full((8 * SR, 2), 1e-4)
    b = np.full((b_seconds * SR, 2), 1e-4)
    t = np.arange(int(0.3 * SR)) / SR
    mark = 0.3 * np.sin(2 * np.pi * 1000.0 * t)[:, None] * np.hanning(len(t))[:, None]
    b_at = b_seconds * SR // 2
    b[b_at:b_at + len(t)] += mark
    prog = ShapeProgram(start_s=3.9, speed=1.0, spray_s=0.0)
    y = shape_cloud(a, SR, KEY, s, prog, 2, 2 * SR, morph=Morph(b, lambda t, x: np.full_like(t, 0.999)))
    env = np.sqrt(np.convolve(y.sum(axis=1) ** 2, np.ones(441) / 441, mode='same'))
    ratio = b_seconds / 8.0
    # B's marker centre sits 0.15 s past its half way point, reached at (2.15 - 1.95) / ...
    expected = (0.5 * b_seconds + 0.15 - 3.9 * ratio) / ratio
    assert abs(np.argmax(env) / SR - expected) < 0.15


def test_grains_from_a_and_b_are_independent():
    # With one shared random stream, A and B would keep the same onsets at p = 0.5 and
    # the cloud would be half as dense; the envelope must stay as smooth as a plain cloud.
    a, b = _sine(440.0, 0.2), _sine(659.26, 0.2)
    prog = ShapeProgram(start_s=1.0, spray_s=0.1)

    def cv(y):
        e = np.sqrt((y.sum(axis=1)[:len(y) // 441 * 441].reshape(-1, 441) ** 2).mean(axis=1))
        return e.std() / e.mean()

    plain = np.mean([cv(shape_cloud(a, SR, KEY, 0.0, prog, sd, 3 * SR)) for sd in range(3)])
    mixed = np.mean([cv(shape_cloud(a, SR, KEY, 0.0, prog, sd, 3 * SR,
                                    morph=Morph(b, lambda t, x: np.full_like(t, 0.5))))
                     for sd in range(3)])
    assert mixed < 1.25 * plain


def test_untiled_low_end_follows_the_probability():
    # Below 40 Hz the tile engine passes the source through; it must fade with p as well.
    # Measured as a share of the output, since the whole render is level-matched.
    a = _sine(25.0, 0.05) + _sine(440.0, 0.2)
    b = _sine(659.26, 0.2)

    def low_share(y):
        power = np.abs(np.fft.rfft(y.sum(axis=1))) ** 2
        return power[:int(35 * len(y) / SR)].sum() / power.sum()

    only_a = shape_cloud(a, SR, KEY, 0.8, PROG, 3, 3 * SR)
    mostly_b = shape_cloud(a, SR, KEY, 0.8, PROG, 3, 3 * SR,
                           morph=Morph(b, lambda t, x: np.full_like(t, 0.9)))
    # Measured 0.059 -> 0.0057 (about 1 - p of it).
    assert low_share(mostly_b) < 0.3 * low_share(only_a)


def test_constant_probabilities_use_one_source():
    a, b = _sine(440.0, 0.2), _sine(659.26, 0.2)
    plain = shape_cloud(a, SR, KEY, 0.5, PROG, 3, SR)
    zero = shape_cloud(a, SR, KEY, 0.5, PROG, 3, SR, morph=Morph(b, lambda t, x: np.zeros_like(t)))
    assert np.array_equal(plain, zero)
    only_b = shape_cloud(a, SR, KEY, 0.5, PROG, 3, SR, morph=Morph(b, lambda t, x: np.ones_like(t)))
    assert _share_b(only_b) > 0.98


def test_morph_prob_is_checked():
    with pytest.raises(ValueError):
        shape_render([A, A], SR, KEY, 0.5, PROG, 1, SR, morph_layers=[B, B],
                     morph_prob=[lambda t, x: t])
    with pytest.raises(ValueError):
        shape_render([A], SR, KEY, 0.5, PROG, 1, SR, morph_layers=[B], morph_prob=0.5)


def test_protection_path_fingerprint():
    import hashlib
    rng = np.random.default_rng(11)
    t = np.arange(5 * SR) / SR
    x = np.column_stack([0.1 * np.sin(2 * np.pi * 330 * t) + 0.02 * rng.standard_normal(len(t)),
                         0.1 * np.sin(2 * np.pi * 331 * t) + 0.02 * rng.standard_normal(len(t))])
    for c in (0.7, 1.6, 2.9, 3.8):
        a = int(c * SR)
        x[a:a + 200] += 0.5 * rng.standard_normal((200, 2))
    expected = {0.0: 'b768d80f0414414b', 0.5: '6fa3864ae3251dc3', 1.0: 'a17809a4eb1c7114'}
    for s, digest in expected.items():
        y = shape_cloud(x, SR, KEY, s, ShapeProgram(start_s=1.0, spray_s=0.15, transient_protect=1.0),
                        4, 2 * SR)
        assert hashlib.sha256(np.ascontiguousarray(y).tobytes()).hexdigest()[:16] == digest, s


def test_detect_key_handles_silence_and_mono_columns():
    assert not detect_key(np.zeros((2 * SR, 2)), SR).confident
    assert not detect_key(np.zeros(0), SR).confident
    t = np.arange(2 * SR) / SR
    y = sum(0.1 * np.sin(2 * np.pi * 440.0 * 2 ** ((m - 69) / 12) * t) for m in (57, 61, 64))
    assert align_to_key(y[:, None], SR, KEY, KEY).shape == (len(y), 1)


def test_confidence_needs_a_margin_over_other_note_sets():
    from gss.keydetect import KeyGuess
    assert not KeyGuess(Key(0, 'major'), 0.83, Key(4, 'minor'), 0.80).confident
    assert KeyGuess(Key(9, 'major'), 0.89, Key(4, 'major'), 0.80).confident
