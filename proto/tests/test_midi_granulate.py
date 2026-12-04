"""Onset pre-roll tests for the granular engine."""
from __future__ import annotations

from dataclasses import replace

import numpy as np
import pytest

import gss.granular as granular_module
from gss.granular import GrainParams, _onsets, granulate
from midi_helpers import SR


class FixedRng:
    def uniform(self, low: float, high: float) -> float:
        return high


def test_onsets_preroll_contract() -> None:
    default = _onsets(2000, SR, 60.0, np.random.default_rng(5))
    explicit = _onsets(
        2000,
        SR,
        60.0,
        np.random.default_rng(5),
        preroll_ms=0.0,
    )
    assert np.array_equal(default, explicit)

    negative_first = 0
    for seed in range(20):
        onsets = _onsets(
            round(0.2 * SR),
            SR,
            60.0,
            np.random.default_rng(seed),
            preroll_ms=100.0,
        )
        assert np.all(np.diff(onsets) >= 0)
        assert np.all(onsets < round(0.2 * SR))
        negative_first += int(len(onsets) > 0 and onsets[0] < 0)
    assert negative_first >= 18


def test_granulate_preroll_starts_immediately() -> None:
    source = np.column_stack(
        [
            0.5 + 0.1 * np.random.default_rng(1).standard_normal(SR),
            0.5 + 0.1 * np.random.default_rng(2).standard_normal(SR),
        ]
    )
    base = GrainParams(
        grain_ms=30.0,
        grain_jitter=0.0,
        density=60.0,
        scan_start=0.2,
        scan_end=0.2,
        pos_jitter_s=0.0,
        octave_prob=0.0,
        pan_spread=0.0,
    )
    early = slice(0, round(0.002 * SR))
    with_preroll = 0
    without_preroll = 0
    for seed in range(20):
        rolled = granulate(
            source,
            SR,
            round(0.1 * SR),
            lambda rng: [0],
            replace(base, preroll_ms=100.0),
            np.random.default_rng(seed),
        )
        plain = granulate(
            source,
            SR,
            round(0.1 * SR),
            lambda rng: [0],
            base,
            np.random.default_rng(seed),
        )
        with_preroll += int(np.any(rolled[early] != 0.0))
        without_preroll += int(np.any(plain[early] != 0.0))
    assert with_preroll >= 14
    assert without_preroll <= 6


def test_granulate_negative_onset_mono_tail(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(
        granular_module,
        '_onsets',
        lambda *args, **kwargs: np.array([-100], dtype=np.int64),
    )
    source = np.full(SR, 0.5)
    params = GrainParams(
        grain_ms=1000.0 * 300 / SR,
        grain_jitter=0.0,
        density=1.0,
        scan_start=0.3,
        scan_end=0.3,
        pos_jitter_s=0.0,
        octave_prob=0.0,
        pan_spread=0.0,
        gain=1.0,
    )
    out = granulate(source, SR, 400, lambda rng: [0], params, FixedRng())
    window = np.hanning(300)
    expected = 0.5 * window[100:300] * np.cos(np.pi / 4.0)
    wrong_head = 0.5 * window[:200] * np.cos(np.pi / 4.0)
    assert np.max(np.abs(expected - wrong_head)) > 1e-3
    np.testing.assert_allclose(out[:200, 0], expected, rtol=1e-12, atol=1e-15)
    np.testing.assert_allclose(out[:200, 1], expected, rtol=1e-12, atol=1e-15)
    assert np.all(out[200:] == 0.0)


def test_granulate_negative_onset_stereo_tails(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(
        granular_module,
        '_onsets',
        lambda *args, **kwargs: np.array([-100], dtype=np.int64),
    )
    source = np.column_stack([np.full(SR, 0.5), np.full(SR, -0.25)])
    params = GrainParams(
        grain_ms=1000.0 * 300 / SR,
        grain_jitter=0.0,
        density=1.0,
        scan_start=0.3,
        scan_end=0.3,
        pos_jitter_s=0.0,
        octave_prob=0.0,
        pan_spread=0.6,
        gain=1.0,
    )
    out = granulate(source, SR, 400, lambda rng: [0], params, FixedRng())
    window = np.hanning(300)
    window_tail = window[100:300]
    angle = (0.6 + 1.0) * np.pi / 4.0
    left_gain = np.cos(angle) * np.sqrt(2.0)
    right_gain = np.sin(angle) * np.sqrt(2.0)
    expected_left = 0.5 * window_tail * left_gain
    expected_right = -0.25 * window_tail * right_gain
    wrong_left = 0.5 * window[:200] * left_gain
    wrong_right = -0.25 * window[:200] * right_gain
    assert np.max(np.abs(expected_left - wrong_left)) > 1e-3
    assert np.max(np.abs(expected_right - wrong_right)) > 1e-3
    np.testing.assert_allclose(
        out[:200, 0], expected_left, rtol=1e-12, atol=1e-15
    )
    np.testing.assert_allclose(
        out[:200, 1], expected_right, rtol=1e-12, atol=1e-15
    )
    assert np.all(out[200:] == 0.0)


@pytest.mark.parametrize('channels', (1, 2))
def test_granulate_negative_onset_matches_shifted_zero_onset(
    monkeypatch: pytest.MonkeyPatch,
    channels: int,
) -> None:
    source_rng = np.random.default_rng(7)
    source = source_rng.standard_normal(
        SR if channels == 1 else (SR, channels)
    )
    params = GrainParams(
        grain_ms=1000.0 * 300 / SR,
        grain_jitter=0.0,
        density=1.0,
        scan_start=0.3,
        scan_end=0.3,
        pos_jitter_s=0.0,
        octave_prob=0.0,
        pan_spread=0.8,
        gain=1.0,
    )
    monkeypatch.setattr(
        granular_module,
        '_onsets',
        lambda *args, **kwargs: np.array([0], dtype=np.int64),
    )
    full_render = granulate(
        source,
        SR,
        400,
        lambda rng: [0],
        params,
        np.random.default_rng(3),
    )
    monkeypatch.setattr(
        granular_module,
        '_onsets',
        lambda *args, **kwargs: np.array([-100], dtype=np.int64),
    )
    tail_render = granulate(
        source,
        SR,
        400,
        lambda rng: [0],
        params,
        np.random.default_rng(3),
    )
    assert np.array_equal(tail_render[:200], full_render[100:300])
    assert np.all(tail_render[200:] == 0.0)
    assert np.all(np.any(full_render != 0.0, axis=0))


def test_granulate_negative_onset_extrapolates_scan(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(
        granular_module,
        '_onsets',
        lambda *args, **kwargs: np.array([-100], dtype=np.int64),
    )
    source = np.arange(SR) / SR
    params = GrainParams(
        grain_ms=1000.0 * 300 / SR,
        grain_jitter=0.0,
        density=1.0,
        scan_start=0.2,
        scan_end=0.8,
        pos_jitter_s=0.0,
        octave_prob=0.0,
        pan_spread=0.0,
        gain=1.0,
    )
    out = granulate(source, SR, 1000, lambda rng: [0], params, FixedRng())
    window_tail = np.hanning(300)[100:300]
    channel_gain = np.cos(np.pi / 4.0)
    positions = 0.14 * SR + 100 + np.arange(200)
    expected = window_tail * (positions / SR) * channel_gain
    clamped_positions = 0.2 * SR + 100 + np.arange(200)
    clamped_expected = window_tail * (clamped_positions / SR) * channel_gain
    assert np.max(np.abs(expected - clamped_expected)) > 1e-3
    np.testing.assert_allclose(out[:200, 0], expected, rtol=1e-9, atol=1e-12)
    np.testing.assert_allclose(out[:200, 1], expected, rtol=1e-9, atol=1e-12)
    assert np.all(out[200:] == 0.0)
