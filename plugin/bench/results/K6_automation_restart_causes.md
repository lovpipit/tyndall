# K6 automation: why the held note starts again (2026-11-12)

Counts from one traced run of the split measurement (ARCHITECTURE 13.14). The trace was temporary
and is not in the sources; a traced run is not a valid timing measurement, so only the causes are
kept here.

- Command: `gss_plugin_tests.exe --automation "Amaj granular.wav" <prefix> split 256 without=prism,crush,density from=bench/results/K6_automation_play`
- One held note per scenario, 12 s, 8 Hz steps, every parameter at its own instants, shape 0.5, Modern, no B track.
- `blocks wanting`: of the blocks from the note's start to its last restart, those in which a restart was asked for (granted or refused).
- A restart can carry several causes, so a row's causes add up to more than its restarts.
- Machine busy with another project's tests throughout (the counts do not depend on timing).

| scenario | parameters | restarts | blocks wanting | snap at a slow playhead | shape | start position | a layer's offset | single stream, a layer's gain | attacks' groups |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | | | | | | | |
| the others | 764 | 77 | 71 % | 52 | 38 | 2 | 17 | 3 | 0 |
| the grains' reach | 8 | 38 | 14 % | 38 | 0 | 0 | 0 | 0 | 0 |
| the modulators | 84 | 64 | 56 % | 5 | 43 | 16 | 25 | 1 | 0 |
| effects, glitches, density | 439 | 0 | | | | | | | |
| the rest | 233 | 0 | | | | | | | |
| the others, less the grains' reach | | 68 | 55 % | 8 | 41 | 16 | 18 | 2 | 0 |
| the others, less the modulators | | 47 | 21 % | 47 | 0 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | | 71 | 74 % | 43 | 43 | 11 | 15 | 3 | 1 |

Never seen: a new clip, random steps, the clips, a prism chord (prism was left out), Classic's
flip or offsets, a layer's speed or spray apart from its group's, B wanted or B's single stream.

## Spacing

| scenario | gaps 170-195 ms | under 60 ms | 60-170 ms | over 195 ms | granted at once | blocks waited (median / most) |
|---|---:|---:|---:|---:|---:|---:|
| the others | 58 | 14 | 1 | 3 | 6 | 26 / 34 |
| the grains' reach | 21 | 0 | 0 | 16 | 20 | 1 / 33 |
| the modulators | 42 | 12 | 0 | 9 | 5 | 25 / 34 |
| less the grains' reach | 48 | 8 | 0 | 11 | 11 | 22 / 34 |
| less the modulators | 28 | 0 | 0 | 18 | 20 | 11 / 33 |
| less effects, glitches, density | 61 | 4 | 2 | 3 | 7 | 31 / 34 |

The shortest spacing is `max (40 ms, the old voice's fade-out + 10 ms)`: 181 ms with tiles (34
blocks of 256), 43 ms once the shape is under about 0.4 (time-domain grains alone): every gap
under 60 ms follows a restart into such a shape.

## Snap at a slow playhead

The rule (`Instrument::applyLive`): a new snap strength while `speed x the layer's speed scale x 2 s`
is less than the grains' reach (twice the spray + the longest grain + two hops).

| scenario | times | speed then (least / median / most) | still (speed under 0.01) | speed needed (least / median / most) |
|---|---:|---|---:|---|
| the others | 52 | 0.000 / 0.141 / 0.498 | 23 | 0.12 / 0.42 / 0.78 |
| the grains' reach | 38 | 0.008 / 0.233 / 0.438 | 2 | 0.34 / 0.40 / 0.78 |
| the modulators | 5 | 0.000 / 0.264 / 0.351 | 2 | 0.34 / 0.49 / 0.58 |
| less the grains' reach | 8 | 0.000 / 0.000 / 0.541 | 5 | 0.21 / 0.48 / 0.54 |
| less the modulators | 47 | 0.000 / 0.027 / 0.658 | 22 | 0.09 / 0.37 / 0.79 |
| less effects, glitches, density | 43 | 0.000 / 0.001 / 0.628 | 22 | 0.34 / 0.43 / 0.78 |

With the default grain length the reach is 0.685 s without spray: under 0.34 of the sample's own
speed every move of Snap starts the note again.

## Where shape, start position and the layers' offsets came from

Their own controls are not among `the others` (each alone starts the note again). They are
destinations of the modulation matrix (`shape`, `position`, `layerRandomOffset`; 16 slots, their
sources, destinations and amounts given random values, 4 LFOs running), so the values
`settingsFor` hands over move. Seen: shape 0.50 > 0.60 > 0.50 > 0.38 > 0.98 ...; start 0 > 17.1 >
26.9 > 5.1 s; `layerRandom.offsetSec` 0 > 0.126 > 0 > 0.405.
