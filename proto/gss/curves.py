"""Frequency-mapped playhead control curves."""
from __future__ import annotations

from dataclasses import dataclass, replace
from typing import TYPE_CHECKING

import numpy as np

if TYPE_CHECKING:
    from .shape import ShapeProgram

CURVE_FMIN_HZ = 40.0
CURVE_FMAX_HZ = 16000.0


@dataclass(frozen=True)
class Curve:
    """A frequency-mapped control curve."""

    tilt: float = 0.0
    bend: float = 0.0
    points: tuple[tuple[float, float], ...] = ()


@dataclass(frozen=True)
class PlayheadCurves:
    """Curves controlling a playhead across frequency bands."""

    offset: Curve = Curve()
    speed: Curve = Curve()
    freeze: Curve = Curve()
    spray: Curve = Curve()
    volume: Curve = Curve()
    offset_range_s: float = 2.0


def _value_result(value: np.ndarray, scalar: bool) -> float | np.ndarray:
    """Return a Python float for a scalar array, or the array otherwise."""
    return float(value) if scalar else np.asarray(value)


def curve_value(c: Curve, x: float | np.ndarray) -> float | np.ndarray:
    """Evaluate a curve at clipped normalized frequency positions."""
    scalar = np.isscalar(x)
    position = np.clip(np.asarray(x, dtype=np.float64), 0.0, 1.0)
    if c.points:
        points = sorted(c.points, key=lambda point: point[0])
        xp = np.asarray([point[0] for point in points], dtype=np.float64)
        fp = np.asarray([point[1] for point in points], dtype=np.float64)
        value = np.asarray(np.interp(position, xp, fp), dtype=np.float64)
    else:
        tilt = float(np.clip(c.tilt, -1.0, 1.0))
        if tilt == 0.0:
            value = np.zeros_like(position)
        else:
            bend = float(np.clip(c.bend, -1.0, 1.0))
            u = position ** np.exp2(-2.0 * bend)
            value = tilt * (2.0 * u - 1.0)
    value = np.clip(value, -1.0, 1.0)
    return _value_result(value, scalar)


def offset_seconds(
    y: float | np.ndarray, range_s: float = 2.0
) -> float | np.ndarray:
    """Map a curve value to a time offset in seconds."""
    scalar = np.isscalar(y)
    value = np.asarray(y, dtype=np.float64) * range_s
    return _value_result(value, scalar)


def speed_multiplier(y: float | np.ndarray) -> float | np.ndarray:
    """Map a curve value to a playback-speed multiplier."""
    scalar = np.isscalar(y)
    value = np.exp2(2.0 * np.asarray(y, dtype=np.float64))
    return _value_result(value, scalar)


def is_frozen(y: float | np.ndarray) -> bool | np.ndarray:
    """Return whether each curve value freezes its playhead."""
    scalar = np.isscalar(y)
    value = np.asarray(y, dtype=np.float64) > 0.0
    return bool(value) if scalar else np.asarray(value, dtype=bool)


def spray_multiplier(y: float | np.ndarray) -> float | np.ndarray:
    """Map a curve value to a spray multiplier."""
    scalar = np.isscalar(y)
    value = np.exp2(2.0 * np.asarray(y, dtype=np.float64))
    return _value_result(value, scalar)


def gain_db(y: float | np.ndarray) -> float | np.ndarray:
    """Map a curve value to gain in decibels."""
    scalar = np.isscalar(y)
    value = 12.0 * np.asarray(y, dtype=np.float64)
    return _value_result(value, scalar)


def curve_is_flat(c: Curve) -> bool:
    """Return whether a curve is identically zero."""
    if not c.points:
        return c.tilt == 0.0
    return all(y == 0.0 for _, y in c.points)


def curves_are_flat(curves: PlayheadCurves | None) -> bool:
    """Return whether all supplied playhead curves are flat."""
    if curves is None:
        return True
    return all(
        curve_is_flat(curve)
        for curve in (
            curves.offset,
            curves.speed,
            curves.freeze,
            curves.spray,
            curves.volume,
        )
    )


def freq_to_x(freq_hz: float | np.ndarray) -> float | np.ndarray:
    """Map frequencies logarithmically to clipped curve positions."""
    scalar = np.isscalar(freq_hz)
    frequency = np.asarray(freq_hz, dtype=np.float64)
    value = np.zeros_like(frequency)
    positive = frequency > 0.0
    np.log(frequency, out=value, where=positive)
    value[positive] -= np.log(CURVE_FMIN_HZ)
    value[positive] /= np.log(CURVE_FMAX_HZ / CURVE_FMIN_HZ)
    np.clip(value, 0.0, 1.0, out=value)
    return _value_result(value, scalar)


def band_controls(
    curves: PlayheadCurves, x: float
) -> tuple[float, float, float, float]:
    """Return source offset, speed, spray, and gain controls for one band.

    Positive offset curve values are heard later, so their source-position
    offsets move the playhead earlier.
    """
    offset_s = 0.0 - float(
        offset_seconds(curve_value(curves.offset, x), curves.offset_range_s)
    )
    freeze = bool(is_frozen(curve_value(curves.freeze, x)))
    speed_mult = 0.0 if freeze else float(
        speed_multiplier(curve_value(curves.speed, x))
    )
    spray_mult = float(spray_multiplier(curve_value(curves.spray, x)))
    volume_db = float(gain_db(curve_value(curves.volume, x)))
    gain = float(10.0 ** (volume_db / 20.0))
    return offset_s, speed_mult, spray_mult, gain


def layer_program(
    prog: ShapeProgram,
    curves: PlayheadCurves | None,
    x: float,
) -> tuple[ShapeProgram, float]:
    """Apply band controls to a shape program and return its gain."""
    if curves_are_flat(curves):
        return prog, 1.0
    assert curves is not None
    offset_s, speed_mult, spray_mult, gain = band_controls(curves, x)
    # Source-position offsets are negative when a curve should be heard later.
    start_s = prog.start_s + offset_s
    speed = prog.speed * speed_mult
    spray_s = prog.spray_s * spray_mult
    if (
        start_s == prog.start_s
        and speed == prog.speed
        and spray_s == prog.spray_s
    ):
        return prog, gain
    return replace(
        prog,
        start_s=start_s,
        speed=speed,
        spray_s=spray_s,
    ), gain


def sample_positions(curves: PlayheadCurves, n: int = 129) -> np.ndarray:
    """Return sorted unique grid and breakpoint positions."""
    positions = [np.linspace(0.0, 1.0, n, dtype=np.float64)]
    for curve in (
        curves.offset,
        curves.speed,
        curves.freeze,
        curves.spray,
        curves.volume,
    ):
        if curve.points:
            positions.append(
                np.clip(
                    np.asarray([x for x, _ in curve.points], dtype=np.float64),
                    0.0,
                    1.0,
                )
            )
    return np.unique(np.concatenate(positions))
