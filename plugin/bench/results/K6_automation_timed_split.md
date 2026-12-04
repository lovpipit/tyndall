# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `split`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 12 Nov 2026 1:44:28am
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 3.2 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- `the others` of the phase `all` (764 parameters: a change of one alone did not start the note again), in four sets, 8 Hz steps, every parameter at its own instants, shape 0.5, 12 s each. `the grains' reach` (8): speed, speedSync, speedBars, spray, grainLength, lengthJitter, randomAmount, snap. `the modulators` (84): the LFOs, envelopes, macros and the modulation table. `effects, glitches, density` (439): the layers' and the whole's effects and glitches, their masters, the density. `the rest` (233): everything else (mix, gains, filter, envelope, curves, places, motion, the objects).

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 41.35 | 120.6 | 252.1 | 135 | 8.1 | 0.01 | 0.0 | 0 | 3 | 3.3 | -24.3 | 0 | 0 | 2 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 78.26 | 420.0 | 1263.9 | 525 | 305.3 | 0.80 | 6.4 | 0 | 1 | - | -20.2 | 2.8 | 73 | 1 | 7476 |
| the grains' reach | 8 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 57.05 | 355.7 | 1027.5 | 313 | 60.3 | 0.05 | 3.2 | 0 | 1 | - | -25.5 | 0 | 38 | 1 | 3818 |
| the modulators | 84 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 67.03 | 263.3 | 552.9 | 445 | 168.3 | 0.19 | 5.3 | 0 | 0 | - | -18.5 | 0 | 56 | 0 | 956 |
| effects, glitches, density | 439 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 28.91 | 113.7 | 143.1 | 90 | 2.3 | 0.40 | 0.0 | 0 | 0 | - | -24.4 | 0 | 0 | 0 | 0 |
| the rest | 233 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 27.27 | 88.3 | 118.2 | 4 | 1.0 | 0.23 | 0.0 | 0 | 0 | - | -29.5 | 12.9778 | 0 | 0 | 0 |
| the others, less the grains' reach | 756 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 55.50 | 273.8 | 659.0 | 283 | 191.0 | 0.61 | 5.5 | 0 | 1 | - | -20.4 | 10.2667 | 53 | 1 | 384 |
| the others, less the modulators | 680 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 57.47 | 342.0 | 947.8 | 292 | 54.3 | 0.52 | 3.9 | 0 | 0 | - | -28.7 | 8.8 | 47 | 0 | 3528 |
| the others, less effects, glitches, density | 325 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 62.22 | 393.9 | 1253.0 | 298 | 80.2 | 0.31 | 5.8 | 0 | 0 | - | -22.9 | 9.33333 | 63 | 0 | 4840 |

## Where the audio thread's time went

The engine's own counters (Instrument::Stats; clock reads only, the sound is the same), read after every block. In % of a block's length; the shares do not overlap and add up to the mean (what a share has left after the ones counted within it is clamped at 0).

- `setting`: this program handing the block's parameter values to the processor. `outside the engine`: processBlock less the engine's render (reading the parameters, the modulators, the output stage; an instrument being replaced).
- `restarts' voices`: setting up the new voice of a note started again (its fills too, when no helper could take them: `fills here`). `changes`: taking a continuous change over into the sounding voice (the wait for the helpers' frames that its first touch of the streams takes is within it).
- `frames at once`: time-domain frames the grains needed in this very block and that were not there (a reading range that grew faster than the frames ahead): rendered on the audio thread before the grains. `frames ahead here`: the next block's frames, when no helper took them. `waits`: for the helpers' frames (time-domain and tiles). `new fills`: a new voice's first frames waited for, and helped with.
- `grains`: the grains themselves. `voices' rest`: the voices less all of that (the frequency-domain part, envelopes, effects per voice). `help`: helping with fills in the time to spare at a call's end. `engine's rest`: the room, planning the tiles' frames, the rest of following the controls.
- `of the voices: fading ones`: the voices a restart left fading out (within the shares before it, not one of them).

### Every block

| scenario | blocks | mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | waits | new fills | grains | voices' rest | help | engine's rest | of the voices: fading ones | changes / block | frames at once / s | frames ahead here / s | fills here |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 2250 | 41.4 | 0.0 | 1.1 | 0.0 | 0.0 | 0.0 | 7.6 | 0.1 | 0.0 | 20.4 | 1.5 | 0.0 | 10.7 | 0.0 | 0.00 | 0 | 173.583 | 0 |
| the others | 2250 | 78.3 | 0.8 | 1.0 | 0.7 | 1.9 | 13.4 | 6.6 | 0.0 | 1.3 | 26.6 | 5.5 | 0.0 | 20.6 | 18.2 | 0.92 | 608.75 | 175.5 | 0 |
| the grains' reach | 2250 | 57.1 | 0.0 | 0.8 | 0.3 | 0.3 | 7.9 | 5.4 | 0.0 | 0.4 | 24.5 | 1.8 | 0.0 | 15.6 | 12.2 | 0.24 | 367.917 | 162 | 0 |
| the modulators | 2250 | 67.0 | 0.2 | 0.9 | 0.5 | 1.2 | 4.6 | 10.1 | 0.0 | 0.6 | 27.5 | 4.5 | 0.0 | 17.0 | 19.0 | 0.72 | 195.5 | 278.833 | 0 |
| effects, glitches, density | 2250 | 28.9 | 0.4 | 0.7 | 0.0 | 1.1 | 0.0 | 5.5 | 0.0 | 0.0 | 8.8 | 0.9 | 0.0 | 11.5 | 0.0 | 1.00 | 0.25 | 187.167 | 0 |
| the rest | 2250 | 27.3 | 0.2 | 0.5 | 0.0 | 1.1 | 0.1 | 2.1 | 0.0 | 0.0 | 13.9 | 1.2 | 0.0 | 8.2 | 0.0 | 0.99 | 3 | 82.5833 | 0 |
| the others, less the grains' reach | 2250 | 55.5 | 0.6 | 0.7 | 0.5 | 1.5 | 5.2 | 6.5 | 0.0 | 0.5 | 15.9 | 4.3 | 0.0 | 19.8 | 11.9 | 0.97 | 224.417 | 192.917 | 0 |
| the others, less the modulators | 2250 | 57.5 | 0.5 | 0.6 | 0.2 | 1.3 | 9.1 | 3.5 | 0.0 | 0.6 | 21.5 | 1.8 | 0.0 | 18.4 | 9.2 | 0.96 | 473.25 | 130.75 | 0 |
| the others, less effects, glitches, density | 2250 | 62.2 | 0.3 | 0.6 | 0.4 | 1.5 | 11.6 | 3.5 | 0.0 | 1.0 | 19.9 | 4.0 | 0.0 | 19.3 | 13.8 | 0.94 | 601.833 | 144.917 | 0 |

### The blocks that took longer than they last

| scenario | blocks over | their mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | waits | new fills | grains | voices' rest | help | engine's rest | of the voices: fading ones | restarts in them | frames at once, each | most in one block | longest on them ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 135 | 112.4 | 0.0 | 1.3 | 0.0 | 0.0 | 0.0 | 9.6 | 0.0 | 0.0 | 22.5 | 1.7 | 0.0 | 77.4 | 0.0 | 0 | 0.0 | 0 | 0.0 |
| the others | 525 | 177.7 | 0.8 | 1.1 | 1.7 | 2.4 | 55.6 | 13.1 | 0.0 | 0.3 | 47.0 | 7.5 | 0.0 | 48.2 | 27.5 | 2 | 13.6 | 383 | 62.1 |
| the grains' reach | 313 | 168.7 | 0.1 | 0.9 | 1.2 | 0.6 | 54.2 | 12.7 | 0.0 | 0.3 | 35.4 | 2.3 | 0.0 | 61.0 | 22.0 | 5 | 13.5 | 217 | 49.6 |
| the modulators | 445 | 152.0 | 0.2 | 1.1 | 1.6 | 1.6 | 21.6 | 19.6 | 0.0 | 0.2 | 44.6 | 6.1 | 0.0 | 55.4 | 32.8 | 2 | 4.8 | 132 | 25.2 |
| effects, glitches, density | 90 | 109.0 | 0.5 | 0.9 | 0.0 | 1.3 | 0.0 | 6.9 | 0.0 | 0.0 | 12.0 | 1.1 | 0.0 | 86.4 | 0.0 | 0 | 0.0 | 1 | 0.3 |
| the rest | 4 | 106.2 | 0.3 | 0.8 | 0.0 | 1.4 | 1.6 | 5.6 | 0.0 | 0.0 | 17.5 | 1.4 | 0.0 | 77.5 | 0.0 | 0 | 0.2 | 17 | 3.3 |
| the others, less the grains' reach | 283 | 156.0 | 0.8 | 1.1 | 1.6 | 2.1 | 35.9 | 16.7 | 0.0 | 0.2 | 35.7 | 6.4 | 0.0 | 55.5 | 22.9 | 2 | 8.1 | 206 | 32.3 |
| the others, less the modulators | 292 | 169.5 | 0.6 | 0.7 | 0.6 | 1.5 | 65.5 | 8.8 | 0.0 | 0.3 | 32.6 | 2.5 | 0.0 | 56.4 | 14.3 | 3 | 18.3 | 240 | 41.6 |
| the others, less effects, glitches, density | 298 | 183.5 | 0.3 | 0.7 | 1.0 | 1.8 | 83.1 | 8.1 | 0.0 | 0.4 | 29.2 | 4.6 | 0.0 | 54.4 | 19.9 | 1 | 23.0 | 359 | 64.0 |

### The blocks over, by their largest share

| scenario | blocks over | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | waits | new fills | grains | voices' rest | help | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 135 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 135 |
| the others | 525 | 0 | 0 | 0 | 0 | 112 | 12 | 0 | 0 | 141 | 0 | 0 | 260 |
| the grains' reach | 313 | 0 | 0 | 0 | 0 | 68 | 2 | 0 | 0 | 29 | 0 | 0 | 214 |
| the modulators | 445 | 0 | 0 | 0 | 0 | 59 | 25 | 0 | 0 | 91 | 0 | 0 | 270 |
| effects, glitches, density | 90 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 90 |
| the rest | 4 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 4 |
| the others, less the grains' reach | 283 | 0 | 0 | 0 | 0 | 49 | 9 | 0 | 0 | 66 | 0 | 0 | 159 |
| the others, less the modulators | 292 | 0 | 0 | 0 | 0 | 74 | 3 | 0 | 0 | 31 | 0 | 0 | 184 |
| the others, less effects, glitches, density | 298 | 0 | 0 | 0 | 0 | 96 | 0 | 0 | 0 | 23 | 0 | 0 | 179 |
