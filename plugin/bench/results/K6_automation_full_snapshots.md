# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `snapshots`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 10:12:27pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.6 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- 36 times: every parameter of `both` (842, the shape among them: the `shape` column is where it started) given a random value over its whole range, then nothing moves; one note, 3 s. What settings cost by themselves.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| snapshot 1 | 842 | random values, held | all on | 0.5 | 1 | 36.20 | 48.3 | 53.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -83.9 | 69.395 | 0 | 0 | 44 |
| snapshot 2 | 842 | random values, held | all on | 0.5 | 1 | 31.74 | 43.0 | 52.1 | 0 | 0.1 | 0.00 | 5.3 | 0 | 0 | - | -80.6 | 19.395 | 16 | 0 | 117 |
| snapshot 3 | 842 | random values, held | all on | 0.5 | 1 | 14.32 | 17.0 | 19.0 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -68.3 | 0 | 0 | 0 | 667 |
| snapshot 4 | 842 | random values, held | all on | 0.5 | 1 | 15.25 | 20.7 | 22.7 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -80.3 | 21.8861 | 0 | 0 | 91 |
| snapshot 5 | 842 | random values, held | all on | 0.5 | 1 | 9.17 | 27.5 | 29.6 | 0 | 0.0 | 0.00 | 3.3 | 0 | 0 | - | -114.6 | 100 | 10 | 0 | 92 |
| snapshot 6 | 842 | random values, held | all on | 0.5 | 1 | 1.21 | 2.8 | 3.4 | 0 | 0.0 | 0.00 | 5.7 | 0 | 0 | - | -93.0 | 98.5765 | 0 | 0 | 0 |
| snapshot 7 | 842 | random values, held | all on | 0.5 | 1 | 27.49 | 36.0 | 44.8 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -72.1 | 1.06762 | 0 | 0 | 7 |
| snapshot 8 | 842 | random values, held | all on | 0.5 | 1 | 31.26 | 46.5 | 55.2 | 0 | 0.1 | 0.00 | 23.4 | 0 | 0 | - | -147.9 | 100 | 70 | 0 | 1547 |
| snapshot 9 | 842 | random values, held | all on | 0.5 | 1 | 5.59 | 8.4 | 12.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -75.5 | 2.4911 | 0 | 0 | 0 |
| snapshot 10 | 842 | random values, held | all on | 0.5 | 1 | 5.85 | 10.6 | 15.1 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -92.4 | 93.5943 | 0 | 0 | 7 |
| snapshot 11 | 842 | random values, held | all on | 0.5 | 1 | 0.89 | 1.8 | 2.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -200.0 | 100 | 0 | 0 | 0 |
| snapshot 12 | 842 | random values, held | all on | 0.5 | 1 | 1.90 | 4.2 | 4.9 | 0 | 0.0 | 0.00 | 2.0 | 0 | 0 | - | -83.3 | 56.9395 | 0 | 0 | 0 |
| snapshot 13 | 842 | random values, held | all on | 0.5 | 1 | 6.86 | 9.0 | 11.2 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.0 | -200.0 | 100 | 0 | 0 | 5 |
| snapshot 14 | 842 | random values, held | all on | 0.5 | 1 | 8.39 | 12.2 | 14.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -115.6 | 100 | 0 | 0 | 1 |
| snapshot 15 | 842 | random values, held | all on | 0.5 | 1 | 0.58 | 1.3 | 2.5 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -200.0 | 100 | 0 | 0 | 0 |
| snapshot 16 | 842 | random values, held | all on | 0.5 | 1 | 1.69 | 2.7 | 6.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -76.9 | 3.20285 | 0 | 0 | 0 |
| snapshot 17 | 842 | random values, held | all on | 0.5 | 1 | 6.18 | 8.9 | 11.9 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -89.4 | 97.6868 | 0 | 0 | 11 |
| snapshot 18 | 842 | random values, held | all on | 0.5 | 1 | 32.24 | 48.2 | 63.1 | 0 | 0.0 | 0.00 | 5.3 | 0 | 0 | - | -29.0 | 0 | 16 | 0 | 109 |
| snapshot 19 | 842 | random values, held | all on | 0.5 | 1 | 12.34 | 16.1 | 19.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -117.1 | 100 | 0 | 0 | 26 |
| snapshot 20 | 842 | random values, held | all on | 0.5 | 1 | 14.40 | 77.7 | 98.8 | 0 | 0.1 | 0.00 | 6.3 | 0 | 0 | 0.1 | -200.0 | 100 | 9 | 0 | 3 |
| snapshot 21 | 842 | random values, held | all on | 0.5 | 1 | 2.50 | 4.4 | 6.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -149.6 | 100 | 0 | 0 | 0 |
| snapshot 22 | 842 | random values, held | all on | 0.5 | 1 | 11.14 | 21.8 | 89.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -133.6 | 100 | 0 | 0 | 81 |
| snapshot 23 | 842 | random values, held | all on | 0.5 | 1 | 0.84 | 1.4 | 1.8 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -104.4 | 100 | 0 | 0 | 0 |
| snapshot 24 | 842 | random values, held | all on | 0.5 | 1 | 5.68 | 9.8 | 10.4 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -58.9 | 0 | 0 | 0 | 0 |
| snapshot 25 | 842 | random values, held | all on | 0.5 | 1 | 0.96 | 1.6 | 5.8 | 0 | 0.0 | 0.00 | 0.3 | 0 | 0 | - | -91.9 | 96.0854 | 0 | 0 | 0 |
| snapshot 26 | 842 | random values, held | all on | 0.5 | 1 | 1.92 | 3.5 | 4.5 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -39.4 | 0 | 0 | 0 | 0 |
| snapshot 27 | 842 | random values, held | all on | 0.5 | 1 | 4.78 | 8.2 | 10.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -67.1 | 15.4804 | 0 | 0 | 1 |
| snapshot 28 | 842 | random values, held | all on | 0.5 | 1 | 5.64 | 11.9 | 31.6 | 0 | 0.0 | 0.00 | 1.0 | 0 | 0 | - | -200.0 | 100 | 3 | 0 | 45 |
| snapshot 29 | 842 | random values, held | all on | 0.5 | 1 | 10.75 | 77.3 | 84.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -113.0 | 100 | 0 | 0 | 113 |
| snapshot 30 | 842 | random values, held | all on | 0.5 | 1 | 12.94 | 28.7 | 43.6 | 0 | 0.0 | 0.00 | 2.3 | 0 | 0 | - | -186.7 | 100 | 7 | 0 | 42 |
| snapshot 31 | 842 | random values, held | all on | 0.5 | 1 | 31.56 | 42.1 | 45.0 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -106.4 | 100 | 0 | 0 | 722 |
| snapshot 32 | 842 | random values, held | all on | 0.5 | 1 | 0.82 | 1.8 | 2.1 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -200.0 | 100 | 0 | 0 | 0 |
| snapshot 33 | 842 | random values, held | all on | 0.5 | 1 | 1.26 | 2.1 | 6.5 | 0 | 0.1 | 0.00 | 0.3 | 0 | 0 | - | -149.4 | 100 | 0 | 0 | 0 |
| snapshot 34 | 842 | random values, held | all on | 0.5 | 1 | 1.26 | 2.1 | 2.8 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -68.0 | 0 | 0 | 0 | 0 |
| snapshot 35 | 842 | random values, held | all on | 0.5 | 1 | 13.14 | 16.6 | 18.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -121.2 | 100 | 0 | 0 | 750 |
| snapshot 36 | 842 | random values, held | all on | 0.5 | 1 | 0.52 | 1.1 | 1.5 | 0 | 0.0 | 0.00 | 0.3 | 0 | 0 | - | -200.0 | 100 | 0 | 0 | 0 |
