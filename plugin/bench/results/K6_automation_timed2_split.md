# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `split`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 12 Nov 2026 2:05:58am
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 2.1 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- `the others` of the phase `all` (764 parameters: a change of one alone did not start the note again), in four sets, 8 Hz steps, every parameter at its own instants, shape 0.5, 12 s each. `the grains' reach` (8): speed, speedSync, speedBars, spray, grainLength, lengthJitter, randomAmount, snap. `the modulators` (84): the LFOs, envelopes, macros and the modulation table. `effects, glitches, density` (439): the layers' and the whole's effects and glitches, their masters, the density. `the rest` (233): everything else (mix, gains, filter, envelope, curves, places, motion, the objects).

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 24.84 | 87.0 | 107.3 | 5 | 1.9 | 0.00 | 0.0 | 0 | 1 | 1.7 | -24.3 | 0.0 | 0 | 1 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 67.24 | 375.4 | 1565.8 | 388 | 127.7 | 0.59 | 6.4 | 0 | 2 | 2.4 | -21.6 | 4.8 | 73 | 2 | 6030 |
| the grains' reach | 8 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 62.89 | 383.4 | 942.9 | 363 | 145.8 | 0.05 | 3.2 | 0 | 0 | - | -25.6 | 0.0 | 38 | 0 | 4288 |
| the modulators | 84 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 73.78 | 299.1 | 728.5 | 531 | 189.6 | 0.23 | 5.3 | 0 | 1 | - | -18.8 | 0.0 | 56 | 1 | 948 |
| effects, glitches, density | 439 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 36.63 | 147.7 | 244.1 | 167 | 7.7 | 0.57 | 0.0 | 0 | 0 | - | -24.3 | 0.0 | 0 | 0 | 0 |
| the rest | 233 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 43.65 | 134.1 | 225.4 | 99 | 6.8 | 0.40 | 0.0 | 0 | 0 | - | -31.4 | 13.2 | 0 | 0 | 0 |
| the others, less the grains' reach | 756 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 66.52 | 277.6 | 823.9 | 445 | 221.9 | 0.87 | 5.5 | 0 | 1 | - | -18.9 | 9.9 | 53 | 1 | 485 |
| the others, less the modulators | 680 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 70.96 | 401.3 | 1025.8 | 466 | 118.4 | 0.77 | 3.9 | 0 | 0 | - | -29.8 | 8.8 | 47 | 0 | 2487 |
| the others, less effects, glitches, density | 325 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 61.95 | 349.1 | 830.0 | 332 | 53.6 | 0.36 | 6.1 | 0 | 0 | - | -25.0 | 10.1 | 62 | 0 | 3811 |

## Where the audio thread's time went

The engine's own counters (Instrument::Stats; clock reads only, the sound is the same), read after every block. In % of a block's length; the shares do not overlap and add up to the mean (what a share has left after the ones counted within it is clamped at 0).

- `setting`: this program handing the block's parameter values to the processor. `outside the engine`: processBlock less the engine's render (reading the parameters, the modulators, the output stage; an instrument being replaced).
- `restarts' voices`: setting up the new voice of a note started again (its fills too, when no helper could take them: `fills here`). `changes`: taking a continuous change over into the sounding voice (the wait for the helpers' frames that its first touch of the streams takes is within it).
- `frames at once`: time-domain frames the grains needed in this very block and that were not there (a reading range that grew faster than the frames ahead): rendered on the audio thread before the grains. `frames ahead here`: the next block's frames, when no helper took them. `new fills`: a new voice's first frames waited for, and helped with.
- `grains`: the grains themselves. `tiles' frames here`: the frequency-domain part's frames rendered on the audio thread (asked ahead with no helper to take them, or needed now and not asked for). `voices' rest`: the voices less all of that (reading the tiles' frames, envelopes, filters, sends). `help`: helping with fills in the time to spare at a call's end. `the room`: the well, the fog, the strings, the glass. `engine's rest`: the rest of following the controls, starting notes, the width.
- `within those`, not shares of their own: `fading voices`, the voices a restart left fading out; `waits`, the audio thread waiting for a helper's frame (time-domain or tiles), wherever the wait was taken.

### Every block

| scenario | blocks | mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest | within those: fading voices | within those: waits | changes / block | frames at once / s | frames ahead here / s | tiles' frames here / s | fills here |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 2250 | 24.8 | 0.0 | 0.6 | 0.0 | 0.0 | 0.0 | 1.7 | 0.0 | 16.6 | 2.2 | 1.1 | 0.0 | 2.4 | 0.2 | 0.0 | 0.0 | 0.00 | 0 | 61 | 8 | 0 |
| the others | 2250 | 67.2 | 0.6 | 0.7 | 0.5 | 1.7 | 11.9 | 4.3 | 1.2 | 23.5 | 13.1 | 4.5 | 0.0 | 5.1 | 0.2 | 15.2 | 0.1 | 0.93 | 632 | 166 | 42 | 0 |
| the grains' reach | 2250 | 62.9 | 0.1 | 0.9 | 0.4 | 0.4 | 9.0 | 6.1 | 0.5 | 26.5 | 14.1 | 1.9 | 0.0 | 2.8 | 0.2 | 13.0 | 0.0 | 0.24 | 369 | 164 | 38 | 0 |
| the modulators | 2250 | 73.8 | 0.2 | 1.1 | 0.7 | 1.2 | 5.5 | 9.9 | 0.6 | 32.5 | 14.4 | 4.7 | 0.0 | 2.7 | 0.3 | 20.4 | 0.0 | 0.72 | 208 | 238 | 38 | 0 |
| effects, glitches, density | 2250 | 36.6 | 0.6 | 1.0 | 0.0 | 1.4 | 0.0 | 8.6 | 0.0 | 10.2 | 10.6 | 1.2 | 0.0 | 2.8 | 0.3 | 0.0 | 0.0 | 1.00 | 0 | 187 | 24 | 0 |
| the rest | 2250 | 43.6 | 0.4 | 1.0 | 0.0 | 1.6 | 0.2 | 6.3 | 0.0 | 18.6 | 7.8 | 1.7 | 0.0 | 5.8 | 0.2 | 0.0 | 0.0 | 0.99 | 3 | 140 | 24 | 0 |
| the others, less the grains' reach | 2250 | 66.5 | 0.9 | 1.0 | 0.7 | 2.0 | 6.5 | 7.7 | 0.7 | 18.3 | 16.7 | 6.1 | 0.0 | 5.7 | 0.3 | 14.5 | 0.0 | 0.96 | 230 | 183 | 43 | 0 |
| the others, less the modulators | 2250 | 71.0 | 0.8 | 0.9 | 0.5 | 1.7 | 11.5 | 5.5 | 0.7 | 25.5 | 15.0 | 2.5 | 0.0 | 6.2 | 0.2 | 11.4 | 0.0 | 0.95 | 475 | 129 | 42 | 0 |
| the others, less effects, glitches, density | 2250 | 62.0 | 0.4 | 0.7 | 0.5 | 1.6 | 10.7 | 3.9 | 1.0 | 18.7 | 14.7 | 4.6 | 0.0 | 4.9 | 0.2 | 13.8 | 0.0 | 0.94 | 536 | 132 | 45 | 0 |

### The blocks that took longer than they last

| scenario | blocks over | their mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest | within those: fading voices | within those: waits | restarts in them | frames at once, each | most in one block | longest on them ms | tiles' frames here, each |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 5 | 103.8 | 0.0 | 0.8 | 0.0 | 0.0 | 0.0 | 7.0 | 0.0 | 21.1 | 68.3 | 1.5 | 0.0 | 4.8 | 0.2 | 0.0 | 0.0 | 0 | 0.0 | 0 | 0.0 | 1.0 |
| the others | 388 | 177.2 | 0.6 | 0.8 | 1.1 | 2.1 | 66.2 | 9.5 | 0.4 | 44.5 | 39.9 | 6.5 | 0.0 | 5.5 | 0.2 | 25.4 | 0.0 | 2 | 18.7 | 382 | 73.9 | 0.6 |
| the grains' reach | 363 | 177.5 | 0.1 | 1.1 | 1.8 | 0.6 | 54.5 | 13.8 | 0.3 | 40.7 | 58.4 | 2.7 | 0.0 | 3.2 | 0.3 | 23.9 | 0.0 | 6 | 11.9 | 221 | 42.5 | 0.7 |
| the modulators | 531 | 154.7 | 0.2 | 1.2 | 2.3 | 1.6 | 21.9 | 16.3 | 0.1 | 52.0 | 50.1 | 5.8 | 0.0 | 2.9 | 0.3 | 28.9 | 0.0 | 2 | 4.4 | 133 | 28.0 | 0.7 |
| effects, glitches, density | 167 | 126.8 | 0.7 | 1.2 | 0.0 | 1.7 | 0.1 | 10.5 | 0.0 | 12.0 | 93.7 | 1.4 | 0.0 | 5.2 | 0.4 | 0.0 | 0.0 | 0 | 0.0 | 1 | 0.7 | 1.0 |
| the rest | 99 | 122.4 | 0.5 | 1.3 | 0.0 | 2.1 | 1.9 | 10.2 | 0.0 | 25.3 | 72.3 | 2.2 | 0.0 | 6.3 | 0.3 | 0.0 | 0.0 | 0 | 0.2 | 18 | 8.9 | 0.9 |
| the others, less the grains' reach | 445 | 156.5 | 1.0 | 1.2 | 2.7 | 2.4 | 30.1 | 14.3 | 0.1 | 32.0 | 59.1 | 8.4 | 0.0 | 5.0 | 0.3 | 21.7 | 0.0 | 1 | 5.7 | 205 | 36.0 | 0.7 |
| the others, less the modulators | 466 | 172.3 | 0.8 | 1.1 | 1.7 | 1.8 | 53.8 | 11.5 | 0.4 | 35.7 | 54.3 | 3.2 | 0.0 | 7.7 | 0.3 | 15.9 | 0.0 | 5 | 12.0 | 245 | 50.2 | 0.7 |
| the others, less effects, glitches, density | 332 | 174.7 | 0.4 | 0.8 | 1.5 | 1.8 | 69.5 | 9.1 | 0.3 | 30.1 | 50.9 | 4.9 | 0.0 | 5.2 | 0.2 | 22.5 | 0.0 | 3 | 18.6 | 239 | 42.0 | 0.7 |

### The blocks over, by their largest share

| scenario | blocks over | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 5 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 0 | 0 | 0 |
| the others | 388 | 0 | 0 | 0 | 0 | 99 | 2 | 0 | 117 | 170 | 0 | 0 | 0 | 0 |
| the grains' reach | 363 | 0 | 0 | 0 | 0 | 76 | 6 | 0 | 44 | 237 | 0 | 0 | 0 | 0 |
| the modulators | 531 | 0 | 0 | 0 | 0 | 72 | 14 | 0 | 141 | 304 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 167 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 167 | 0 | 0 | 0 | 0 |
| the rest | 99 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 4 | 94 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 445 | 0 | 0 | 2 | 0 | 67 | 15 | 0 | 65 | 296 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 466 | 0 | 0 | 1 | 0 | 87 | 10 | 0 | 67 | 301 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 332 | 0 | 0 | 0 | 0 | 98 | 4 | 0 | 40 | 190 | 0 | 0 | 0 | 0 |
