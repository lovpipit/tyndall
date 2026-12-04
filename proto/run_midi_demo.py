"""Render MIDI-controlled diatonic and chromatic comparisons."""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parent))

from gss.measure import (  # noqa: E402
    check_melody_note,
    dominant_out_of_key_ratio,
    format_table,
    out_of_key_ratio,
    pitch_class_profile,
    stereo_stats,
)
from gss.midi import Note, VoiceParams, render_midi  # noqa: E402
from gss.nmf import nmf_layers_stereo  # noqa: E402
from gss.scale import parse_key  # noqa: E402
from gss.shape import ShapeProgram  # noqa: E402
from gss.transpose import midi_to_scale_steps  # noqa: E402
from run_shape_demo import (  # noqa: E402
    PEAK_LIMIT,
    TARGET_RMS,
    normalize_gains,
    write_wav,
)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    """Parse command-line arguments."""
    script_dir = Path(__file__).resolve().parent
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        '--input',
        default=str(script_dir / 'out_stereo' / '02_snapped_full.wav'),
        help='input audio file',
    )
    ap.add_argument('--key', default='A', help='tonic, e.g. A, C#, Bb')
    ap.add_argument('--mode', default='major')
    ap.add_argument('--root-midi', type=int, default=57)
    ap.add_argument(
        '--out',
        default=str(script_dir / 'out_stereo' / 'midi_demo'),
        help='output folder',
    )
    ap.add_argument('--seed', type=int, default=7)
    ap.add_argument('--layers', type=int, default=6, help='NMF layer count')
    ap.add_argument('--start', type=float, default=4.0, help='playhead start in seconds')
    args = ap.parse_args(argv)
    if args.layers < 1:
        ap.error('--layers must be at least 1')
    if args.start < 0.0:
        ap.error('--start must be non-negative')
    return args


def format_stereo_table(
    rows: list[tuple[str, float, float, float]],
) -> str:
    """Format stereo measurements as a Markdown table."""
    lines = [
        '| name | lr_corr | side_share | neg_window_share |',
        '|---|---:|---:|---:|',
    ]
    for name, lr_corr, side_share, negative in rows:
        lines.append(
            f'| {name} | {lr_corr:.3f} | {side_share:.3f} | '
            f'{negative:.3f} |'
        )
    return '\n'.join(lines)


def piece_length(notes: list[Note], voice: VoiceParams, sr: int) -> int:
    """Return the rendered sample count through the last release."""
    end_s = max(note.start_s + note.dur_s for note in notes)
    return round((end_s + voice.release_s) * sr)


def main(argv: list[str] | None = None) -> int:
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(errors='replace')
    args = parse_args(argv)
    key = parse_key(args.key, args.mode)
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    timings: list[tuple[str, float]] = []
    render_count = 0

    def step(name: str, started: float) -> None:
        timings.append((name, time.perf_counter() - started))
        print(f'[{timings[-1][1]:7.2f}s] {name}')

    print('=== MIDI diatonic transposition demo ===')
    started = time.perf_counter()
    data, sr = sf.read(args.input, dtype='float64', always_2d=True)
    if data.shape[1] == 1:
        print('  note: mono input duplicated to two channels')
        x = np.repeat(data, 2, axis=1)
        del data
    elif data.shape[1] > 2:
        print(f'  note: input has {data.shape[1]} channels; using the first two')
        x = np.ascontiguousarray(data[:, :2])
        del data
    else:
        x = data
    print(
        f'input: {args.input}  sr={sr}  {len(x) / sr:.2f}s  '
        f'key={args.key} {args.mode}  root_midi={args.root_midi}'
    )
    step('read', started)

    started = time.perf_counter()
    modern_layers, W, H = nmf_layers_stereo(x, sr, k=args.layers)
    del W, H
    classic_layers = [x]
    step('nmf', started)

    program = ShapeProgram(start_s=args.start, speed=1.0, spray_s=0.15)
    default_voice = VoiceParams()
    chromatic_voice = VoiceParams(mode='chromatic')
    melody_notes = [
        Note(float(index), 0.9, midi)
        for index, midi in enumerate((57, 61, 64, 66, 64, 61, 59, 57))
    ]
    melody_shapes = {
        'melody_modern_s05': 0.5,
        'melody_classic_s05': 0.5,
        'melody_classic_s00': 0.0,
    }
    chord_notes = [
        Note(2.0 * chord_index, 2.0, midi)
        for chord_index, chord in enumerate(
            ((57, 61, 64), (54, 57, 61), (50, 54, 57), (52, 56, 59))
        )
        for midi in chord
    ]
    common_release = max(default_voice.release_s, chromatic_voice.release_s)
    common_span = max(
        max(note.dur_s + common_release for note in notes)
        for notes in (melody_notes, chord_notes)
    )
    melody_len = piece_length(melody_notes, default_voice, sr)
    chords_len = piece_length(chord_notes, default_voice, sr)
    audio: dict[str, np.ndarray] = {}
    levels: dict[str, tuple[float, float]] = {}
    melody_raw: dict[str, np.ndarray] = {}

    def record(name: str, signal: np.ndarray, *, melody: bool = False) -> None:
        sig = np.asarray(signal, dtype=np.float64)
        if sig.ndim != 2 or sig.shape[1] != 2:
            raise ValueError(f'{name} must have shape (n, 2)')
        if sig.size:
            energy = float(np.einsum('ij,ij->', sig, sig, dtype=np.float64))
            rms = float(np.sqrt(energy / sig.size))
            peak = float(np.max(np.abs(sig)))
        else:
            rms = 0.0
            peak = 0.0
        levels[name] = (rms, peak)
        audio[name] = sig.astype(np.float32, copy=True)
        if melody:
            melody_raw[name] = sig.copy()

    def render_piece(
        name: str,
        notes: list[Note],
        layers: list[np.ndarray],
        shape: float,
        out_len: int,
        cache: dict,
        voice: VoiceParams = default_voice,
        *,
        melody: bool = False,
    ) -> None:
        nonlocal render_count
        started = time.perf_counter()
        rendered = render_midi(
            notes,
            layers,
            sr,
            key,
            args.root_midi,
            shape,
            program,
            args.seed,
            out_len,
            voice,
            cache=cache,
            crop_span_s=common_span,
        )
        render_count += 1
        record(name, rendered, melody=melody)
        del rendered
        step(name, started)

    modern_cache: dict = {}
    render_piece(
        'melody_modern_s05',
        melody_notes,
        modern_layers,
        melody_shapes['melody_modern_s05'],
        melody_len, modern_cache, melody=True,
    )
    render_piece(
        'chords_modern_s05', chord_notes, modern_layers, 0.5,
        chords_len, modern_cache,
    )
    del modern_cache, modern_layers

    classic_cache: dict = {}
    render_piece(
        'melody_classic_s05',
        melody_notes,
        classic_layers,
        melody_shapes['melody_classic_s05'],
        melody_len, classic_cache, melody=True,
    )
    render_piece(
        'melody_classic_s00',
        melody_notes,
        classic_layers,
        melody_shapes['melody_classic_s00'],
        melody_len, classic_cache, melody=True,
    )
    render_piece(
        'chords_classic_s05', chord_notes, classic_layers, 0.5,
        chords_len, classic_cache,
    )
    render_piece(
        'chords_classic_s10', chord_notes, classic_layers, 1.0,
        chords_len, classic_cache,
    )
    render_piece(
        'chords_classic_s05_chromatic',
        chord_notes,
        classic_layers,
        0.5,
        chords_len,
        classic_cache,
        chromatic_voice,
    )
    del classic_cache, classic_layers

    reference_name = f'S0_source_{args.start:g}-{args.start + 8.0:g}s'
    started = time.perf_counter()
    reference_start = round(args.start * sr)
    reference_stop = min(round((args.start + 8.0) * sr), len(x))
    reference = x[reference_start:reference_stop]
    record(reference_name, reference)
    del reference
    step('reference', started)

    row_order = [
        'melody_modern_s05',
        'melody_classic_s05',
        'melody_classic_s00',
        'chords_modern_s05',
        'chords_classic_s05',
        'chords_classic_s10',
        'chords_classic_s05_chromatic',
        reference_name,
    ]
    gains, common_target, limiting_name = normalize_gains(
        levels,
        target=TARGET_RMS,
        peak_limit=PEAK_LIMIT,
    )
    if limiting_name is not None:
        print(f'  note: {limiting_name}.wav limits the common level')
    print(f'  final common level: {20.0 * np.log10(common_target):.1f} dBFS RMS')

    started = time.perf_counter()
    for name in row_order:
        scaled = audio[name] * np.float32(gains[name])
        write_wav(out_dir / f'{name}.wav', scaled, sr)
        del scaled
    step('write', started)
    del gains, levels

    started = time.perf_counter()
    pitch_rows: list[tuple[str, float, float, float]] = []
    stereo_rows: list[tuple[str, float, float, float]] = []
    for name in row_order:
        profile, cents = pitch_class_profile(audio[name], sr)
        pitch_rows.append(
            (
                name,
                out_of_key_ratio(profile, key),
                dominant_out_of_key_ratio(audio[name], sr, key),
                cents,
            )
        )
        stats = stereo_stats(audio[name], sr)
        stereo_rows.append(
            (
                name,
                stats['lr_corr'],
                stats['side_share'],
                stats['neg_window_share'],
            )
        )
    pitch_table = format_table(pitch_rows)
    stereo_table = format_stereo_table(stereo_rows)

    melody_sections: list[str] = []
    for name, shape in melody_shapes.items():
        lines = [
            f'### {name}',
            '',
            '| index | midi | steps | corr | best_steps | match |',
            '|---:|---:|---:|---:|---:|---|',
        ]
        correlations = []
        matches = 0
        for index, note in enumerate(melody_notes):
            steps = midi_to_scale_steps(note.midi, args.root_midi, key)
            result = check_melody_note(
                x,
                melody_raw[name],
                sr,
                key,
                program,
                note,
                steps,
                shape,
            )
            corr = float(result['corr'])
            best_steps = result['best_steps']
            match = bool(result['match'])
            correlations.append(corr)
            matches += int(match)
            lines.append(
                f'| {index} | {note.midi} | {steps} | {corr:.3f} | '
                f'{best_steps if best_steps is not None else "-"} | '
                f'{"yes" if match else "no"} |'
            )
        lines.extend(
            [
                '',
                f'- mean_corr: {np.mean(correlations):.3f}',
                f'- matches: {matches}/{len(melody_notes)}',
            ]
        )
        melody_sections.append('\n'.join(lines))
    melody_text = '\n\n'.join(melody_sections)
    step('metrics', started)
    del audio, melody_raw, x

    total = sum(duration for _, duration in timings)
    timing_text = '\n'.join(
        f'- {name}: {duration:.2f} s' for name, duration in timings
    )
    timing_text += f'\n- total: {total:.2f} s'
    timing_text += f'\n- render_midi calls: {render_count}'
    report = (
        '# MIDI demo metrics\n\n'
        f'- Key: `{args.key} {args.mode}`\n'
        f'- Root MIDI: `{args.root_midi}`\n'
        f'- Seed: `{args.seed}`\n'
        f'- Input: `{args.input}`\n'
        '- All files share one RMS level.\n\n'
        f'## Pitch\n\n{pitch_table}\n\n'
        f'## Stereo\n\n{stereo_table}\n\n'
        '## Melody transposition check\n\n'
        'Source chroma over the read span of the second half of each note (one '
        'grain length before the half, plus spray), mapped through the diatonic '
        'LUT, vs heard chroma on the second half of the note.\n\n'
        f'{melody_text}\n\n'
        f'## Timings\n\n{timing_text}\n'
    )
    (out_dir / 'metrics.md').write_text(report, encoding='utf-8')

    print('\nPitch')
    print(pitch_table)
    print('\nStereo')
    print(stereo_table)
    print('\nMelody transposition check')
    print(melody_text)
    print('\ntimings:')
    for name, duration in timings:
        print(f'  {name:<32s} {duration:7.2f}s')
    print(f'  {"total":<32s} {total:7.2f}s')
    print(f'  {"render_midi calls":<32s} {render_count:7d}')
    print(f'output: {out_dir}')
    print(f'wrote {len(row_order) + 1} files ({len(row_order)} WAV, 1 metrics)')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
