# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `pairs`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:30:59pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.7 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS.
- Nothing moving, one note, 4 s each, shape 0.5: the prism with one other part of the base, then the three parts `parts` found to weigh (prism, crush, density 4) in and out together.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | defaults | 0.5 | 1 | 3.77 | 7.6 | 26.1 | 0 | 0.7 | 0.00 | 0.0 | 0 | 0 | 0.3 | -20.4 | 0 |
| (nothing moving) | 0 | still | only prism | 0.5 | 1 | 13.60 | 21.6 | 28.8 | 0 | 0.5 | 0.00 | 0.0 | 0 | 0 | 0.3 | -22.2 | 0 |
| (nothing moving) | 0 | still | prism + density 4 | 0.5 | 1 | 25.24 | 36.0 | 43.2 | 0 | 0.5 | 0.00 | 0.0 | 0 | 0 | - | -21.7 | 0 |
| (nothing moving) | 0 | still | prism + place | 0.5 | 1 | 14.88 | 23.2 | 28.3 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -27.0 | 0 |
| (nothing moving) | 0 | still | prism + motion | 0.5 | 1 | 22.94 | 31.9 | 45.3 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -26.0 | 0 |
| (nothing moving) | 0 | still | prism + doppler | 0.5 | 1 | 14.09 | 22.6 | 27.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -21.9 | 0 |
| (nothing moving) | 0 | still | prism + stretch | 0.5 | 1 | 13.12 | 20.2 | 28.0 | 0 | 0.4 | 0.00 | 0.0 | 0 | 0 | 0.3 | -21.6 | 0 |
| (nothing moving) | 0 | still | prism + strip | 0.5 | 1 | 13.44 | 18.7 | 23.0 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.4 | -22.5 | 0 |
| (nothing moving) | 0 | still | prism + excite | 0.5 | 1 | 13.60 | 23.4 | 49.4 | 0 | 0.3 | 0.00 | 0.0 | 0 | 0 | - | -20.3 | 0 |
| (nothing moving) | 0 | still | prism + disperse | 0.5 | 1 | 13.82 | 21.5 | 24.3 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -21.6 | 0 |
| (nothing moving) | 0 | still | prism + ratchet | 0.5 | 1 | 20.21 | 36.9 | 45.4 | 0 | 0.4 | 0.00 | 0.0 | 0 | 0 | - | -20.2 | 0 |
| (nothing moving) | 0 | still | prism + crush | 0.5 | 1 | 28.76 | 47.8 | 59.1 | 0 | 0.4 | 0.00 | 0.0 | 0 | 0 | - | -21.8 | 0 |
| (nothing moving) | 0 | still | prism + zip | 0.5 | 1 | 33.48 | 67.4 | 85.2 | 0 | 0.5 | 0.00 | 0.0 | 0 | 0 | - | -21.9 | 0 |
| (nothing moving) | 0 | still | prism + jump | 0.5 | 1 | 14.79 | 22.7 | 27.5 | 0 | 0.3 | 0.00 | 0.0 | 0 | 0 | - | -22.0 | 0 |
| (nothing moving) | 0 | still | prism + well | 0.5 | 1 | 18.48 | 27.5 | 31.0 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -21.7 | 0 |
| (nothing moving) | 0 | still | prism + fog | 0.5 | 1 | 17.76 | 25.7 | 64.0 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.4 | -21.4 | 0 |
| (nothing moving) | 0 | still | prism + strings | 0.5 | 1 | 17.60 | 26.6 | 28.2 | 0 | 0.5 | 0.00 | 0.0 | 0 | 0 | - | -21.6 | 0 |
| (nothing moving) | 0 | still | prism + glass | 0.5 | 1 | 16.19 | 25.2 | 29.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -21.5 | 0 |
| (nothing moving) | 0 | still | prism + crush + density 4 | 0.5 | 1 | 60.55 | 76.7 | 87.5 | 0 | 0.5 | 0.00 | 0.0 | 0 | 0 | 0.4 | -22.0 | 0 |
| (nothing moving) | 0 | still | all but prism, crush | 0.5 | 1 | 28.31 | 38.6 | 48.3 | 0 | 0.4 | 0.00 | 0.0 | 0 | 0 | 0.2 | -24.0 | 0 |
| (nothing moving) | 0 | still | all but prism, density 4 | 0.5 | 1 | 26.76 | 39.5 | 48.4 | 0 | 0.4 | 0.00 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| (nothing moving) | 0 | still | all but crush, density 4 | 0.5 | 1 | 83.96 | 204.4 | 227.1 | 94 | 6.8 | 0.00 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| (nothing moving) | 0 | still | all but prism, crush, density 4 | 0.5 | 1 | 16.29 | 24.1 | 29.6 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -24.0 | 0 |
| (nothing moving) | 0 | still | all on | 0.5 | 1 | 230.86 | 362.8 | 382.2 | 750 | 5227.7 | 0.00 | 0.0 | 0 | 0 | - | -23.9 | 0 |
