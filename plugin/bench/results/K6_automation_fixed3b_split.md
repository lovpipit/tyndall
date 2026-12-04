# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `split`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 12 Nov 2026 6:20:34pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 2.1 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- `the others` of the phase `all` (764 parameters: a change of one alone did not start the note again), in four sets, 8 Hz steps, every parameter at its own instants, shape 0.5, 12 s each. `the grains' reach` (8): speed, speedSync, speedBars, spray, grainLength, lengthJitter, randomAmount, snap. `the modulators` (84): the LFOs, envelopes, macros and the modulation table. `effects, glitches, density` (439): the layers' and the whole's effects and glitches, their masters, the density. `the rest` (233): everything else (mix, gains, filter, envelope, curves, places, motion, the objects).

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved | grains held |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 18.51 | 40.9 | 72.3 | 0 | 0.7 | 0.00 | 0.0 | 0 | 0 | 0.1 | -24.4 | 0.0 | 0 | 0 | 0 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 29.74 | 86.2 | 120.0 | 4 | 1.2 | 0.52 | 6.4 | 0 | 0 | - | -19.0 | 4.3 | 73 | 0 | 6984 | 1810 |
| the grains' reach | 8 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 23.10 | 58.3 | 214.0 | 3 | 6.1 | 0.03 | 3.2 | 0 | 0 | - | -25.7 | 0.0 | 38 | 0 | 2727 | 2109 |
| the modulators | 84 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 27.60 | 110.3 | 312.9 | 31 | 34.5 | 0.13 | 5.3 | 0 | 0 | - | -18.7 | 0.0 | 56 | 0 | 851 | 585 |
| effects, glitches, density | 439 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 11.24 | 27.8 | 42.6 | 0 | 0.4 | 0.35 | 0.0 | 0 | 0 | - | -24.5 | 0.0 | 0 | 0 | 0 | 0 |
| the rest | 233 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 19.66 | 44.3 | 66.3 | 0 | 0.7 | 0.25 | 0.0 | 0 | 0 | - | -31.5 | 14.0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 756 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 21.80 | 66.0 | 93.5 | 0 | 0.3 | 0.50 | 5.5 | 0 | 0 | - | -20.7 | 9.5 | 53 | 0 | 416 | 403 |
| the others, less the modulators | 680 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 24.63 | 62.3 | 97.5 | 0 | 0.5 | 0.42 | 3.9 | 0 | 0 | - | -28.4 | 10.0 | 47 | 0 | 1338 | 1520 |
| the others, less effects, glitches, density | 325 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 33.41 | 102.9 | 172.7 | 33 | 6.7 | 0.29 | 6.1 | 0 | 1 | 2.5 | -23.0 | 9.7 | 62 | 1 | 2885 | 1452 |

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
| (nothing moving) | 2250 | 18.5 | 0.0 | 0.5 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 | 14.8 | 0.0 | 1.0 | 0.0 | 2.1 | 0.2 | 0.0 | 0.0 | 0.00 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 2250 | 29.7 | 0.5 | 0.5 | 0.3 | 1.2 | 0.0 | 0.1 | 0.8 | 18.7 | 0.0 | 3.4 | 0.0 | 4.1 | 0.1 | 11.0 | 0.0 | 0.95 | 0 | 7 | 0 | 0 | 0 | 0 |
| the grains' reach | 2250 | 23.1 | 0.0 | 0.4 | 0.1 | 0.2 | 0.0 | 0.1 | 0.3 | 18.6 | 0.0 | 1.3 | 0.0 | 1.9 | 0.1 | 8.1 | 0.0 | 0.24 | 0 | 4 | 0 | 0 | 0 | 0 |
| the modulators | 2250 | 27.6 | 0.1 | 0.5 | 0.2 | 0.7 | 0.0 | 0.1 | 0.5 | 20.4 | 0.0 | 3.1 | 0.0 | 1.8 | 0.1 | 10.3 | 0.0 | 0.73 | 0 | 5 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 2250 | 11.2 | 0.3 | 0.5 | 0.0 | 0.7 | 0.0 | 0.0 | 0.0 | 6.9 | 0.0 | 0.8 | 0.0 | 1.9 | 0.1 | 0.0 | 0.0 | 1.00 | 0 | 0 | 0 | 0 | 0 | 0 |
| the rest | 2250 | 19.7 | 0.3 | 0.5 | 0.0 | 1.0 | 0.0 | 0.0 | 0.0 | 12.7 | 0.0 | 1.2 | 0.0 | 3.9 | 0.1 | 0.0 | 0.0 | 0.99 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 2250 | 21.8 | 0.5 | 0.5 | 0.3 | 1.1 | 0.0 | 0.1 | 0.5 | 11.5 | 0.0 | 3.6 | 0.0 | 3.6 | 0.1 | 6.7 | 0.0 | 0.97 | 0 | 4 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 2250 | 24.6 | 0.4 | 0.4 | 0.1 | 0.9 | 0.0 | 0.1 | 0.5 | 16.8 | 0.0 | 1.6 | 0.0 | 3.8 | 0.1 | 6.9 | 0.0 | 0.97 | 0 | 3 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 2250 | 33.4 | 0.3 | 0.5 | 0.3 | 1.1 | 0.0 | 2.8 | 0.7 | 14.6 | 5.9 | 3.4 | 0.0 | 3.7 | 0.1 | 10.8 | 0.0 | 0.96 | 0 | 142 | 20 | 0 | 0 | 900 |

### The blocks that took longer than they last

| scenario | blocks over | their mean % | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest | within those: fading voices | within those: waits | restarts in them | frames at once, each | most in one block | longest on them ms | tiles' frames here, each | tiles' frames here for no room | blocks with the frames taken back |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | - |
| the others | 4 | 113.2 | 0.4 | 0.3 | 0.0 | 1.1 | 0.0 | 0.0 | 0.0 | 92.8 | 0.0 | 10.3 | 0.0 | 8.2 | 0.1 | 49.5 | 0.0 | 0 | 0.0 | 0 | 0.0 | 0.00 | 0 | 0 |
| the grains' reach | 3 | 143.1 | 0.0 | 0.3 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 | 134.1 | 0.0 | 5.3 | 0.0 | 3.3 | 0.1 | 105.9 | 0.0 | 0 | 0.0 | 0 | 0.0 | 0.00 | 0 | 0 |
| the modulators | 31 | 124.5 | 0.1 | 0.4 | 0.0 | 0.8 | 0.0 | 0.0 | 0.0 | 116.7 | 0.0 | 4.6 | 0.0 | 1.8 | 0.1 | 63.0 | 0.0 | 0 | 0.0 | 0 | 0.0 | 0.00 | 0 | 0 |
| effects, glitches, density | 0 | - |
| the rest | 0 | - |
| the others, less the grains' reach | 0 | - |
| the others, less the modulators | 0 | - |
| the others, less effects, glitches, density | 33 | 116.9 | 0.4 | 0.8 | 5.1 | 1.9 | 0.0 | 17.8 | 0.0 | 37.3 | 42.4 | 3.9 | 0.0 | 7.2 | 0.3 | 27.8 | 0.0 | 1 | 0.0 | 0 | 0.0 | 0.54 | 0 | 32 |

### The blocks over, by their largest share

| scenario | blocks over | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 4 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 0 | 0 | 0 |
| the grains' reach | 3 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 3 | 0 | 0 | 0 | 0 | 0 |
| the modulators | 31 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 31 | 0 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 33 | 0 | 0 | 0 | 0 | 0 | 6 | 0 | 13 | 14 | 0 | 0 | 0 | 0 |

### The blocks that took over twice their length, by their largest share

| scenario | blocks over twice | setting | outside the engine | restarts' voices | changes | frames at once | frames ahead here | new fills | grains | tiles' frames here | voices' rest | help | the room | engine's rest |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the grains' reach | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 0 |
| the modulators | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 0 |
| effects, glitches, density | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the rest | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the grains' reach | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less the modulators | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| the others, less effects, glitches, density | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
