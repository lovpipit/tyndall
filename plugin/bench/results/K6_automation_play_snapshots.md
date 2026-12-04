# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `snapshots`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 10:09:22pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.7 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- 36 times: every parameter of `both` (842, the shape among them: the `shape` column is where it started) given a random value over its whole range, then nothing moves; one note, 3 s. What settings cost by themselves.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| snapshot 1 | 842 | random values, held | all on, less | 0.5 | 1 | 21.74 | 30.0 | 35.2 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -102.2 | 100 | 0 | 0 | 39 |
| snapshot 2 | 842 | random values, held | all on, less | 0.5 | 1 | 19.15 | 35.2 | 39.1 | 0 | 0.0 | 0.00 | 5.3 | 0 | 0 | - | -77.4 | 0 | 16 | 0 | 50 |
| snapshot 3 | 842 | random values, held | all on, less | 0.5 | 1 | 11.10 | 16.3 | 16.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -44.5 | 0 | 0 | 0 | 419 |
| snapshot 4 | 842 | random values, held | all on, less | 0.5 | 1 | 9.33 | 13.0 | 14.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -63.8 | 0 | 0 | 0 | 37 |
| snapshot 5 | 842 | random values, held | all on, less | 0.5 | 1 | 7.52 | 13.7 | 16.9 | 0 | 0.0 | 0.00 | 3.0 | 0 | 0 | - | -103.0 | 100 | 9 | 0 | 51 |
| snapshot 6 | 842 | random values, held | all on, less | 0.5 | 1 | 2.73 | 4.9 | 7.8 | 0 | 0.0 | 0.00 | 5.3 | 0 | 0 | 0.3 | -80.9 | 0 | 0 | 0 | 0 |
| snapshot 7 | 842 | random values, held | all on, less | 0.5 | 1 | 14.77 | 22.2 | 24.6 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -67.5 | 0 | 0 | 0 | 11 |
| snapshot 8 | 842 | random values, held | all on, less | 0.5 | 1 | 19.53 | 41.0 | 52.3 | 0 | 0.0 | 0.00 | 23.4 | 0 | 0 | - | -105.0 | 100 | 70 | 0 | 1120 |
| snapshot 9 | 842 | random values, held | all on, less | 0.5 | 1 | 4.80 | 8.0 | 8.7 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -76.3 | 0 | 0 | 0 | 0 |
| snapshot 10 | 842 | random values, held | all on, less | 0.5 | 1 | 5.82 | 10.3 | 14.2 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -87.1 | 72.0641 | 0 | 0 | 5 |
| snapshot 11 | 842 | random values, held | all on, less | 0.5 | 1 | 2.10 | 3.8 | 5.7 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -84.9 | 11.032 | 0 | 0 | 0 |
| snapshot 12 | 842 | random values, held | all on, less | 0.5 | 1 | 3.33 | 7.0 | 7.9 | 0 | 0.0 | 0.00 | 2.0 | 0 | 0 | - | -52.9 | 0 | 0 | 0 | 0 |
| snapshot 13 | 842 | random values, held | all on, less | 0.5 | 1 | 4.63 | 7.2 | 8.2 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -84.9 | 61.7438 | 0 | 0 | 2 |
| snapshot 14 | 842 | random values, held | all on, less | 0.5 | 1 | 6.77 | 10.5 | 11.8 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -81.6 | 0.355872 | 0 | 0 | 2 |
| snapshot 15 | 842 | random values, held | all on, less | 0.5 | 1 | 1.88 | 4.1 | 8.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -79.1 | 0 | 0 | 0 | 0 |
| snapshot 16 | 842 | random values, held | all on, less | 0.5 | 1 | 2.63 | 4.7 | 5.2 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -47.8 | 0 | 0 | 0 | 0 |
| snapshot 17 | 842 | random values, held | all on, less | 0.5 | 1 | 4.49 | 7.5 | 8.4 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -84.3 | 55.3381 | 0 | 0 | 2 |
| snapshot 18 | 842 | random values, held | all on, less | 0.5 | 1 | 14.31 | 32.3 | 43.1 | 0 | 0.0 | 0.00 | 5.3 | 0 | 0 | - | -27.8 | 0 | 16 | 0 | 94 |
| snapshot 19 | 842 | random values, held | all on, less | 0.5 | 1 | 7.98 | 11.9 | 13.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -81.9 | 0 | 0 | 0 | 9 |
| snapshot 20 | 842 | random values, held | all on, less | 0.5 | 1 | 7.80 | 27.7 | 42.6 | 0 | 0.0 | 0.00 | 6.3 | 0 | 0 | - | -100.3 | 100 | 9 | 0 | 2 |
| snapshot 21 | 842 | random values, held | all on, less | 0.5 | 1 | 2.86 | 5.2 | 6.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -98.8 | 99.8221 | 0 | 0 | 0 |
| snapshot 22 | 842 | random values, held | all on, less | 0.5 | 1 | 6.92 | 11.6 | 24.7 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -68.6 | 0 | 0 | 0 | 51 |
| snapshot 23 | 842 | random values, held | all on, less | 0.5 | 1 | 2.20 | 4.4 | 4.8 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -100.2 | 99.1103 | 0 | 0 | 0 |
| snapshot 24 | 842 | random values, held | all on, less | 0.5 | 1 | 5.60 | 9.7 | 10.5 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -58.2 | 0 | 0 | 0 | 0 |
| snapshot 25 | 842 | random values, held | all on, less | 0.5 | 1 | 2.32 | 4.6 | 7.5 | 0 | 0.0 | 0.00 | 0.3 | 0 | 0 | - | -50.0 | 0 | 0 | 0 | 0 |
| snapshot 26 | 842 | random values, held | all on, less | 0.5 | 1 | 2.80 | 5.4 | 6.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -39.1 | 0 | 0 | 0 | 0 |
| snapshot 27 | 842 | random values, held | all on, less | 0.5 | 1 | 4.77 | 7.6 | 8.9 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -59.2 | 0 | 0 | 0 | 0 |
| snapshot 28 | 842 | random values, held | all on, less | 0.5 | 1 | 4.39 | 8.1 | 26.4 | 0 | 0.1 | 0.00 | 1.0 | 0 | 0 | - | -55.0 | 0 | 3 | 0 | 17 |
| snapshot 29 | 842 | random values, held | all on, less | 0.5 | 1 | 6.37 | 24.4 | 31.8 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -113.8 | 100 | 0 | 0 | 43 |
| snapshot 30 | 842 | random values, held | all on, less | 0.5 | 1 | 7.34 | 13.3 | 17.6 | 0 | 0.0 | 0.00 | 2.7 | 0 | 0 | - | -79.5 | 0 | 8 | 0 | 9 |
| snapshot 31 | 842 | random values, held | all on, less | 0.5 | 1 | 17.38 | 23.8 | 25.3 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -78.2 | 0 | 0 | 0 | 323 |
| snapshot 32 | 842 | random values, held | all on, less | 0.5 | 1 | 2.23 | 4.9 | 6.4 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -200.0 | 100 | 0 | 0 | 0 |
| snapshot 33 | 842 | random values, held | all on, less | 0.5 | 1 | 2.50 | 4.4 | 13.1 | 0 | 0.0 | 0.00 | 0.3 | 0 | 0 | - | -102.2 | 100 | 0 | 0 | 0 |
| snapshot 34 | 842 | random values, held | all on, less | 0.5 | 1 | 2.58 | 5.0 | 6.2 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -49.1 | 0 | 0 | 0 | 0 |
| snapshot 35 | 842 | random values, held | all on, less | 0.5 | 1 | 6.67 | 10.3 | 12.2 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -117.6 | 100 | 0 | 0 | 220 |
| snapshot 36 | 842 | random values, held | all on, less | 0.5 | 1 | 1.79 | 3.8 | 4.7 | 0 | 0.0 | 0.00 | 0.3 | 0 | 0 | - | -90.4 | 63.1673 | 0 | 0 | 0 |
