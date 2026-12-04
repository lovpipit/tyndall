# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `again`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:54:59pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.6 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less`: everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- Slice 1 of 2 of the 28 groups `each` found costly (the note started again, an instrument built anew, the mean more than 2 points or the 99th percentile more than 6 points over nothing moving: 15.24 % / 21.3 %): at shapes 0.3 and 0.8 (8 Hz steps), and at 0.5 moving a little (up to 2 % of the range) every block. Last: nothing moving, by shape.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| matchLevels | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.26 | 18.5 | 22.9 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -22.8 | 0 | 0 | 0 | 0 |
| matchLevels | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 2.85 | 5.8 | 6.6 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 | 0 | 0 | 0 |
| matchLevels | 1 | a little every block | all on, less | 0.5 | 1 | 15.69 | 21.7 | 23.7 | 0 | 0.0 | 0.02 | 0.0 | 0 | 0 | 0.2 | -23.6 | 0 | 0 | 0 | 0 |
| gainA | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 12.61 | 17.3 | 19.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -21.9 | 0 | 0 | 0 | 0 |
| gainA | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 2.89 | 5.9 | 6.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 | 0 | 0 | 0 |
| gainA | 1 | a little every block | all on, less | 0.5 | 1 | 16.02 | 21.8 | 28.4 | 0 | 0.1 | 0.04 | 0.0 | 0 | 0 | 0.2 | -23.9 | 0 | 0 | 0 | 0 |
| randomAmount | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.00 | 27.4 | 68.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.6 | 0 | 0 | 0 | 0 |
| randomAmount | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.03 | 5.8 | 7.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 | 0 | 0 | 0 |
| randomAmount | 1 | a little every block | all on, less | 0.5 | 1 | 16.36 | 23.0 | 25.5 | 0 | 0.0 | 0.05 | 0.0 | 0 | 0 | - | -23.5 | 0 | 0 | 0 | 0 |
| fixedSeed | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.34 | 20.4 | 28.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.2 | 0 | 0 | 0 | 0 |
| fixedSeed | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.52 | 6.9 | 8.7 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 | 0 | 0 | 0 |
| fixedSeed | 1 | a little every block | all on, less | 0.5 | 1 | 18.73 | 27.9 | 35.4 | 0 | 0.0 | 0.04 | 0.0 | 0 | 0 | - | -23.9 | 0 | 0 | 0 | 0 |
| onsetRandom | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 15.23 | 23.0 | 28.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.3 | 0 | 0 | 0 | 2 |
| onsetRandom | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.40 | 6.6 | 7.7 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.1 | 0 | 0 | 0 | 0 |
| onsetRandom | 1 | a little every block | all on, less | 0.5 | 1 | 18.74 | 27.8 | 34.2 | 0 | 0.0 | 0.06 | 0.0 | 0 | 0 | - | -23.3 | 0 | 0 | 0 | 0 |
| width | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.61 | 18.7 | 20.7 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -21.9 | 0 | 0 | 0 | 0 |
| width | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 2.64 | 5.5 | 6.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.7 | 0 | 0 | 0 | 0 |
| width | 1 | a little every block | all on, less | 0.5 | 1 | 16.52 | 21.2 | 23.8 | 0 | 0.0 | 0.04 | 0.0 | 0 | 0 | - | -24.2 | 0 | 0 | 0 | 0 |
| speedSync | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.90 | 18.7 | 62.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 | 0 | 0 | 61 |
| speedSync | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.08 | 5.8 | 6.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 | 0 | 0 | 0 |
| speedSync | 1 | a little every block | all on, less | 0.5 | 1 | 17.30 | 22.6 | 229.2 | 1 | 6.9 | 0.02 | 0.0 | 0 | 0 | 0.4 | -24.0 | 0 | 0 | 0 | 29 |
| beatJump | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 14.01 | 20.3 | 23.9 | 0 | 0.0 | 0.01 | 0.2 | 0 | 0 | - | -23.1 | 0 | 1 | 0 | 4 |
| beatJump | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.21 | 7.2 | 12.1 | 0 | 0.1 | 0.01 | 0.2 | 0 | 0 | - | -22.8 | 0 | 0 | 0 | 0 |
| beatJump | 1 | a little every block | all on, less | 0.5 | 1 | 18.45 | 27.9 | 31.6 | 0 | 0.0 | 0.04 | 0.0 | 0 | 0 | - | -23.7 | 0 | 0 | 0 | 0 |
| shape | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 15.57 | 37.4 | 47.3 | 0 | 0.0 | 0.01 | 7.0 | 0 | 0 | 0.8 | -22.5 | 0 | 19 | 0 | 49 |
| shape | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 13.00 | 36.7 | 48.4 | 0 | 0.1 | 0.01 | 7.0 | 0 | 0 | - | -22.5 | 0 | 16 | 0 | 51 |
| shape | 1 | a little every block | all on, less | 0.5 | 1 | 15.46 | 31.7 | 43.0 | 0 | 0.1 | 0.07 | 21.8 | 0 | 0 | - | -23.7 | 0 | 87 | 0 | 221 |
| position | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.04 | 26.3 | 36.9 | 0 | 0.0 | 0.01 | 8.0 | 0 | 0 | - | -25.2 | 0 | 32 | 0 | 63 |
| position | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.80 | 7.2 | 8.4 | 0 | 0.1 | 0.01 | 5.8 | 0 | 0 | - | -23.7 | 0 | 0 | 0 | 0 |
| position | 1 | a little every block | all on, less | 0.5 | 1 | 30.60 | 48.1 | 62.5 | 0 | 0.1 | 0.06 | 5.8 | 0 | 0 | - | -24.5 | 0 | 22 | 0 | 43 |
| speed | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.36 | 22.1 | 45.8 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -22.3 | 0 | 0 | 0 | 17 |
| speed | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.03 | 5.4 | 7.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.5 | 0 | 0 | 0 | 0 |
| speed | 1 | a little every block | all on, less | 0.5 | 1 | 17.85 | 26.3 | 49.5 | 0 | 0.0 | 0.05 | 0.0 | 0 | 0 | - | -23.7 | 0 | 0 | 0 | 0 |
| spray | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 15.06 | 35.5 | 75.6 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.1 | 0 | 0 | 0 | 0 |
| spray | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.07 | 5.5 | 7.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.9 | 0 | 0 | 0 | 0 |
| spray | 1 | a little every block | all on, less | 0.5 | 1 | 17.84 | 25.8 | 31.0 | 0 | 0.1 | 0.06 | 0.0 | 0 | 0 | - | -23.8 | 0 | 0 | 0 | 0 |
| grainLength | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 12.16 | 26.3 | 111.6 | 1 | 0.6 | 0.01 | 0.0 | 0 | 0 | - | -24.5 | 0 | 0 | 0 | 0 |
| grainLength | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 3.08 | 5.5 | 6.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 | 0 | 0 | 0 |
| grainLength | 1 | a little every block | all on, less | 0.5 | 1 | 34.85 | 49.7 | 54.6 | 0 | 0.1 | 0.05 | 0.0 | 0 | 0 | - | -22.4 | 0 | 0 | 0 | 0 |
| snap | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 13.20 | 17.7 | 22.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -22.2 | 0 | 0 | 0 | 0 |
| snap | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 2.91 | 5.1 | 8.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -25.5 | 0 | 0 | 0 | 0 |
| snap | 1 | a little every block | all on, less | 0.5 | 1 | 16.60 | 21.1 | 24.6 | 0 | 0.1 | 0.03 | 0.0 | 0 | 0 | - | -24.6 | 0 | 0 | 0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.3 | 1 | 13.42 | 17.7 | 22.1 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -22.1 | 0 | 0 | 0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 16.04 | 20.3 | 24.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.7 | 0 | 0 | 0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.8 | 1 | 2.83 | 4.9 | 6.3 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.9 | 0 | 0 | 0 | 0 |
