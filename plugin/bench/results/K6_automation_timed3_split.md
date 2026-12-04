# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `split`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 12 Nov 2026 2:17:37am
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 2.5 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- `the others` of the phase `all` (764 parameters: a change of one alone did not start the note again), in four sets, 8 Hz steps, every parameter at its own instants, shape 0.5, 12 s each. `the grains' reach` (8): speed, speedSync, speedBars, spray, grainLength, lengthJitter, randomAmount, snap. `the modulators` (84): the LFOs, envelopes, macros and the modulation table. `effects, glitches, density` (439): the layers' and the whole's effects and glitches, their masters, the density. `the rest` (233): everything else (mix, gains, filter, envelope, curves, places, motion, the objects).

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 26.22 | 50.7 | 74.4 | 0 | 6.4 | 0.01 | 0.0 | 0 | 0 | 1.3 | -24.4 | 0.0 | 0 | 0 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 83.34 | 464.9 | 1394.9 | 615 | 328.0 | 0.91 | 6.4 | 0 | 2 | 1.9 | -21.2 | 4.5 | 73 | 2 | 10049 |
| the grains' reach | 8 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 63.13 | 351.0 | 1062.7 | 398 | 90.9 | 0.06 | 3.2 | 0 | 1 | 4.5 | -25.6 | 0.0 | 38 | 1 | 3835 |
| the modulators | 84 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 79.37 | 286.6 | 699.8 | 622 | 381.0 | 0.26 | 5.4 | 0 | 1 | - | -18.9 | 0.0 | 57 | 1 | 774 |
| effects, glitches, density | 439 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 36.45 | 129.5 | 190.0 | 171 | 4.9 | 0.63 | 0.0 | 0 | 1 | - | -24.2 | 0.0 | 0 | 1 | 0 |
| the rest | 233 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 29.58 | 56.3 | 93.7 | 0 | 5.3 | 0.41 | 0.0 | 0 | 0 | - | -29.6 | 12.5 | 0 | 0 | 0 |
| the others, less the grains' reach | 756 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 63.78 | 253.7 | 769.4 | 446 | 155.8 | 0.89 | 5.5 | 0 | 1 | - | -21.3 | 9.8 | 53 | 1 | 295 |
| the others, less the modulators | 680 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 68.67 | 405.5 | 1258.1 | 397 | 121.7 | 0.73 | 3.9 | 0 | 1 | - | -29.5 | 8.3 | 47 | 1 | 3388 |
| the others, less effects, glitches, density | 325 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 81.27 | 470.0 | 1062.1 | 562 | 118.0 | 0.57 | 6.6 | 0 | 0 | - | -23.1 | 10.1 | 69 | 0 | 2787 |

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
| (nothing moving) | 2250 | 26.2 | 0.0 | 1.1 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 | 20.3 | 0.0 | 1.7 | 0.0 | 2.8 | 0.3 | 0.0 | 0.1 | 0.00 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 2250 | 83.3 | 0.9 | 1.1 | 0.8 | 2.1 | 14.4 | 7.2 | 1.5 | 28.2 | 15.0 | 5.9 | 0.0 | 6.1 | 0.3 | 19.4 | 0.1 | 0.91 | 630 | 157 | 42 | 0 | 0 | 2190 |
| the grains' reach | 2250 | 63.1 | 0.1 | 1.1 | 0.4 | 0.4 | 8.6 | 6.2 | 0.5 | 27.4 | 13.1 | 2.4 | 0.0 | 2.7 | 0.3 | 13.1 | 0.1 | 0.24 | 369 | 147 | 35 | 0 | 0 | 2073 |
| the modulators | 2250 | 79.4 | 0.3 | 1.2 | 0.8 | 1.4 | 5.7 | 12.1 | 0.7 | 32.9 | 15.5 | 5.6 | 0.0 | 2.8 | 0.3 | 22.9 | 0.0 | 0.72 | 200 | 253 | 40 | 0 | 0 | 2225 |
| effects, glitches, density | 2250 | 36.5 | 0.6 | 1.1 | 0.0 | 1.5 | 0.0 | 8.5 | 0.0 | 10.5 | 9.9 | 1.3 | 0.0 | 2.8 | 0.3 | 0.0 | 0.0 | 1.00 | 0 | 179 | 22 | 0 | 0 | 2153 |
| the rest | 2250 | 29.6 | 0.4 | 1.0 | 0.0 | 1.6 | 0.1 | 0.0 | 0.0 | 18.4 | 0.0 | 2.0 | 0.0 | 5.7 | 0.2 | 0.0 | 0.1 | 0.99 | 3 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 2250 | 63.8 | 0.9 | 1.1 | 0.6 | 2.0 | 6.0 | 7.5 | 0.7 | 17.3 | 15.9 | 6.2 | 0.0 | 5.5 | 0.2 | 13.9 | 0.0 | 0.96 | 236 | 194 | 44 | 0 | 0 | 2246 |
| the others, less the modulators | 2250 | 68.7 | 0.7 | 0.9 | 0.4 | 1.6 | 11.6 | 5.7 | 0.7 | 24.3 | 14.3 | 2.4 | 0.0 | 5.8 | 0.2 | 10.8 | 0.0 | 0.95 | 475 | 128 | 41 | 0 | 0 | 2241 |
| the others, less effects, glitches, density | 2250 | 81.3 | 0.6 | 1.3 | 1.2 | 2.2 | 14.3 | 6.9 | 1.4 | 22.6 | 17.0 | 7.4 | 0.0 | 6.1 | 0.3 | 17.2 | 0.0 | 0.91 | 524 | 131 | 42 | 0 | 0 | 2250 |

### The blocks that took longer than they last

| scenario | blocks over | their mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest | within those: fading voices | within those: waits | restarts in them | frames at once, each | most in one block | longest on them ms | tiles' frames here, each | tiles' frames here for no room | blocks with the frames taken back |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | - |
| the others | 615 | 178.1 | 1.0 | 1.2 | 1.8 | 2.5 | 51.5 | 14.9 | 0.4 | 49.2 | 40.9 | 8.0 | 0.0 | 6.5 | 0.3 | 30.5 | 0.1 | 3 | 12.1 | 382 | 65.7 | 0.6 | 0 | 606 |
| the grains' reach | 398 | 167.1 | 0.1 | 1.2 | 1.3 | 0.7 | 48.2 | 14.0 | 0.2 | 38.7 | 56.5 | 3.1 | 0.0 | 2.9 | 0.3 | 22.9 | 0.2 | 5 | 11.0 | 217 | 47.2 | 0.7 | 0 | 393 |
| the modulators | 622 | 155.3 | 0.3 | 1.3 | 2.4 | 1.8 | 19.9 | 19.0 | 0.1 | 51.0 | 49.4 | 7.0 | 0.0 | 2.9 | 0.3 | 34.2 | 0.0 | 3 | 3.7 | 133 | 32.5 | 0.7 | 0 | 619 |
| effects, glitches, density | 171 | 116.1 | 0.7 | 1.3 | 0.0 | 1.6 | 0.0 | 9.9 | 0.0 | 10.9 | 89.0 | 1.3 | 0.0 | 1.1 | 0.3 | 0.0 | 0.0 | 0 | 0.0 | 1 | 0.6 | 1.0 | 0 | 171 |
| the rest | 0 | - |
| the others, less the grains' reach | 446 | 145.4 | 0.9 | 1.2 | 1.7 | 2.4 | 27.8 | 13.0 | 0.1 | 28.8 | 55.0 | 8.2 | 0.0 | 6.0 | 0.3 | 20.3 | 0.0 | 4 | 5.9 | 203 | 35.4 | 0.7 | 0 | 446 |
| the others, less the modulators | 397 | 180.6 | 0.8 | 1.1 | 1.9 | 1.9 | 63.1 | 13.2 | 0.4 | 35.2 | 53.1 | 3.1 | 0.0 | 6.5 | 0.3 | 16.5 | 0.0 | 4 | 13.8 | 241 | 53.2 | 0.7 | 0 | 394 |
| the others, less effects, glitches, density | 562 | 180.0 | 0.6 | 1.4 | 3.6 | 2.5 | 56.2 | 14.3 | 0.4 | 30.6 | 56.5 | 7.8 | 0.0 | 6.0 | 0.3 | 21.9 | 0.0 | 2 | 11.0 | 279 | 50.1 | 0.7 | 0 | 562 |

### The blocks over, by their largest share

| scenario | blocks over | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 615 | 0 | 0 | 2 | 0 | 118 | 26 | 0 | 199 | 270 | 0 | 0 | 0 | 0 |
| the grains' reach | 398 | 0 | 0 | 1 | 0 | 79 | 9 | 0 | 53 | 255 | 1 | 0 | 0 | 0 |
| the modulators | 622 | 0 | 0 | 0 | 0 | 72 | 27 | 0 | 159 | 364 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 171 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 170 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 446 | 0 | 0 | 0 | 0 | 70 | 6 | 0 | 66 | 304 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 397 | 0 | 0 | 3 | 0 | 86 | 12 | 0 | 51 | 245 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 562 | 0 | 0 | 10 | 0 | 124 | 30 | 0 | 58 | 340 | 0 | 0 | 0 | 0 |

### The blocks that took over twice their length, by their largest share

| scenario | blocks over twice | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 117 | 0 | 0 | 0 | 0 | 79 | 1 | 0 | 23 | 14 | 0 | 0 | 0 | 0 |
| the grains' reach | 58 | 0 | 0 | 0 | 0 | 52 | 1 | 0 | 3 | 2 | 0 | 0 | 0 | 0 |
| the modulators | 84 | 0 | 0 | 0 | 0 | 43 | 2 | 0 | 24 | 15 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 44 | 0 | 0 | 0 | 0 | 32 | 1 | 0 | 7 | 4 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 72 | 0 | 0 | 0 | 0 | 61 | 2 | 0 | 2 | 7 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 121 | 0 | 0 | 0 | 0 | 90 | 3 | 0 | 1 | 27 | 0 | 0 | 0 | 0 |
