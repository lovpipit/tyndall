"""Polyphonic MIDI rendering through the grain-shape engines."""
from __future__ import annotations

import math
from collections.abc import Sequence
from dataclasses import dataclass, replace
from hashlib import blake2b
from typing import NamedTuple

import numpy as np

from .curves import PlayheadCurves, curves_are_flat, layer_program, sample_positions
from .scale import Key, diatonic_shift_semitones, snap_midi
from .shape import ShapeProgram, _as_stereo, _sub_seed, shape_render
from .transient import split_three, split_transients
from .transpose import (
    midi_to_scale_steps,
    transpose_chromatic,
    transpose_diatonic,
    transpose_semitones,
)


@dataclass(frozen=True)
class Note:
    """A MIDI note event measured in seconds."""

    start_s: float
    dur_s: float
    midi: int
    velocity: int = 100


@dataclass(frozen=True)
class VoiceParams:
    """Envelope, velocity, and transposition settings for MIDI voices.

    `noise_follow` and `transient_follow` in [0, 1] say how far the unpitched parts move
    with a transposed note: 0 leaves them where they are, 1 moves them by the note's root
    shift. With both at 1 the layer is transposed as one piece, as before; otherwise it is
    split into transient, harmonic and noise parts and only the harmonic part follows the
    scale steps.
    """

    attack_s: float = 0.02
    release_s: float = 0.5
    velocity_depth: float = 0.5
    mode: str = 'diatonic'
    noise_follow: float = 1.0
    transient_follow: float = 1.0


class _CacheKey(NamedTuple):
    """Identity of one cached transposition; `lo`/`hi` are the crop window."""

    sr: int
    key: Key
    voice_mode: str
    follow: tuple[float, float]
    with_static: bool
    layer_index: int
    fingerprint: str
    amount: int
    lo: int
    hi: int


def _fingerprint(window: np.ndarray) -> str:
    """Return a content hash of every sample in a stereo window."""
    digest = blake2b(digest_size=16)
    digest.update(str(window.dtype).encode())
    digest.update(repr(window.shape).encode())
    contiguous = np.ascontiguousarray(window)
    digest.update(contiguous.view(np.uint8))
    return digest.hexdigest()


def _energy(x: np.ndarray) -> float:
    """Return signal energy accumulated in float64."""
    subscripts = 'i,i->' if x.ndim == 1 else 'ij,ij->'
    return float(np.einsum(subscripts, x, x, dtype=np.float64))


def _makeup_gain(reference: np.ndarray, transposed: np.ndarray) -> float:
    """Return bounded joint-RMS compensation for a transposed layer."""
    if reference.size == 0 or transposed.size == 0:
        return 1.0
    energy_in = _energy(reference)
    energy_out = _energy(transposed)
    if not energy_in > 0.0 or not energy_out > 0.0:
        return 1.0
    rms_in = math.sqrt(energy_in / reference.size)
    rms_out = math.sqrt(energy_out / transposed.size)
    ratio = rms_in / rms_out
    if not math.isfinite(ratio):
        return 1.0
    return min(max(ratio, 1.0), 10.0 ** (1.0 / 20.0))


def _transpose_whole(
    x: np.ndarray, sr: int, key: Key, voice: VoiceParams, amount: int
) -> np.ndarray:
    """Transpose a whole signal by scale steps (diatonic) or semitones (chromatic)."""
    if voice.mode == 'diatonic':
        return transpose_diatonic(x, sr, key, amount)
    return transpose_chromatic(x, sr, amount)


def _splits(voice: VoiceParams) -> bool:
    """True when the layer is split so that noise or transients move less than notes."""
    return voice.noise_follow < 1.0 or voice.transient_follow < 1.0


def _has_static(voice: VoiceParams) -> bool:
    """True when some part does not move at all and so sounds the same for every note."""
    return _splits(voice) and (voice.noise_follow <= 0.0 or voice.transient_follow <= 0.0)


# Transients are moved with a short window; the default 16384-point window smears them.
_TRANSIENT_FFT = 2048
_TRANSIENT_HOP = 512


def _root_shift(key: Key, voice: VoiceParams, root_midi: int, amount: int) -> int:
    """Semitones the root key moves for this note: what unpitched parts follow."""
    if voice.mode != 'diatonic':
        return amount
    root_pc = snap_midi(root_midi, key) % 12
    return diatonic_shift_semitones(root_pc, amount, key)


def _transpose_layer(
    x: np.ndarray,
    sr: int,
    key: Key,
    voice: VoiceParams,
    amount: int,
    with_static: bool = True,
    root_midi: int | None = None,
) -> np.ndarray:
    """Transpose a layer, letting noise and transients follow only partly if asked.

    Parts with a follow amount of 0 do not depend on the note; `with_static=False`
    leaves them out so simultaneous notes do not stack identical copies of them.
    Unpitched parts move by `follow` times the root key's shift (`root_midi`, defaulting
    to the tonic). One bounded makeup gain is applied against the unmoved parts.
    """
    if not _splits(voice):
        return _transpose_whole(x, sr, key, voice, amount)
    transient, harmonic, noise = split_three(x, sr)
    root = key.root_pc + 60 if root_midi is None else root_midi
    semitones = _root_shift(key, voice, root, amount)
    reference = harmonic.copy()
    out = harmonic
    if amount != 0:
        out = _transpose_whole(harmonic, sr, key, voice, amount)
    for part, follow, short in (
        (noise, voice.noise_follow, False),
        (transient, voice.transient_follow, True),
    ):
        if follow <= 0.0 and not with_static:
            continue
        reference += part
        if follow <= 0.0 or amount == 0:
            out += part
            continue
        # Unpitched parts have no note name, so they move by a share of the root shift.
        window = {'n_fft': _TRANSIENT_FFT, 'hop': _TRANSIENT_HOP} if short else {}
        out += transpose_semitones(part, sr, follow * semitones, **window)
    if amount != 0:
        gain = _makeup_gain(reference, out)
        if gain != 1.0:
            out *= gain
    return out


def _static_owners(notes: Sequence[Note], tol_s: float = 0.010) -> list[bool]:
    """Pick one note per group of simultaneous note-ons to play the note-independent parts.

    The longest note of the group wins (then the loudest, then the earliest listed).
    """
    owners = [False] * len(notes)
    order = sorted(range(len(notes)), key=lambda i: notes[i].start_s)
    group: list[int] = []
    for i in order + [-1]:
        if i >= 0 and group and notes[i].start_s - notes[group[0]].start_s <= tol_s:
            group.append(i)
            continue
        if group:
            best = max(group, key=lambda j: (notes[j].dur_s, notes[j].velocity, -j))
            owners[best] = True
        group = [i] if i >= 0 else []
    return owners


def render_midi(
    notes: Sequence[Note],
    layers: Sequence[np.ndarray],
    sr: int,
    key: Key,
    root_midi: int,
    s: float,
    prog: ShapeProgram,
    seed: int,
    out_len: int,
    voice: VoiceParams = VoiceParams(),
    curves: PlayheadCurves | None = None,
    layer_curves: PlayheadCurves | None = None,
    cache: dict | None = None,
    crop_span_s: float | None = None,
) -> np.ndarray:
    """Render overlapping MIDI notes as independently retriggered shape clouds.

    `cache` may be shared across calls. Entries are keyed on sample rate, key,
    voice mode, follow amounts, whether note-independent parts are included,
    layer index, a content hash of the cropped layer window, amount,
    and the crop window, so changing layers (even by a few samples inside the
    window), key, or sample rate cannot return stale data. The crop window is
    derived from max(needed, crop_span_s), where `needed` is the longest note +
    release of the current call, so two calls only get identical crop windows
    (and therefore share cached transpositions) when `crop_span_s` is >= the
    need of every call; a smaller `crop_span_s` has no effect for calls whose
    own need is larger. `onset_preroll` is always enabled for the rendered
    clouds, whatever `prog.onset_preroll` the caller passes (the caller's prog
    is not modified). With `prog.transient_protect` > 0 each transposed layer is
    split into transient and rest once (cached in `cache` too) and the transient
    part is rendered with the spray reduced by that share.
    """
    if voice.mode not in {'diatonic', 'chromatic'}:
        raise ValueError("voice.mode must be 'diatonic' or 'chromatic'")
    for name in ('noise_follow', 'transient_follow'):
        value = getattr(voice, name)
        if not 0.0 <= value <= 1.0:
            raise ValueError(f'voice.{name} must be in [0, 1]')
    if crop_span_s is not None:
        crop_span_s = float(crop_span_s)
        if not math.isfinite(crop_span_s) or crop_span_s < 0.0:
            raise ValueError('crop_span_s must be finite and non-negative')
    out = np.zeros((max(out_len, 0), 2), dtype=np.float64)
    if len(layers) > 0:
        lengths = {len(np.asarray(layer)) for layer in layers}
        if len(lengths) != 1:
            raise ValueError('all layers must have the same length')
    if len(notes) == 0 or len(layers) == 0 or out_len <= 0:
        return out

    stereo_layers = [_as_stereo(layer) for layer in layers]
    source_length = len(stereo_layers[0])

    needed = max(note.dur_s + voice.release_s for note in notes)
    span_s = needed if crop_span_s is None else max(needed, crop_span_s)
    programs = []
    flat_curves = curves_are_flat(curves)
    n_layers = len(stereo_layers)
    for index in range(n_layers):
        x_i = index / (n_layers - 1) if n_layers > 1 else 0.0
        layer_prog, _ = layer_program(prog, layer_curves, x_i)
        programs.append(layer_prog)
        if not flat_curves:
            assert curves is not None
            programs.extend(
                layer_program(layer_prog, curves, float(x))[0]
                for x in sample_positions(curves)
            )

    if any(program.spray_s < 0.0 for program in programs):
        lo, hi = 0, source_length
    else:
        starts = [program.start_s for program in programs]
        ends = [program.start_s + program.speed * span_s for program in programs]
        pad = max(abs(program.spray_s) for program in programs) + 2.0
        lo = max(0, math.floor((min(starts + ends) - pad) * sr))
        hi = min(source_length, math.ceil((max(starts + ends) + pad) * sr))
        if hi - lo < 4096 or hi - lo >= 0.9 * source_length:
            lo, hi = 0, source_length
    cropped_prog = replace(
        prog,
        start_s=prog.start_s - lo / sr,
        onset_preroll=True,
    )
    fingerprints = [_fingerprint(layer[lo:hi]) for layer in stereo_layers]
    transposition_cache = {} if cache is None else cache
    has_static = _has_static(voice)
    owners = _static_owners(notes) if has_static else [True] * len(notes)
    # Transient protection: split each transposed layer once here instead of per note
    # inside the shape engine; spray <= 0 leaves nothing to protect.
    protect = 0.0
    if cropped_prog.spray_s > 0.0 and cropped_prog.transient_protect > 0.0:
        protect = min(cropped_prog.transient_protect, 1.0)
    base_prog = replace(cropped_prog, transient_protect=0.0)
    steady_prog = replace(base_prog, spray_s=base_prog.spray_s * (1.0 - protect))

    for note_index, note in enumerate(notes):
        n_on = max(0, round(note.dur_s * sr))
        n_rel = round(voice.release_s * sr)
        total = n_on + n_rel
        if total <= 0:
            continue
        a = round(note.start_s * sr)
        if a >= out_len or a + total <= 0:
            continue

        if voice.mode == 'diatonic':
            amount = midi_to_scale_steps(note.midi, root_midi, key)
        else:
            amount = note.midi - root_midi
        with_static = owners[note_index]
        transposed_layers = []
        for layer_index, layer in enumerate(stereo_layers):
            cropped = layer[lo:hi]
            if amount == 0 and with_static:
                transposed_layers.append(cropped)
                continue
            cache_key = _CacheKey(
                sr,
                key,
                voice.mode,
                (voice.noise_follow, voice.transient_follow),
                with_static,
                layer_index,
                fingerprints[layer_index],
                amount,
                lo,
                hi,
            )
            if cache_key not in transposition_cache and _splits(voice):
                # Makeup is applied per moved part inside the split path.
                transposition_cache[cache_key] = _transpose_layer(
                    cropped, sr, key, voice, amount, with_static, root_midi
                )
            if cache_key not in transposition_cache:
                transposed = _transpose_whole(cropped, sr, key, voice, amount)
                gain = _makeup_gain(cropped, transposed)
                if gain != 1.0:
                    if np.may_share_memory(transposed, cropped):
                        # Avoid modifying the caller's layer through a shared view.
                        transposed = transposed * gain
                    else:
                        transposed *= gain
                transposition_cache[cache_key] = transposed
            transposed_layers.append(transposition_cache[cache_key])

        note_seed = int(
            np.random.SeedSequence([seed, note_index]).generate_state(1)[0]
        )
        if protect > 0.0:
            parts = []
            for layer_index, transposed in enumerate(transposed_layers):
                split_key = ('transient_split', layer_index, amount, with_static, lo, hi,
                             fingerprints[layer_index], voice.mode,
                             (voice.noise_follow, voice.transient_follow), sr, key)
                if split_key not in transposition_cache:
                    transposition_cache[split_key] = split_transients(transposed, sr)
                parts.append(transposition_cache[split_key])
            cloud = shape_render(
                [rest for _, rest in parts], sr, key, s, base_prog, note_seed, total,
                curves, layer_curves,
            )
            cloud += shape_render(
                [transient for transient, _ in parts], sr, key, s, steady_prog,
                _sub_seed(note_seed, 2), total, curves, layer_curves,
            )
        else:
            cloud = shape_render(
                transposed_layers,
                sr,
                key,
                s,
                cropped_prog,
                note_seed,
                total,
                curves,
                layer_curves,
            )
        indices = np.arange(total, dtype=np.float64)
        envelope = np.ones(total, dtype=np.float64)
        n_att = round(voice.attack_s * sr)
        if n_att != 0:
            envelope *= np.minimum(1.0, indices / n_att)
        if n_rel != 0 and n_on < total:
            release = np.maximum(0.0, 1.0 - (indices[n_on:] - n_on) / n_rel)
            envelope[n_on:] *= release
        velocity_gain = 1.0 - voice.velocity_depth * (
            1.0 - note.velocity / 127.0
        )
        cloud *= (envelope * velocity_gain)[:, None]

        out_start = max(0, a)
        out_stop = min(out_len, a + total)
        cloud_start = out_start - a
        cloud_stop = out_stop - a
        out[out_start:out_stop] += cloud[cloud_start:cloud_stop]
    return out
