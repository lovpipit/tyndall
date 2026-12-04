# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `split`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 12 Nov 2026 4:46:02pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 2.3 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- `the others` of the phase `all` (764 parameters: a change of one alone did not start the note again), in four sets, 8 Hz steps, every parameter at its own instants, shape 0.5, 12 s each. `the grains' reach` (8): speed, speedSync, speedBars, spray, grainLength, lengthJitter, randomAmount, snap. `the modulators` (84): the LFOs, envelopes, macros and the modulation table. `effects, glitches, density` (439): the layers' and the whole's effects and glitches, their masters, the density. `the rest` (233): everything else (mix, gains, filter, envelope, curves, places, motion, the objects).

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved | grains held |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 23.93 | 89.5 | 134.3 | 11 | 1.8 | 0.00 | 0.0 | 0 | 1 | 1.4 | -24.3 | 0.0 | 0 | 1 | 0 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 61.54 | 185.2 | 1022.7 | 384 | 99.7 | 0.72 | 6.4 | 0 | 2 | 2.4 | -21.2 | 3.9 | 73 | 2 | 7294 | 1707 |
| the grains' reach | 8 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 50.58 | 153.9 | 731.9 | 239 | 33.7 | 0.05 | 3.2 | 0 | 1 | 4.4 | -25.6 | 0.0 | 38 | 1 | 3828 | 1899 |
| the modulators | 84 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 49.39 | 169.9 | 326.3 | 262 | 129.0 | 0.15 | 5.3 | 0 | 1 | - | -18.6 | 0.0 | 56 | 1 | 1000 | 508 |
| effects, glitches, density | 439 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 20.30 | 103.8 | 235.5 | 33 | 7.2 | 0.48 | 0.0 | 0 | 1 | - | -24.1 | 0.0 | 0 | 1 | 0 | 0 |
| the rest | 233 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 22.42 | 45.1 | 70.7 | 0 | 0.5 | 0.30 | 0.0 | 0 | 0 | - | -30.1 | 13.0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 756 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 39.81 | 137.8 | 209.8 | 112 | 17.3 | 0.60 | 5.5 | 0 | 1 | - | -21.0 | 9.7 | 53 | 1 | 350 | 379 |
| the others, less the modulators | 680 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 34.08 | 124.3 | 558.1 | 66 | 25.5 | 0.43 | 3.9 | 0 | 1 | - | -27.6 | 8.8 | 47 | 1 | 1918 | 1425 |
| the others, less effects, glitches, density | 325 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 48.56 | 144.7 | 570.7 | 158 | 25.1 | 0.30 | 5.8 | 0 | 1 | - | -24.5 | 11.7 | 61 | 1 | 3426 | 1404 |

## Where the audio thread's time went

The engine's own counters (Instrument::Stats; clock reads only, the sound is the same), read after every block. In % of a block's length; the shares do not overlap and add up to the mean (what a share has left after the ones counted within it is clamped at 0).

- `setting`: this program handing the block's parameter values to the processor. `outside the engine`: processBlock less the engine's render (reading the parameters, the modulators, the output stage; an instrument being replaced).
- `restarts' voices`: setting up the new voice of a note started again (its fills too, when no helper could take them: `fills here`). `changes`: taking a continuous change over into the sounding voice (the wait for the helpers' frames that its first touch of the streams takes is within it).
- `frames at once`: time-domain frames the grains needed in this very block and that were not there (a reading range that grew faster than the frames ahead): rendered on the audio thread before the grains. `frames ahead here`: the next block's frames, when no helper took them. `new fills`: a new voice's first frames waited for, and helped with.
- `grains`: the grains themselves. `tiles' frames here`: the frequency-domain part's frames rendered on the audio thread (asked ahead with no helper to take them, or needed now and not asked for). `voices' rest`: the voices less all of that (reading the tiles' frames, envelopes, filters, sends). `help`: helping with fills in the time to spare at a call's end. `the room`: the well, the fog, the strings, the glass. `engine's rest`: the rest of following the controls, starting notes, the width.
- `within those`, not shares of their own: `fading voices`, the voices a restart left fading out; `waits`, the audio thread waiting for a helper's frame (time-domain or tiles), wherever the wait was taken.
- `blocks with the frames taken back`: after a wait that was too long the engine renders the frames ahead (time-domain and tiles) on the audio thread for 5 to 80 s; the blocks in that state. A scenario starts once the state the one before left has ended (if it has not within 100 s, its name says so). `tiles' frames here for no room`: those the helpers were asked for and had no room to take.

### Every block

| scenario | blocks | mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest | within those: fading voices | within those: waits | changes / block | frames at once / s | frames ahead here / s | tiles' frames here / s | fills here | tiles' frames here for no room | blocks with the frames taken back |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 2250 | 23.9 | 0.0 | 0.7 | 0.0 | 0.0 | 0.0 | 1.1 | 0.0 | 17.0 | 1.2 | 1.3 | 0.0 | 2.4 | 0.2 | 0.0 | 0.0 | 0.00 | 0 | 31 | 4 | 0 | 0 | 369 |
| the others | 2250 | 61.5 | 0.7 | 0.8 | 0.4 | 1.6 | 1.3 | 8.9 | 0.9 | 24.2 | 12.7 | 4.6 | 0.0 | 5.1 | 0.2 | 18.3 | 0.0 | 0.94 | 67 | 321 | 42 | 0 | 0 | 2193 |
| the grains' reach | 2250 | 50.6 | 0.0 | 0.7 | 0.2 | 0.3 | 0.8 | 8.9 | 0.4 | 23.6 | 11.4 | 1.8 | 0.0 | 2.4 | 0.2 | 12.2 | 0.0 | 0.24 | 43 | 315 | 36 | 0 | 0 | 2097 |
| the modulators | 2250 | 49.4 | 0.2 | 0.7 | 0.3 | 0.9 | 0.2 | 5.9 | 0.5 | 25.6 | 8.8 | 3.8 | 0.0 | 2.3 | 0.2 | 15.1 | 0.0 | 0.72 | 8 | 252 | 28 | 0 | 0 | 1475 |
| effects, glitches, density | 2250 | 20.3 | 0.5 | 0.7 | 0.0 | 1.1 | 0.0 | 2.1 | 0.0 | 9.0 | 3.1 | 1.1 | 0.0 | 2.5 | 0.2 | 0.0 | 0.0 | 1.00 | 0 | 60 | 8 | 0 | 0 | 721 |
| the rest | 2250 | 22.4 | 0.3 | 0.6 | 0.0 | 1.1 | 0.0 | 0.0 | 0.0 | 14.3 | 0.0 | 1.4 | 0.0 | 4.5 | 0.2 | 0.0 | 0.0 | 0.99 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 2250 | 39.8 | 0.6 | 0.6 | 0.3 | 1.3 | 0.2 | 5.2 | 0.5 | 13.4 | 9.1 | 4.1 | 0.0 | 4.2 | 0.1 | 9.8 | 0.0 | 0.97 | 13 | 231 | 34 | 0 | 0 | 1717 |
| the others, less the modulators | 2250 | 34.1 | 0.4 | 0.4 | 0.1 | 1.0 | 0.6 | 2.3 | 0.5 | 17.7 | 5.1 | 1.6 | 0.0 | 4.2 | 0.1 | 7.9 | 0.0 | 0.97 | 42 | 118 | 18 | 0 | 0 | 1013 |
| the others, less effects, glitches, density | 2250 | 48.6 | 0.3 | 0.6 | 0.3 | 1.4 | 0.7 | 6.2 | 0.9 | 17.6 | 12.2 | 3.9 | 0.0 | 4.3 | 0.1 | 14.2 | 0.0 | 0.94 | 38 | 284 | 43 | 0 | 0 | 2070 |

### The blocks that took longer than they last

| scenario | blocks over | their mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest | within those: fading voices | within those: waits | restarts in them | frames at once, each | most in one block | longest on them ms | tiles' frames here, each | tiles' frames here for no room | blocks with the frames taken back |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 11 | 114.6 | 0.0 | 1.1 | 0.0 | 0.0 | 0.0 | 9.5 | 0.0 | 24.7 | 72.2 | 1.8 | 0.0 | 5.1 | 0.3 | 0.0 | 0.0 | 0 | 0.0 | 0 | 0.0 | 1.0 | 0 | 11 |
| the others | 384 | 134.5 | 0.8 | 0.9 | 0.9 | 2.1 | 7.4 | 14.1 | 0.2 | 46.7 | 46.4 | 7.6 | 0.0 | 7.1 | 0.2 | 30.8 | 0.1 | 2 | 2.1 | 262 | 50.4 | 0.7 | 0 | 383 |
| the grains' reach | 239 | 129.6 | 0.1 | 0.8 | 0.5 | 0.4 | 6.7 | 17.4 | 0.2 | 35.4 | 62.8 | 2.5 | 0.0 | 2.5 | 0.2 | 23.3 | 0.3 | 7 | 2.0 | 220 | 35.3 | 0.9 | 0 | 239 |
| the modulators | 262 | 128.9 | 0.2 | 0.8 | 0.7 | 1.3 | 0.9 | 14.1 | 0.0 | 60.1 | 43.4 | 4.9 | 0.0 | 2.4 | 0.2 | 29.1 | 0.0 | 1 | 0.3 | 51 | 9.2 | 0.6 | 0 | 262 |
| effects, glitches, density | 33 | 123.5 | 0.7 | 1.1 | 0.0 | 1.4 | 0.0 | 9.7 | 0.0 | 9.3 | 94.6 | 1.3 | 0.0 | 5.1 | 0.3 | 0.0 | 0.0 | 0 | 0.0 | 0 | 0.0 | 1.0 | 0 | 33 |
| the rest | 0 | - |
| the others, less the grains' reach | 112 | 122.1 | 0.7 | 0.8 | 1.4 | 1.8 | 2.9 | 12.1 | 0.0 | 31.6 | 58.8 | 6.1 | 0.0 | 5.8 | 0.2 | 19.1 | 0.0 | 0 | 0.9 | 40 | 4.8 | 0.9 | 0 | 110 |
| the others, less the modulators | 66 | 136.0 | 0.6 | 0.5 | 0.0 | 1.4 | 19.5 | 9.6 | 0.9 | 42.9 | 51.0 | 3.3 | 0.0 | 6.4 | 0.1 | 20.8 | 0.9 | 3 | 7.1 | 204 | 27.2 | 0.8 | 0 | 63 |
| the others, less effects, glitches, density | 158 | 126.1 | 0.3 | 0.7 | 0.6 | 1.6 | 7.9 | 11.6 | 0.5 | 28.8 | 66.0 | 4.3 | 0.0 | 3.9 | 0.2 | 24.6 | 0.0 | 1 | 2.5 | 173 | 28.2 | 1.0 | 0 | 158 |

### The blocks over, by their largest share

| scenario | blocks over | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 11 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 11 | 0 | 0 | 0 | 0 |
| the others | 384 | 0 | 0 | 0 | 0 | 15 | 13 | 0 | 131 | 225 | 0 | 0 | 0 | 0 |
| the grains' reach | 239 | 0 | 0 | 0 | 0 | 6 | 7 | 0 | 30 | 195 | 1 | 0 | 0 | 0 |
| the modulators | 262 | 0 | 0 | 0 | 0 | 2 | 2 | 0 | 125 | 133 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 33 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 33 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 112 | 0 | 0 | 0 | 0 | 4 | 3 | 0 | 21 | 84 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 66 | 0 | 0 | 0 | 0 | 5 | 0 | 0 | 19 | 41 | 1 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 158 | 0 | 0 | 0 | 0 | 6 | 1 | 0 | 15 | 136 | 0 | 0 | 0 | 0 |

### The blocks that took over twice their length, by their largest share

| scenario | blocks over twice | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 14 | 0 | 0 | 0 | 0 | 5 | 0 | 0 | 8 | 1 | 0 | 0 | 0 | 0 |
| the grains' reach | 8 | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 0 | 4 | 0 | 0 | 0 | 0 |
| the modulators | 6 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 4 | 1 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 4 | 0 | 0 | 0 | 0 | 3 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 3 | 0 | 0 | 0 | 0 | 3 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
