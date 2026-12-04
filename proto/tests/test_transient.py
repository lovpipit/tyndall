"""Transient detection, splitting, and transient protection in the shape engines."""
import numpy as np
import pytest
from scipy.signal import butter, sosfilt

from gss.scale import parse_key
from gss.shape import ShapeProgram, shape_cloud
from gss.transient import split_three, split_transients, transient_mask

SR = 44100
KEY = parse_key('A')
CLICK_TIMES = [0.5, 1.2, 1.9, 2.5]


def _clicks(n, times, rng, amp=0.8, dur_s=0.004, tau_s=0.001):
    out = np.zeros(n)
    m = int(dur_s * SR)
    for c in times:
        a = int(c * SR)
        out[a:a + m] += amp * rng.standard_normal(m) * np.exp(-np.arange(m) / (tau_s * SR))
    return out


def _sine_and_clicks():
    t = np.arange(3 * SR) / SR
    sine = 0.3 * np.sin(2 * np.pi * 440.0 * t) * np.minimum(t / 0.3, 1.0)
    clicks = _clicks(len(t), CLICK_TIMES, np.random.default_rng(0))
    near = np.zeros(len(t), dtype=bool)
    for c in CLICK_TIMES:
        near[int((c - 0.025) * SR):int((c + 0.025) * SR)] = True
    return sine, clicks, near


def _energy(y, mask=None):
    return float(np.sum((y if mask is None else y[mask]) ** 2))


@pytest.mark.parametrize('stereo', [False, True])
def test_parts_sum_to_input(stereo):
    sine, clicks, _ = _sine_and_clicks()
    x = sine + clicks
    if stereo:
        x = np.column_stack([x, 0.5 * sine])
    transient, rest = split_transients(x, SR)
    assert transient.shape == x.shape
    assert np.max(np.abs(transient + rest - x)) < 1e-9
    t3, h3, n3 = split_three(x, SR)
    assert np.max(np.abs(t3 + h3 + n3 - x)) < 1e-9


def test_empty_and_bad_shapes():
    t, r = split_transients(np.zeros(0), SR)
    assert t.shape == r.shape == (0,)
    with pytest.raises(ValueError):
        split_transients(np.zeros((100, 3)), SR)
    with pytest.raises(ValueError):
        transient_mask(np.zeros(10))


def test_mask_stays_in_unit_range():
    rng = np.random.default_rng(4)
    power = rng.exponential(1.0, (513, 200)) * np.linspace(0.1, 10.0, 200)
    m = transient_mask(power)
    assert m.min() >= 0.0 and m.max() <= 1.0


def test_clicks_go_to_the_transient_part():
    sine, clicks, near = _sine_and_clicks()
    transient, rest = split_transients(sine + clicks, SR)
    assert _energy(transient, near) / _energy(transient) > 0.95
    assert _energy(transient, near) / _energy(clicks, near) > 0.9
    # The steady tone stays in the rest, apart from the frames around each click.
    assert _energy(rest, ~near) / _energy(sine, ~near) > 0.99
    assert _energy(transient, ~near) / _energy(sine, ~near) < 1e-3
    _, harmonic, _ = split_three(sine + clicks, SR)
    assert _energy(harmonic, ~near) / _energy(sine, ~near) > 0.99


def test_steady_noise_is_mostly_not_transient():
    noise = 0.1 * np.random.default_rng(5).standard_normal(3 * SR)
    transient, _ = split_transients(noise, SR)
    assert _energy(transient) / _energy(noise) < 0.1


def test_stereo_mask_is_linked_but_follows_each_channel():
    sine, clicks, near = _sine_and_clicks()
    x = np.column_stack([sine + clicks, sine])
    transient, _ = split_transients(x, SR)
    # Clicks only on the left: the right channel's steady tone is not dragged in.
    assert _energy(transient[:, 1]) / _energy(x[:, 1]) < 1e-3
    assert _energy(transient[:, 0], near) / _energy(clicks, near) > 0.9


# --- transient protection in the shape engines ---

def _pad_with_clicks():
    rng = np.random.default_rng(1)
    n = 8 * SR
    t = np.arange(n) / SR
    pad = sum(0.08 * np.sin(2 * np.pi * f * t) for f in (220.0, 277.18, 329.63))
    base = np.arange(0.3, 7.8, 0.37)
    times = base + rng.uniform(-0.05, 0.05, len(base))
    clicks = _clicks(n, times, rng, amp=0.6, dur_s=0.006, tau_s=0.0015)
    return np.column_stack([pad + clicks, pad + 0.9 * clicks])


def _hf_envelope(y, hop=441):
    sos = butter(4, 3000, 'hp', fs=SR, output='sos')
    h = sosfilt(sos, y.sum(axis=1))
    k = len(h) // hop
    return np.sqrt((h[:k * hop].reshape(k, hop) ** 2).mean(axis=1))


def _protected_corr(x, s, protect):
    start, out_len = 1.0, 5 * SR
    prog = ShapeProgram(start_s=start, speed=1.0, spray_s=0.15, transient_protect=protect)
    y = shape_cloud(x, SR, KEY, s, prog, 3, out_len)
    ref = x[int(start * SR):int(start * SR) + out_len]
    level = np.sqrt(np.mean(y ** 2)) / np.sqrt(np.mean(ref ** 2))
    return float(np.corrcoef(_hf_envelope(y), _hf_envelope(ref))[0, 1]), level


@pytest.mark.parametrize('s', [0.5, 1.0])
def test_protection_keeps_attacks_in_time(s):
    # Measured: corr about 0.04 / 0.21 without protection, 0.97 with it.
    x = _pad_with_clicks()
    unprotected, _ = _protected_corr(x, s, 0.0)
    protected, level = _protected_corr(x, s, 1.0)
    assert unprotected < 0.5
    assert protected > 0.9
    assert 0.9 < level < 1.1


def test_protection_helps_short_grains_too():
    # 30 ms Poisson grains still modulate the level, so the gain is smaller (0.01 -> 0.59).
    x = _pad_with_clicks()
    unprotected, _ = _protected_corr(x, 0.0, 0.0)
    protected, _ = _protected_corr(x, 0.0, 1.0)
    assert protected > unprotected + 0.3


def test_protection_amount_is_clamped():
    x = _pad_with_clicks()[:4 * SR]
    prog = ShapeProgram(start_s=1.0, spray_s=0.15, transient_protect=1.0)
    a = shape_cloud(x, SR, KEY, 0.5, prog, 9, 2 * SR)
    b = shape_cloud(x, SR, KEY, 0.5, ShapeProgram(start_s=1.0, spray_s=0.15, transient_protect=3.0), 9, 2 * SR)
    assert np.array_equal(a, b)
    assert ShapeProgram().transient_protect == 0.0


# --- review round: pin the detector's behaviour down ---

def test_hold_spreads_one_onset_over_its_frames():
    power = np.ones((257, 40))
    power[:, 20] = 100.0  # one broadband frame, +20 dB
    m = transient_mask(power)
    assert np.allclose(m[128, 18:25], [0.0, 0.5, 1.0, 1.0, 0.7, 0.4, 0.0], atol=0.02)


def test_attack_on_the_first_sample_is_found():
    rng = np.random.default_rng(6)
    x = 0.01 * rng.standard_normal(2 * SR)
    x += _clicks(len(x), [0.0], rng)
    transient, _ = split_transients(x, SR)
    head = slice(0, int(0.02 * SR))
    assert _energy(transient[head]) / _energy(x[head]) > 0.9


@pytest.mark.parametrize('rel_db', [-34.0, -54.0])
def test_quiet_clicks_under_a_loud_tone_are_found(rel_db):
    rng = np.random.default_rng(7)
    t = np.arange(3 * SR) / SR
    tone = 0.5 * np.sin(2 * np.pi * 220.0 * t)
    times = [0.5, 1.0, 1.5, 2.0, 2.5]
    clicks = _clicks(len(t), times, rng, amp=5.0 * 10 ** (rel_db / 20))
    near = np.zeros(len(t), dtype=bool)
    for c in times:
        near[int((c - 0.02) * SR):int((c + 0.03) * SR)] = True
    transient, _ = split_transients(tone + clicks, SR)
    assert np.dot(transient[near], clicks[near]) / _energy(clicks, near) > 0.9


def test_linked_mask_drags_the_quiet_channel_along():
    # Left: tone and clicks; right: quiet independent noise with no clicks of its own.
    sine, clicks, near = _sine_and_clicks()
    right = 0.05 * np.random.default_rng(8).standard_normal(len(sine))
    transient, _ = split_transients(np.column_stack([sine + clicks, right]), SR)
    # One linked mask: the right channel is cut at the same cells (0.04 with per-channel masks).
    assert _energy(transient[:, 1], near) / _energy(right, near) > 0.2


def test_harmonic_part_holds_tones_not_noise_or_clicks():
    sine, clicks, near = _sine_and_clicks()
    transient, harmonic, noise = split_three(sine + clicks, SR)
    assert np.dot(harmonic[near], clicks[near]) / _energy(clicks, near) < 0.05
    white = 0.1 * np.random.default_rng(9).standard_normal(3 * SR)
    _, h_w, n_w = split_three(white, SR)
    assert _energy(h_w) / _energy(white) < 0.05
    assert _energy(n_w) / _energy(white) > 0.5
    t = np.arange(3 * SR) / SR
    bass = sum(0.2 / h * np.sin(2 * np.pi * 55.0 * h * t) for h in range(1, 20))
    _, h_b, _ = split_three(bass, SR)
    assert _energy(h_b) / _energy(bass) > 0.95


def test_params_are_checked():
    from gss.transient import TransientParams
    with pytest.raises(ValueError):
        TransientParams(rise_db=0.0)
    with pytest.raises(ValueError):
        TransientParams(vert_lo=0.8, vert_hi=0.8)
    with pytest.raises(ValueError):
        TransientParams(peak_lo_db=12.0, peak_hi_db=3.0)


def test_protection_scales_only_the_transient_spray(monkeypatch):
    import gss.shape as shape_module
    seen = []
    original = shape_module._shape_cloud

    def recording(signal, sr, key, s, prog, seed, out_len, curves, alt):
        seen.append((prog.spray_s, prog.transient_protect))
        return original(signal, sr, key, s, prog, seed, out_len, curves, alt)

    monkeypatch.setattr(shape_module, '_shape_cloud', recording)
    x = _pad_with_clicks()[:4 * SR]
    prog = ShapeProgram(start_s=1.0, spray_s=0.2, transient_protect=0.25)
    shape_cloud(x, SR, KEY, 0.5, prog, 9, SR)
    assert seen[1:] == [(0.2, 0.0), (pytest.approx(0.15), 0.0)]


def test_protection_does_nothing_without_spray():
    x = _pad_with_clicks()[:4 * SR]
    off = shape_cloud(x, SR, KEY, 0.5, ShapeProgram(start_s=1.0, spray_s=0.0), 9, SR)
    on = shape_cloud(
        x, SR, KEY, 0.5, ShapeProgram(start_s=1.0, spray_s=0.0, transient_protect=1.0), 9, SR
    )
    assert np.array_equal(off, on)


def test_sweep_honours_protection():
    from gss.shape import shape_sweep
    x = _pad_with_clicks()[:5 * SR]
    prog = ShapeProgram(start_s=1.0, spray_s=0.15)
    plain = shape_sweep([x], SR, KEY, [0.3, 0.8], prog, 5, 3 * SR)
    kept = shape_sweep([x], SR, KEY, [0.3, 0.8], ShapeProgram(start_s=1.0, spray_s=0.15,
                                                               transient_protect=1.0), 5, 3 * SR)
    ref = x[SR:4 * SR]
    corr = lambda y: np.corrcoef(_hf_envelope(y), _hf_envelope(ref))[0, 1]
    assert corr(kept) > corr(plain) + 0.3
