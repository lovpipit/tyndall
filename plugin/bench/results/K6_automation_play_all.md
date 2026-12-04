# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `all`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 10:06:24pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.5 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- Together, 12 s each, every parameter at its own instants. `the restarting ones` (78 parameters; a change started the note again in `each` or `again`): beatJump, shape, position, layerRandomOffset, layerRandomSpeed, layerRandomSpray, layer*Offset, layer*Speed, layer*Freeze, layer*Spray, layer*Volume, layer*Mute, layer*Solo.
- `the others`: 764 parameters. `both`: the two sets. `every automatable parameter`: those, with the 16 that have a new instrument built (layer*PrismOn) and Quality and Low latency.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.3 | 1 | 10.62 | 15.3 | 18.2 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -22.4 | 0 | 0 | 0 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.3 | 1 | 18.35 | 104.7 | 479.9 | 25 | 20.3 | 0.33 | 14.0 | 0 | 1 | 2.0 | -25.3 | 5.42222 | 163 | 1 | 1507 |
| the restarting ones | 78 | 8 Hz steps, each at its own time | all on, less | 0.3 | 1 | 12.71 | 35.2 | 63.1 | 0 | 0.0 | 0.06 | 10.7 | 0 | 0 | - | -31.0 | 0 | 101 | 0 | 1478 |
| both | 842 | 8 Hz steps, each at its own time | all on, less | 0.3 | 1 | 15.00 | 71.5 | 421.2 | 15 | 17.1 | 0.35 | 9.4 | 0 | 0 | - | -32.4 | 28.2667 | 80 | 0 | 1732 |
| the others | 764 | a little every block | all on, less | 0.3 | 1 | 28.29 | 164.5 | 972.8 | 61 | 56.0 | 1.89 | 15.2 | 0 | 2 | 2.2 | -12.5 | 0 | 169 | 2 | 6463 |
| the restarting ones | 78 | a little every block | all on, less | 0.3 | 1 | 19.28 | 62.0 | 91.6 | 0 | 0.1 | 0.21 | 10.6 | 0 | 0 | - | -23.8 | 0 | 113 | 0 | 649 |
| both | 842 | a little every block | all on, less | 0.3 | 1 | 13.52 | 68.4 | 319.6 | 12 | 11.7 | 1.90 | 8.8 | 0 | 1 | 3.1 | -17.7 | 0.622222 | 61 | 1 | 229 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 18.36 | 52.5 | 75.4 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.9 | 0 | 0 | 0 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 35.98 | 202.6 | 555.0 | 79 | 24.3 | 0.35 | 5.9 | 0 | 1 | - | -4.2 | 14.2222 | 62 | 1 | 3327 |
| the restarting ones | 78 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 15.24 | 46.0 | 83.2 | 0 | 0.0 | 0.06 | 11.5 | 0 | 0 | - | -30.7 | 0 | 108 | 0 | 1658 |
| both | 842 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 16.84 | 82.2 | 321.8 | 15 | 11.8 | 0.36 | 8.2 | 0 | 0 | - | -42.1 | 38.7111 | 58 | 0 | 2251 |
| the others | 764 | a little every block | all on, less | 0.5 | 1 | 30.86 | 129.3 | 631.8 | 43 | 32.1 | 1.92 | 6.8 | 0 | 1 | - | -17.0 | 0 | 61 | 1 | 1751 |
| the restarting ones | 78 | a little every block | all on, less | 0.5 | 1 | 19.09 | 63.3 | 105.3 | 2 | 0.3 | 0.22 | 21.3 | 0 | 0 | - | -27.5 | 0 | 256 | 0 | 1133 |
| both | 842 | a little every block | all on, less | 0.5 | 1 | 21.07 | 116.5 | 481.7 | 35 | 37.9 | 1.96 | 5.6 | 0 | 0 | - | -33.0 | 5.28889 | 16 | 0 | 1150 |
| (nothing moving) | 0 | still | all on, less | 0.8 | 1 | 7.40 | 49.0 | 64.8 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.0 | 0 | 0 | 0 | 0 |
| the others | 764 | 8 Hz steps, each at its own time | all on, less | 0.8 | 1 | 18.58 | 87.0 | 544.3 | 7 | 23.7 | 0.34 | 5.2 | 0 | 0 | - | -25.5 | 12.9778 | 10 | 0 | 120 |
| the restarting ones | 78 | 8 Hz steps, each at its own time | all on, less | 0.8 | 1 | 14.55 | 46.1 | 76.5 | 0 | 0.1 | 0.07 | 10.2 | 0 | 0 | - | -31.1 | 0 | 87 | 0 | 1504 |
| both | 842 | 8 Hz steps, each at its own time | all on, less | 0.8 | 1 | 14.76 | 72.5 | 531.1 | 14 | 23.0 | 0.37 | 10.0 | 0 | 0 | - | -33.2 | 29.6444 | 90 | 0 | 1166 |
| the others | 764 | a little every block | all on, less | 0.8 | 1 | 7.80 | 18.1 | 75.3 | 0 | 0.0 | 1.81 | 5.8 | 0 | 0 | - | -32.1 | 5.46667 | 10 | 0 | 14 |
| the restarting ones | 78 | a little every block | all on, less | 0.8 | 1 | 4.48 | 16.5 | 46.8 | 0 | 0.0 | 0.27 | 5.6 | 0 | 0 | - | -23.6 | 0 | 1 | 0 | 24 |
| both | 842 | a little every block | all on, less | 0.8 | 1 | 20.88 | 111.5 | 336.6 | 35 | 12.6 | 2.28 | 8.8 | 0 | 1 | - | -22.1 | 17.2889 | 71 | 1 | 354 |
| both | 842 | 2 Hz steps, each at its own time | all on, less | 0.5 | 1 | 7.39 | 37.7 | 70.8 | 0 | 0.0 | 0.15 | 7.6 | 0 | 0 | - | -33.9 | 45.8222 | 41 | 0 | 372 |
| both | 842 | 30 Hz steps, each at its own time | all on, less | 0.5 | 1 | 14.46 | 79.4 | 617.5 | 15 | 27.6 | 1.02 | 7.8 | 0 | 0 | - | -28.7 | 12.5778 | 50 | 0 | 1883 |
| both | 842 | 8 Hz steps, each at its own time | all on, less | 0.5 | 4 | 15.86 | 71.2 | 471.3 | 12 | 19.8 | 0.39 | 9.6 | 0 | 0 | - | -33.8 | 25.5111 | 82 | 0 | 2391 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 4 | 13.21 | 19.4 | 22.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -25.4 | 0 | 0 | 0 | 0 |
| every automatable parameter | 860 | 8 Hz steps, each at its own time | all on, less | 0.5 | 1 | 3.65 | 35.5 | 197.7 | 3 | 5.2 | 0.47 | 1.6 | 107 | 0 | - | -44.4 | 85.3333 | 16 | 0 | 171 |
