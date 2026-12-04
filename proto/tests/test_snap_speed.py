"""Retune speed (vibrato kept at slow speeds) and noise / transient snap strength."""
import numpy as np
import pytest

import gss.keydetect as keydetect
from gss.keydetect import align_to_key
from gss.measure import out_of_key_ratio, pitch_class_profile
from gss.scale import parse_key
from gss.snap import SnapConfig, snap_to_key, snapped_signal

SR = 44100
KEY = parse_key('A')
T = np.arange(4 * SR) / SR


def _tone(f_inst, amp=0.2, harmonics=6):
    phase = 2 * np.pi * np.cumsum(f_inst) / SR
    return sum(amp / h * np.sin(h * phase) for h in range(1, harmonics + 1))


def _pitch_track(y, n=4096, hop=256):
    """Fundamental near A4 per frame, in cents re. 440 Hz (parabolic peak interpolation)."""
    w = np.hanning(n)
    f = np.fft.rfftfreq(n, 1 / SR)
    band = np.flatnonzero((f > 380) & (f < 560))
    out = []
    for i in range(0, len(y) - n, hop):
        spec = np.abs(np.fft.rfft(y[i:i + n] * w))
        k = band[np.argmax(spec[band])]
        a, b, c = np.log(spec[k - 1:k + 2] + 1e-12)
        out.append(1200 * np.log2((k + 0.5 * (a - c) / (a - 2 * b + c)) * SR / n / 440.0))
    track = np.array(out)
    return track[len(track) // 4:3 * len(track) // 4]


VIBRATO = 440 * 2 ** (40 / 1200 * np.sin(2 * np.pi * 5.5 * T))   # +-40 cents at 5.5 Hz
SHARP = np.full_like(T, 440 * 2 ** (30 / 1200))                  # steady 30 cents sharp


def _snap(f_inst, retune_ms, n_fft=4096):
    cfg = SnapConfig(n_fft=n_fft, hop=n_fft // 8, retune_ms=retune_ms)
    return snapped_signal(snap_to_key(_tone(f_inst), SR, KEY, cfg))


def test_instant_snap_flattens_vibrato():
    assert _pitch_track(_tone(VIBRATO)).std() > 20.0
    assert _pitch_track(_snap(VIBRATO, 0.0)).std() < 5.0


@pytest.mark.parametrize('retune_ms', [200.0, 600.0])
def test_slow_retune_keeps_vibrato(retune_ms):
    # Measured: sd 24.8 / 25.2 cents against 25.4 in the source.
    assert _pitch_track(_snap(VIBRATO, retune_ms)).std() > 20.0


def test_vibrato_kept_more_as_retune_slows():
    sd = [_pitch_track(_snap(VIBRATO, r)).std() for r in (0.0, 30.0, 60.0, 200.0)]
    assert sd == sorted(sd)


@pytest.mark.parametrize('retune_ms', [0.0, 60.0, 200.0])
def test_steady_detuning_is_still_corrected(retune_ms):
    assert abs(_pitch_track(_snap(SHARP, retune_ms)).mean()) < 5.0


def test_default_is_instant():
    assert SnapConfig().retune_ms == 0.0


def test_long_frames_cannot_keep_vibrato():
    # Why the retune speed uses short frames: 16384-point frames turn vibrato into steady
    # sidebands, which a slow retune still pulls flat.
    assert _pitch_track(_snap(VIBRATO, 300.0, n_fft=16384)).std() < 15.0


def test_align_uses_short_frames_for_retune(monkeypatch):
    seen = []
    original = keydetect._snap_part

    def recording(part, sr, key, cfg, extra=None):
        seen.append((cfg.n_fft, cfg.retune_ms, cfg.strength))
        return original(part, sr, key, cfg, extra)

    monkeypatch.setattr(keydetect, '_snap_part', recording)
    x = _tone(VIBRATO)
    align_to_key(x, SR, KEY, KEY)
    align_to_key(x, SR, KEY, KEY, retune_ms=150.0)
    align_to_key(x, SR, KEY, KEY, noise_strength=0.5, transient_strength=0.25)
    assert seen[0] == (16384, 0.0, 1.0)
    assert seen[1] == (keydetect.RETUNE_FFT, 150.0, 1.0)
    assert (keydetect.TRANSIENT_FFT, 0.0, 0.25) in seen[2:]
    assert (16384, 0.0, 0.5) in seen[2:]


def _noise_band(seconds=4.0, seed=0):
    rng = np.random.default_rng(seed)
    y = rng.standard_normal(int(seconds * SR)) * 0.05
    spec = np.fft.rfft(y)
    f = np.fft.rfftfreq(len(y), 1 / SR)
    spec[(f < 200) | (f > 3000)] = 0
    return np.fft.irfft(spec, len(y))


def _ook(y):
    profile, _ = pitch_class_profile(y, SR)
    return out_of_key_ratio(profile, KEY)


def test_noise_snap_strength_pulls_noise_into_key():
    noise = _noise_band()
    off = align_to_key(noise, SR, KEY, KEY, noise_strength=0.0)
    half = align_to_key(noise, SR, KEY, KEY, noise_strength=0.5)
    full = align_to_key(noise, SR, KEY, KEY, noise_strength=1.0)
    # Flat noise is about 5/12 out of key; snapping its peaks moves them onto the scale.
    assert _ook(off) > 0.3
    assert _ook(full) < 0.5 * _ook(off)
    assert _ook(full) <= _ook(half) <= _ook(off)
    level = np.sqrt(np.mean(full ** 2)) / np.sqrt(np.mean(noise ** 2))
    assert 0.7 < level < 1.4


def test_strengths_are_checked():
    with pytest.raises(ValueError):
        align_to_key(_noise_band(1.0), SR, KEY, KEY, noise_strength=1.5)
    with pytest.raises(ValueError):
        align_to_key(_noise_band(1.0), SR, KEY, KEY, transient_strength=-0.1)
    with pytest.raises(ValueError):
        align_to_key(_noise_band(1.0), SR, KEY, KEY, retune_ms=-1.0)


# --- review round: leaps, halfway points, start of notes, hop, out-of-range peaks, level ---

def _track_near(y, lo_hz, hi_hz, start_s, stop_s, n=4096, hop=256):
    """MIDI pitch of the strongest peak between lo_hz and hi_hz, frame by frame."""
    w = np.hanning(n)
    f = np.fft.rfftfreq(n, 1 / SR)
    band = np.flatnonzero((f > lo_hz) & (f < hi_hz))
    out = []
    for i in range(int(start_s * SR), int(stop_s * SR) - n, hop):
        spec = np.abs(np.fft.rfft(y[i:i + n] * w))
        k = band[np.argmax(spec[band])]
        a, b, c = np.log(spec[k - 1:k + 2] + 1e-12)
        hz = (k + 0.5 * (a - c) / (a - 2 * b + c)) * SR / n
        out.append(69 + 12 * np.log2(hz / 440.0))
    return np.array(out)


def _retune_cfg(retune_ms, hop_div=16):
    return SnapConfig(n_fft=4096, hop=4096 // hop_div, fmin=30.0, retune_ms=retune_ms)


def test_legato_leap_lands_on_the_new_note():
    # A2 +20 cents straight into C#3 -15 cents: the bass partial keeps its track, but the
    # new note must not be pulled back towards the old one (it stayed on B2 for 250 ms).
    t = np.arange(3 * SR) / SR
    midi = np.where(t < 1.5, 45.2, 48.85)
    y = _tone(440.0 * 2 ** ((midi - 69) / 12), harmonics=4)
    out = snapped_signal(snap_to_key(y, SR, KEY, _retune_cfg(100.0)))
    pitch = _track_near(out, 90, 160, 1.65, 1.95)
    assert np.all(np.abs(pitch - 49.0) < 0.3)


def test_halfway_vibrato_keeps_one_target():
    # Centre 15 cents above the A / B halfway point, +-40 cents vibrato: the target must not
    # flip between A4 and B4 (the mean was +53 cents, half way, before hysteresis).
    f = 440 * 2 ** ((115 + 40 * np.sin(2 * np.pi * 5.5 * T)) / 1200)
    out = snapped_signal(snap_to_key(_tone(f), SR, KEY, _retune_cfg(200.0)))
    mean = _pitch_track(out).mean()
    assert min(abs(mean), abs(mean - 200.0)) < 25.0


def test_vibrato_across_a_note_boundary_snaps_to_its_centre():
    # Centre A#4 +40 cents, +-80 cents vibrato: only a smoothed centre keeps B4 as target
    # (snapping from the instantaneous pitch gave a mean of +149 cents).
    f = 440 * 2 ** ((140 + 80 * np.sin(2 * np.pi * 5.5 * T)) / 1200)
    out = snapped_signal(snap_to_key(_tone(f), SR, KEY, _retune_cfg(200.0)))
    track = _pitch_track(out)
    assert abs(track.mean() - 200.0) < 20.0 and track.min() > 100.0


def test_a_new_note_is_pulled_in_at_the_retune_speed():
    out = snapped_signal(snap_to_key(_tone(SHARP), SR, KEY, _retune_cfg(200.0)))
    start = 0.05
    early = _track_near(out, 380, 560, start + 0.05, start + 0.2).mean()
    late = _track_near(out, 380, 560, 1.0, 1.4).mean()
    assert 0.05 < early - 69 < 0.28      # still partly sharp after about 0.1 s
    assert abs(late - 69) < 0.05         # in tune well after a few time constants


@pytest.mark.parametrize('strength', [0.5])
def test_partial_strength_with_retune(strength):
    cfg = SnapConfig(n_fft=4096, hop=256, retune_ms=100.0, strength=strength)
    out = snapped_signal(snap_to_key(_tone(SHARP), SR, KEY, cfg))
    assert abs(_pitch_track(out).mean() - 15.0) < 4.0


def test_retune_hardly_depends_on_the_hop():
    sd = [_pitch_track(snapped_signal(snap_to_key(_tone(VIBRATO), SR, KEY,
                                                  _retune_cfg(200.0, div)))).std()
          for div in (8, 16, 32)]
    assert max(sd) / min(sd) < 1.15


def test_out_of_range_peaks_do_not_seed_a_track():
    from gss.snap import _retune_step
    cfg = _retune_cfg(100.0)
    pk = np.array([10])
    # Last frame this peak was out of range (its stored centre is garbage).
    slow = (pk, np.array([-36.4]), np.array([0.0]), np.array([-36.0]), np.array([False]),
            np.array([0.0]))
    t_in, correction, state = _retune_step(pk, np.array([69.2]), np.array([True]), slow, KEY,
                                           cfg, 0.1, 0.1)
    assert t_in[0] == 69 and abs(correction[0] - 0.1 * (69 - 69.2)) < 1e-12
    assert state[1][0] == pytest.approx(69.2)


def test_noise_snap_does_not_take_the_alignment_shift():
    from gss.scale import Key
    rng = np.random.default_rng(2)
    y = rng.standard_normal(3 * SR) * 0.05
    spec = np.fft.rfft(y)
    f = np.fft.rfftfreq(len(y), 1 / SR)
    spec[(f < 1500) | (f > 3000)] = 0
    noise = np.fft.irfft(spec, len(y))
    out = align_to_key(noise, SR, Key(0, 'major'), KEY, noise_strength=1.0)
    power = np.abs(np.fft.rfft(out)) ** 2
    # Shifted down 3 semitones the top of the band would be nearly empty (6%).
    assert power[(f >= 2500) & (f < 3000)].sum() / power.sum() > 0.2


def test_prepared_slot_keeps_its_level():
    # Noise-heavy material: the soft-mask parts overlap, so moving them separately lost
    # about 0.4 dB before the final level match.
    rng = np.random.default_rng(4)
    tone = _tone(SHARP)
    f = np.fft.rfftfreq(len(tone), 1 / SR)
    spec = np.fft.rfft(rng.standard_normal(len(tone)))
    spec[(f < 200) | (f > 6000)] = 0
    spec[f > 0] /= np.sqrt(f[f > 0] / 200)
    noise = np.fft.irfft(spec, len(tone))
    mix = tone + noise * 0.6 * np.sqrt(np.mean(tone ** 2)) / np.sqrt(np.mean(noise ** 2))
    for i in range(1, 4):
        mix[i * SR:i * SR + 200] += 0.4 * rng.standard_normal(200)
    for kwargs in ({}, {'noise_strength': 1.0}, {'noise_strength': 1.0, 'transient_strength': 1.0}):
        out = align_to_key(mix, SR, KEY, KEY, **kwargs)
        level_db = 20 * np.log10(np.sqrt(np.mean(out ** 2)) / np.sqrt(np.mean(mix ** 2)))
        assert abs(level_db) < 0.2, kwargs


def test_config_and_arguments_are_checked():
    for bad in ({'retune_ms': -1.0}, {'centre_ms': 0.0}, {'centre_ms': float('nan')},
                {'centre_jump_semitones': 0.0}, {'hysteresis_cents': -5.0}):
        with pytest.raises(ValueError):
            SnapConfig(**bad)
    x = _noise_band(0.5)
    for bad in ({'mode': 'bogus'}, {'snap_fft': 4097}, {'snap_fft': 128}):
        with pytest.raises(ValueError):
            align_to_key(x, SR, KEY, KEY, **bad)


def _glide_down():
    """E5 +10 cents with vibrato, a 100 ms glide down to C#5 +25 cents with vibrato."""
    n = int(1.0 * SR)
    t = np.arange(n) / SR
    vib = 35.0 * np.sin(2 * np.pi * 5.5 * t) * np.clip((t - 0.25) / 0.2, 0, 1)
    cents = np.concatenate([710.0 + vib, 425.0 + vib, np.full(int(0.3 * SR), 425.0)])
    g = int(0.1 * SR)
    cents[n:n + g] = cents[n - 1] + (cents[n + g] - cents[n - 1]) * np.linspace(0, 1, g)
    return _tone(440.0 * 2 ** (cents / 1200), harmonics=12), 1.0


def test_glided_note_takes_its_own_target():
    # After the glide the smoothed centre comes down from the old note; with too wide a
    # hysteresis band the new note never took over (it sat on D5 for 0.6 s).
    y, onset = _glide_down()
    cfg = SnapConfig(n_fft=4096, hop=256, fmin=30.0, fmax=0.45 * SR, retune_ms=60.0)
    from gss.keydetect import _snap_part
    from gss.transient import split_three
    _, harmonic, _ = split_three(y, SR)
    out = _snap_part(harmonic, SR, KEY, cfg)
    pitch = _track_near(out, 520, 640, onset + 0.3, onset + 0.9)
    assert abs(pitch.mean() - 73.0) < 0.15
