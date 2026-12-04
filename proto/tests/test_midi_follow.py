"""Noise / transient follow amounts for MIDI transposition."""
import numpy as np
import pytest
from scipy.signal import butter, sosfilt

import gss.midi as midi_module
from gss.midi import Note, VoiceParams, _static_owners, _transpose_layer, render_midi
from gss.scale import parse_key
from gss.shape import ShapeProgram
from gss.transpose import transpose_diatonic, transpose_semitones

SR = 44100
KEY = parse_key('A')


def _material():
    rng = np.random.default_rng(1)
    n = 3 * SR
    t = np.arange(n) / SR
    pad = sum(0.08 * np.sin(2 * np.pi * f * t) for f in (220.0, 277.18, 329.63))
    times = np.arange(0.3, 2.8, 0.37)
    clicks = np.zeros(n)
    m = int(0.006 * SR)
    for c in times:
        a = int(c * SR)
        clicks[a:a + m] += 0.6 * rng.standard_normal(m) * np.exp(-np.arange(m) / (0.0015 * SR))
    return np.column_stack([pad + clicks, pad + 0.9 * clicks]), times


def _hf_envelope(y, hop=441):
    sos = butter(4, 3000, 'hp', fs=SR, output='sos')
    h = sosfilt(sos, y.sum(axis=1))
    k = len(h) // hop
    return np.sqrt((h[:k * hop].reshape(k, hop) ** 2).mean(axis=1))


def _pre_echo_db(y, times, hop=441):
    """Mean high-band energy 20-120 ms before each click relative to the click itself."""
    e = _hf_envelope(y, hop) ** 2
    pre, peak = [], []
    for c in times:
        i = int(c * SR / hop)
        if i >= 12:
            pre.append(e[i - 12:i - 2].mean())
            peak.append(e[i:i + 3].max())
    return 10 * np.log10(np.mean(pre) / np.mean(peak))


def _level_near(y, f0, width=10.0):
    spec = np.abs(np.fft.rfft(y[:, 0] * np.hanning(len(y))))
    f = np.fft.rfftfreq(len(y), 1 / SR)
    return 20 * np.log10(spec[(f > f0 - width) & (f < f0 + width)].max())


def test_full_follow_is_the_old_whole_layer_transposition():
    x, _ = _material()
    expected = transpose_diatonic(x, SR, KEY, 7)
    assert np.array_equal(_transpose_layer(x, SR, KEY, VoiceParams(), 7), expected)


def test_unfollowed_transients_stay_sharp_and_in_time():
    # Measured: pre-echo -39 dB when everything moves, -61 dB when transients stay.
    x, times = _material()
    moved = _transpose_layer(x, SR, KEY, VoiceParams(), 7)
    kept = _transpose_layer(x, SR, KEY, VoiceParams(noise_follow=0.0, transient_follow=0.0), 7)
    assert _pre_echo_db(moved, times) > -45.0
    assert _pre_echo_db(kept, times) < -52.0
    assert np.corrcoef(_hf_envelope(kept), _hf_envelope(x))[0, 1] > 0.99


@pytest.mark.parametrize('follow', [(1.0, 1.0), (0.0, 0.0), (1.0, 0.0)])
def test_pitched_part_still_moves(follow):
    x, _ = _material()
    y = _transpose_layer(x, SR, KEY, VoiceParams(noise_follow=follow[0], transient_follow=follow[1]), 7)
    # +7 scale steps = one octave: the 220 Hz partial is gone, 440 Hz (from 220) is there.
    assert _level_near(x, 220.0) - _level_near(y, 220.0) > 20.0
    assert _level_near(y, 440.0) > _level_near(y, 220.0) + 20.0


def test_fractional_semitone_shift():
    t = np.arange(2 * SR) / SR
    tone = 0.3 * np.sin(2 * np.pi * 440.0 * t)
    y = transpose_semitones(tone, SR, 0.5)
    spec = np.abs(np.fft.rfft(y[SR // 2:-SR // 2] * np.hanning(SR)))
    f = np.fft.rfftfreq(SR, 1 / SR)
    assert abs(f[np.argmax(spec)] - 440.0 * 2 ** (0.5 / 12)) < 2.0


@pytest.mark.parametrize('name', ['noise_follow', 'transient_follow'])
@pytest.mark.parametrize('value', [-0.1, 1.5])
def test_follow_amounts_are_validated(name, value):
    x, _ = _material()
    voice = VoiceParams(**{name: value})
    with pytest.raises(ValueError):
        render_midi([Note(0.0, 0.2, 64)], [x], SR, KEY, 57, 0.5,
                    ShapeProgram(start_s=0.5), 1, SR // 2, voice)


def test_shared_cache_keeps_follow_settings_apart():
    x, _ = _material()
    prog = ShapeProgram(start_s=0.5, spray_s=0.05)
    notes = [Note(0.0, 0.3, 64)]
    voices = [VoiceParams(release_s=0.1), VoiceParams(release_s=0.1, noise_follow=0.0, transient_follow=0.0)]
    shared = {}
    shared_out = [render_midi(notes, [x], SR, KEY, 57, 0.5, prog, 2, SR // 2, v, cache=shared) for v in voices]
    fresh_out = [render_midi(notes, [x], SR, KEY, 57, 0.5, prog, 2, SR // 2, v, cache={}) for v in voices]
    assert len(shared) == 2
    for a, b in zip(shared_out, fresh_out):
        assert np.array_equal(a, b)
    assert not np.array_equal(shared_out[0], shared_out[1])


def test_one_owner_per_group_of_simultaneous_notes():
    notes = [
        Note(0.0, 1.0, 57),
        Note(0.005, 2.0, 61),  # within 10 ms of the first: same group, longest wins
        Note(1.0, 0.5, 64),
        Note(1.0, 0.5, 66, velocity=120),  # same length: the louder one wins
        Note(2.0, 0.5, 64),
    ]
    assert _static_owners(notes) == [False, True, False, True, True]


def _chord_hf_ratio(monkeypatch=None):
    x, _ = _material()
    prog = ShapeProgram(start_s=0.5, spray_s=0.05, transient_protect=1.0)
    voice = VoiceParams(release_s=0.0, noise_follow=0.0, transient_follow=0.0)
    out_len = int(1.2 * SR)
    cache = {}
    chord = render_midi([Note(0.0, 1.0, m) for m in (57, 61, 64)], [x], SR, KEY, 57, 0.5,
                        prog, 4, out_len, voice, cache=cache)
    single = render_midi([Note(0.0, 1.0, 57)], [x], SR, KEY, 57, 0.5, prog, 4, out_len, voice,
                         cache=cache)
    hf = lambda y: float(np.sum(_hf_envelope(y) ** 2))
    return hf(chord) / hf(single)


def test_simultaneous_notes_play_the_unmoved_parts_once():
    # The clicks do not move with the notes; a three-note chord must not stack three copies.
    assert 0.7 < _chord_hf_ratio() < 1.5


def test_stacking_check_detects_copies(monkeypatch):
    monkeypatch.setattr(midi_module, '_static_owners', lambda notes, tol_s=0.010: [True] * len(notes))
    assert _chord_hf_ratio() > 1.8


# --- review round: follow semantics with stand-in parts ---

def _stub_parts(monkeypatch, record):
    n = 4096
    a = np.full((n, 2), 1.0)   # transient
    b = np.full((n, 2), 10.0)  # harmonic
    c = np.full((n, 2), 100.0)  # noise
    names = {id(a): 'transient', id(b): 'harmonic', id(c): 'noise'}
    monkeypatch.setattr(midi_module, 'split_three', lambda x, sr: (a, b, c))

    def fake_semitones(part, sr, semitones, n_fft=16384, hop=2048):
        record.append((names[id(part)], semitones, n_fft))
        return part * 2.0

    def fake_diatonic(part, sr, key, steps):
        record.append((names[id(part)], steps, 'diatonic'))
        return part * 3.0

    monkeypatch.setattr(midi_module, 'transpose_semitones', fake_semitones)
    monkeypatch.setattr(midi_module, 'transpose_diatonic', fake_diatonic)
    return a, b, c


def test_parts_move_by_their_share_of_the_root_shift(monkeypatch):
    record = []
    a, b, c = _stub_parts(monkeypatch, record)
    voice = VoiceParams(noise_follow=0.5, transient_follow=0.25)
    out = _transpose_layer(np.zeros((4096, 2)), SR, KEY, voice, 4, True, 57)
    # A major from A: +4 steps = E = 7 semitones.
    assert sorted(record) == sorted([('harmonic', 4, 'diatonic'), ('noise', 3.5, 16384),
                                     ('transient', 1.75, 2048)])
    assert np.allclose(out, 3 * b + 2 * c + 2 * a)


@pytest.mark.parametrize('with_static', [True, False])
def test_unmoved_parts_are_left_alone_or_left_out(monkeypatch, with_static):
    record = []
    a, b, c = _stub_parts(monkeypatch, record)
    voice = VoiceParams(noise_follow=0.0, transient_follow=0.0)
    out = _transpose_layer(np.zeros((4096, 2)), SR, KEY, voice, 4, with_static, 57)
    assert record == [('harmonic', 4, 'diatonic')]
    assert np.allclose(out, 3 * b + (a + c if with_static else 0.0))


def test_noise_can_follow_while_transients_stay(monkeypatch):
    record = []
    a, b, c = _stub_parts(monkeypatch, record)
    voice = VoiceParams(noise_follow=1.0, transient_follow=0.0)
    out = _transpose_layer(np.zeros((4096, 2)), SR, KEY, voice, 4, True, 57)
    assert sorted(record) == sorted([('harmonic', 4, 'diatonic'), ('noise', 7.0, 16384)])
    assert np.allclose(out, 3 * b + 2 * c + a)


def test_root_shift_follows_the_root_key_not_the_tonic():
    from gss.midi import _root_shift
    # A major, root key C#: pressing E is 2 scale steps and 3 semitones (C# -> E).
    assert _root_shift(KEY, VoiceParams(), 61, 2) == 3
    assert _root_shift(KEY, VoiceParams(), 57, 2) == 4
    assert _root_shift(KEY, VoiceParams(mode='chromatic'), 61, 3) == 3


def test_following_transients_use_a_short_window():
    # Measured: -39 dB with the long window, about -55 dB with the short one.
    x, times = _material()
    y = _transpose_layer(x, SR, KEY, VoiceParams(noise_follow=0.0, transient_follow=1.0), 7)
    assert _pre_echo_db(y, times) < -50.0


def test_unmoved_noise_keeps_its_place_and_level():
    from scipy.signal import butter, sosfiltfilt
    rng = np.random.default_rng(3)
    sos = butter(4, [1000, 2500], 'bandpass', fs=SR, output='sos')
    noise = sosfiltfilt(sos, rng.standard_normal((3 * SR, 2)), axis=0) * 0.3
    y = _transpose_layer(noise, SR, KEY, VoiceParams(noise_follow=0.0, transient_follow=0.0), 7)
    level_db = 10 * np.log10(np.sum(y ** 2) / np.sum(noise ** 2))
    spec_in = np.abs(np.fft.rfft(noise[:, 0])) ** 2
    spec_out = np.abs(np.fft.rfft(y[:, 0])) ** 2
    f = np.fft.rfftfreq(len(noise), 1 / SR)[1:]
    centroid = lambda p: np.sum(np.log2(f) * p[1:]) / np.sum(p[1:])
    # Reviewer measured +5 semitones and -3.1 dB with the old soft harmonic mask.
    assert abs(level_db) < 1.0
    assert abs(12 * (centroid(spec_out) - centroid(spec_in))) < 1.0
