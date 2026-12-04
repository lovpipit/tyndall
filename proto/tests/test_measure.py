import numpy as np

from gss.measure import (
    dominant_out_of_key_ratio,
    format_table,
    out_of_key_ratio,
    pitch_class_profile,
)
from gss.scale import NOTE_NAMES, parse_key

SR = 44100
KEY = parse_key('A')


def tones(freqs, dur=3.0, amp=0.3):
    t = np.arange(int(dur * SR)) / SR
    return sum(amp * np.sin(2 * np.pi * f * t) for f in freqs)


def test_in_key_chord_has_no_out_of_key_energy():
    prof, med = pitch_class_profile(tones([220.0, 277.18, 329.63]), SR)
    assert abs(prof.sum() - 1.0) < 1e-9
    assert out_of_key_ratio(prof, KEY) < 0.02
    assert med < 10


def test_out_of_key_sine_is_detected():
    prof, _ = pitch_class_profile(tones([311.13]), SR)
    assert prof[NOTE_NAMES.index('D#')] > 0.9
    assert out_of_key_ratio(prof, KEY) > 0.9


def test_stereo_is_averaged():
    mono = tones([440.0])
    prof, _ = pitch_class_profile(np.stack([mono, mono], axis=1), SR)
    assert prof[NOTE_NAMES.index('A')] > 0.9


def test_silence_gives_empty_profile():
    prof, med = pitch_class_profile(np.zeros(SR), SR)
    assert prof.sum() == 0 and med == 0.0
    assert out_of_key_ratio(prof, KEY) == 0.0


def test_median_deviation_tracks_detuning():
    _, med = pitch_class_profile(tones([440.0 * 2 ** (30 / 1200)]), SR)
    assert 20 < med < 40


def test_format_table():
    table = format_table([('a', 0.0, 0.0, 1.5), ('b', 0.25, 0.5, 2.0)])
    lines = table.splitlines()
    assert len(lines) == 4
    assert lines[0].startswith('| name')
    assert '25.00' in lines[3] and '50.00' in lines[3] and '2.00' in lines[3]


def test_dominant_out_of_key_ratio_for_in_and_out_of_key_signals():
    assert dominant_out_of_key_ratio(tones([220.0, 277.18, 329.63]), SR, KEY) == 0.0
    assert abs(dominant_out_of_key_ratio(tones([311.13]), SR, KEY) - 1.0) < 1e-9


def test_dominant_out_of_key_ratio_ignores_weak_out_of_key_partial():
    strong_a = tones([440.0], amp=0.3)
    weak_dsharp = tones([311.13], amp=0.03)
    signal = strong_a + weak_dsharp
    profile, _ = pitch_class_profile(signal, SR)
    assert dominant_out_of_key_ratio(signal, SR, KEY) < 0.05
    assert out_of_key_ratio(profile, KEY) > 0.0


def test_dominant_out_of_key_ratio_for_silence():
    assert dominant_out_of_key_ratio(np.zeros(SR), SR, KEY) == 0.0


def test_pitch_class_profile_matches_pre_refactor_values():
    rng = np.random.default_rng(1)
    rich = (tones([110.0, 220.0, 330.0, 466.16, 1000.0, 1500.0])
            + 0.02 * rng.standard_normal(3 * SR))
    expected = {
        'chord': (tones([220.0, 277.18, 329.63]),
                  [0.0, 0.37394574895936555, 0.0, 0.0, 0.2843305743818576, 0.0, 0.0, 0.0, 0.0,
                   0.3417236766587768, 0.0, 0.0], 0.09063390150672035),
        'dsharp': (tones([311.13]),
                   [0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
                   0.15407344445250715),
        'detuned': (tones([440.0 * 2 ** (30 / 1200)]),
                    [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0],
                    30.162908382902742),
        'rich': (rich,
                 [0.0, 0.0, 0.0, 0.0, 0.15371963199276348, 0.0, 0.17032946115182024,
                  2.1888133991453607e-06, 0.0, 0.35608897719089505, 0.17983900542950634,
                  0.14002073542161558], 1.7699130496382054),
        'silence': (np.zeros(SR), [0.0] * 12, 0.0),
    }
    for name, (sig, prof_ref, med_ref) in expected.items():
        prof, med = pitch_class_profile(sig, SR)
        np.testing.assert_allclose(prof, prof_ref, rtol=1e-9, atol=1e-15, err_msg=name)
        assert abs(med - med_ref) < 1e-9 * max(1.0, med_ref), name
