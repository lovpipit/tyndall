# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `split`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 12 Nov 2026 5:10:42pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 2.2 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- `the others` of the phase `all` (764 parameters: a change of one alone did not start the note again), in four sets, 8 Hz steps, every parameter at its own instants, shape 0.5, 12 s each. `the grains' reach` (8): speed, speedSync, speedBars, spray, grainLength, lengthJitter, randomAmount, snap. `the modulators` (84): the LFOs, envelopes, macros and the modulation table. `effects, glitches, density` (439): the layers' and the whole's effects and glitches, their masters, the density. `the rest` (233): everything else (mix, gains, filter, envelope, curves, places, motion, the objects).

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved | grains held |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 20.72 | 38.8 | 59.7 | 0 | 0.5 | 0.00 | 0.0 | 0 | 0 | 0.5 | -24.3 | 0.0 | 0 | 0 | 0 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 59.91 | 167.6 | 236.4 | 338 | 76.0 | 0.68 | 6.4 | 0 | 2 | 1.5 | -22.6 | 3.6 | 73 | 2 | 7024 | 1748 |
| the grains' reach | 8 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 47.02 | 142.6 | 191.5 | 176 | 6.5 | 0.04 | 3.2 | 0 | 1 | 5.3 | -25.6 | 0.0 | 38 | 1 | 2746 | 2047 |
| the modulators | 84 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 38.61 | 122.0 | 182.6 | 64 | 8.7 | 0.16 | 5.4 | 0 | 1 | - | -18.9 | 0.0 | 57 | 1 | 976 | 588 |
| effects, glitches, density | 439 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 11.52 | 24.9 | 52.2 | 0 | 0.5 | 0.34 | 0.0 | 0 | 0 | - | -24.4 | 0.0 | 0 | 0 | 0 | 0 |
| the rest | 233 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 19.35 | 31.7 | 58.1 | 0 | 0.2 | 0.25 | 0.0 | 0 | 0 | - | -31.1 | 12.6 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 756 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 29.75 | 104.6 | 168.2 | 28 | 14.7 | 0.50 | 5.5 | 0 | 1 | - | -17.4 | 9.1 | 53 | 1 | 201 | 433 |
| the others, less the modulators | 680 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 32.17 | 105.9 | 153.5 | 31 | 3.6 | 0.46 | 3.9 | 0 | 1 | - | -27.6 | 8.4 | 47 | 1 | 1549 | 1649 |
| the others, less effects, glitches, density | 325 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 41.25 | 120.2 | 210.9 | 64 | 6.1 | 0.26 | 5.8 | 0 | 1 | - | -23.3 | 11.2 | 61 | 1 | 3117 | 1493 |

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
| (nothing moving) | 2250 | 20.7 | 0.0 | 0.7 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 | 16.2 | 0.0 | 1.3 | 0.0 | 2.3 | 0.2 | 0.0 | 0.0 | 0.00 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 2250 | 59.9 | 0.7 | 0.8 | 0.5 | 1.8 | 0.0 | 9.3 | 1.0 | 22.9 | 12.8 | 4.9 | 0.0 | 5.1 | 0.2 | 18.3 | 0.0 | 0.94 | 0 | 334 | 42 | 0 | 0 | 2192 |
| the grains' reach | 2250 | 47.0 | 0.0 | 0.7 | 0.2 | 0.3 | 0.0 | 8.4 | 0.3 | 22.1 | 10.9 | 1.7 | 0.0 | 2.3 | 0.2 | 11.3 | 0.0 | 0.24 | 0 | 325 | 35 | 0 | 0 | 2073 |
| the modulators | 2250 | 38.6 | 0.2 | 0.6 | 0.3 | 0.9 | 0.0 | 3.0 | 0.5 | 22.8 | 4.5 | 3.7 | 0.0 | 2.0 | 0.2 | 13.1 | 0.0 | 0.73 | 0 | 151 | 17 | 0 | 0 | 895 |
| effects, glitches, density | 2250 | 11.5 | 0.3 | 0.5 | 0.0 | 0.8 | 0.0 | 0.0 | 0.0 | 7.0 | 0.0 | 0.8 | 0.0 | 1.9 | 0.1 | 0.0 | 0.0 | 1.00 | 0 | 0 | 0 | 0 | 0 | 0 |
| the rest | 2250 | 19.3 | 0.2 | 0.5 | 0.0 | 1.0 | 0.0 | 0.0 | 0.0 | 12.4 | 0.0 | 1.2 | 0.0 | 3.9 | 0.1 | 0.0 | 0.0 | 0.99 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 2250 | 29.8 | 0.5 | 0.5 | 0.3 | 1.2 | 0.0 | 2.0 | 0.5 | 12.2 | 4.8 | 3.8 | 0.0 | 3.8 | 0.1 | 7.9 | 0.0 | 0.97 | 0 | 107 | 19 | 0 | 0 | 938 |
| the others, less the modulators | 2250 | 32.2 | 0.5 | 0.5 | 0.1 | 1.1 | 0.0 | 1.8 | 0.5 | 18.5 | 3.0 | 1.7 | 0.0 | 4.3 | 0.1 | 8.1 | 0.0 | 0.97 | 0 | 90 | 11 | 0 | 0 | 630 |
| the others, less effects, glitches, density | 2250 | 41.2 | 0.3 | 0.5 | 0.3 | 1.2 | 0.0 | 5.2 | 0.7 | 15.5 | 10.5 | 3.2 | 0.0 | 3.8 | 0.1 | 12.3 | 0.0 | 0.95 | 0 | 279 | 42 | 0 | 0 | 2020 |

### The blocks that took longer than they last

| scenario | blocks over | their mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest | within those: fading voices | within those: waits | restarts in them | frames at once, each | most in one block | longest on them ms | tiles' frames here, each | tiles' frames here for no room | blocks with the frames taken back |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | - |
| the others | 338 | 126.9 | 0.7 | 0.9 | 1.0 | 2.2 | 0.0 | 13.7 | 0.1 | 44.8 | 50.5 | 7.4 | 0.0 | 5.4 | 0.2 | 31.0 | 0.0 | 1 | 0.0 | 0 | 0.0 | 0.8 | 0 | 310 |
| the grains' reach | 176 | 122.1 | 0.0 | 0.8 | 0.2 | 0.4 | 0.0 | 13.6 | 0.2 | 32.2 | 69.7 | 2.7 | 0.0 | 2.1 | 0.2 | 21.3 | 0.6 | 4 | 0.0 | 0 | 0.0 | 1.0 | 0 | 176 |
| the modulators | 64 | 119.4 | 0.2 | 0.8 | 1.4 | 1.3 | 0.0 | 8.7 | 0.0 | 54.7 | 43.6 | 6.4 | 0.0 | 2.2 | 0.2 | 19.6 | 1.4 | 0 | 0.0 | 0 | 0.0 | 0.7 | 0 | 43 |
| effects, glitches, density | 0 | - |
| the rest | 0 | - |
| the others, less the grains' reach | 28 | 121.8 | 0.5 | 0.6 | 0.0 | 2.1 | 0.0 | 9.1 | 0.0 | 38.1 | 57.8 | 9.1 | 0.0 | 4.2 | 0.2 | 25.8 | 1.8 | 0 | 0.0 | 0 | 0.0 | 0.9 | 0 | 28 |
| the others, less the modulators | 31 | 117.7 | 0.6 | 0.5 | 0.6 | 1.4 | 0.0 | 8.8 | 0.0 | 40.1 | 57.4 | 2.2 | 0.0 | 5.9 | 0.1 | 19.4 | 0.0 | 0 | 0.0 | 0 | 0.0 | 0.9 | 0 | 30 |
| the others, less effects, glitches, density | 64 | 122.6 | 0.3 | 0.5 | 0.8 | 1.4 | 0.0 | 10.1 | 0.4 | 27.3 | 73.4 | 4.6 | 0.0 | 3.7 | 0.1 | 22.2 | 0.6 | 1 | 0.0 | 0 | 0.0 | 1.0 | 0 | 64 |

### The blocks over, by their largest share

| scenario | blocks over | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 338 | 0 | 0 | 0 | 0 | 0 | 10 | 0 | 109 | 219 | 0 | 0 | 0 | 0 |
| the grains' reach | 176 | 0 | 0 | 0 | 0 | 0 | 3 | 0 | 9 | 163 | 1 | 0 | 0 | 0 |
| the modulators | 64 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 27 | 36 | 1 | 0 | 0 | 0 |
| effects, glitches, density | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 28 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 11 | 17 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 31 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 7 | 24 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 64 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 6 | 58 | 0 | 0 | 0 | 0 |

### The blocks that took over twice their length, by their largest share

| scenario | blocks over twice | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 7 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 2 | 5 | 0 | 0 | 0 | 0 |
| the grains' reach | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the modulators | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 |
