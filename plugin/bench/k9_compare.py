"""K9 listening comparison: the same melody from the Python prototype and the C++ instrument.

Usage (from anywhere):
    python plugin/bench/k9_compare.py <sample.wav> [output folder]

Renders the C++ side with build/gss_render_compare_artefacts/Release/gss_render_compare.exe
(mono instrument, default asset: transients apart, real NMF, snapping applied as it plays),
then the prototype: the sample snapped to A major (snap.snap_to_key_stereo), split into six
NMF layers (nmf_layers_stereo), the notes rendered with render_midi. Same notes, shapes 0 /
0.5 / 1, spray 0.15 s, transient protection 100 %, noise and transients not following the
keys, attack 20 ms, release 0.5 s, velocity 127. Each pair is matched in loudness (RMS -20
dBFS) and written as K9_形状<s>_A_Python原型.wav / K9_形状<s>_B_C++插件.wav; their own levels are reported.
"""
import subprocess
import sys
from pathlib import Path

import numpy as np
import soundfile as sf

HERE = Path(__file__).resolve().parent
PLUGIN = HERE.parent
sys.path.insert(0, str(PLUGIN.parent / 'proto'))
from gss.midi import Note, VoiceParams, render_midi  # noqa: E402
from gss.nmf import nmf_layers_stereo  # noqa: E402
from gss.scale import parse_key  # noqa: E402
from gss.shape import ShapeProgram  # noqa: E402
from gss.snap import snap_to_key_stereo, snapped_signal_stereo  # noqa: E402

# Keep in step with RenderCompare.cpp.
MELODY = [(0.0, 0.45, 57), (0.5, 0.45, 61), (1.0, 0.45, 64), (1.5, 0.45, 69),
          (2.0, 0.9, 64), (3.0, 0.45, 62), (3.5, 0.45, 59), (4.0, 1.4, 57)]
START_S, TAIL_S, ROOT_MIDI = 4.0, 0.8, 57
SHAPES = (0.0, 0.5, 1.0)
TARGET_DBFS = -20.0


def rms_db(x: np.ndarray) -> float:
    return 10.0 * np.log10(np.mean(x * x) + 1e-30)


def main() -> None:
    if len(sys.argv) < 2:
        raise SystemExit('usage: python plugin/bench/k9_compare.py <sample.wav> [output folder]')
    sample = Path(sys.argv[1])
    out_dir = Path(sys.argv[2]) if len(sys.argv) > 2 else HERE / 'results' / 'K9_listen'
    out_dir.mkdir(parents=True, exist_ok=True)
    work = out_dir / 'raw'
    work.mkdir(exist_ok=True)

    exe = PLUGIN / 'build' / 'gss_render_compare_artefacts' / 'Release' / 'gss_render_compare.exe'
    result = subprocess.run([str(exe), str(sample), str(work)], capture_output=True, text=True, errors='replace')
    print(result.stdout.strip())
    if result.returncode != 0:
        raise SystemExit(result.stderr)

    x, sr = sf.read(str(sample), dtype='float64', always_2d=True)
    if x.shape[1] == 1:
        x = np.repeat(x, 2, axis=1)
    x = x[:, :2]
    key = parse_key('A', 'major')
    snapped = snapped_signal_stereo(snap_to_key_stereo(x, sr, key))
    layers, _, _ = nmf_layers_stereo(snapped, sr, k=6)
    prog = ShapeProgram(start_s=START_S, speed=1.0, spray_s=0.15, overlap=2.0, transient_protect=1.0)
    voice = VoiceParams(attack_s=0.02, release_s=0.5, velocity_depth=0.5, mode='diatonic',
                        noise_follow=0.0, transient_follow=0.0)
    notes = [Note(at, length, midi, 127) for at, length, midi in MELODY]
    last = MELODY[-1]
    out_len = int((last[0] + last[1] + TAIL_S) * sr)
    cache: dict = {}
    for shape in SHAPES:
        py = render_midi(notes, layers, sr, key, ROOT_MIDI, shape, prog, 7, out_len, voice, cache=cache)
        cpp, cpp_sr = sf.read(str(work / f'cpp_shape{shape:.1f}.wav'), dtype='float64', always_2d=True)
        assert cpp_sr == sr
        n = min(len(py), len(cpp))
        py, cpp = py[:n], cpp[:n]
        source = x[int(START_S * sr):int(START_S * sr) + n]
        if len(source) < n:
            raise SystemExit('the sample is too short for the melody from START_S')
        print(f'shape {shape:.1f}: Python {rms_db(py) - rms_db(source):+.1f} dB, C++ {rms_db(cpp) - rms_db(source):+.1f} dB'
              f' against the sample over the same span; C++ - Python {rms_db(cpp) - rms_db(py):+.1f} dB')
        pair = [(py, 'A_Python原型'), (cpp, 'B_C++插件')]
        gains = [10.0 ** ((TARGET_DBFS - rms_db(y)) / 20.0) for y, _ in pair]
        peak = max(np.max(np.abs(y)) * g for (y, _), g in zip(pair, gains))
        common = min(1.0, 0.89 / peak)  # keep both under -1 dBFS, by the same amount
        for (y, name), g in zip(pair, gains):
            sf.write(str(out_dir / f'K9_形状{shape:g}_{name}.wav'), y * g * common, sr, subtype='PCM_24')


if __name__ == '__main__':
    main()
