"""Write reference tables from the Python prototype for the C++ Scale tests.

Run from anywhere:  python plugin/tests/golden/make_golden.py
Outputs (next to this script): scale_snap.txt, scale_steps.txt, scale_shift.txt.
"""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / 'proto'))
from gss.scale import MODES, Key, diatonic_shift_semitones, snap_midi  # noqa: E402
from gss.transpose import midi_to_scale_steps  # noqa: E402

# Same order as gss::Mode in plugin/src/core/Scale.h.
MODE_ORDER = ['major', 'minor', 'dorian', 'phrygian', 'lydian', 'mixolydian']
assert set(MODE_ORDER) <= set(MODES)


def keys():
    for root in range(12):
        for index, mode in enumerate(MODE_ORDER):
            yield root, index, Key(root, mode)


with open(HERE / 'scale_snap.txt', 'w', encoding='ascii') as f:
    for root, mode, key in keys():
        for tie in (20.0, 0.0, 50.0):
            for i in range(220):
                midi = round(-30.0 + 0.73 * i, 4)
                f.write(f'{root} {mode} {tie} {midi} {snap_midi(midi, key, tie)}\n')

with open(HERE / 'scale_steps.txt', 'w', encoding='ascii') as f:
    for root, mode, key in keys():
        for root_midi in (48 + root, 57 + root):
            for i in range(141):
                note = 30.0 + 0.5 * i
                f.write(f'{root} {mode} {root_midi} {note} {midi_to_scale_steps(note, root_midi, key)}\n')

with open(HERE / 'scale_shift.txt', 'w', encoding='ascii') as f:
    for root, mode, key in keys():
        for pc in key.pcs:
            for steps in range(-14, 15):
                f.write(f'{root} {mode} {pc} {steps} {diatonic_shift_semitones(pc, steps, key)}\n')
print('written to', HERE)
