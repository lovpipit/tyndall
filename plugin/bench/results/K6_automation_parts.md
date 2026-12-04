# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `parts`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:26:25pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.9 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS.
- Nothing moving, one note, 4 s each: the base's parts one at a time. `only x`: the defaults with that part switched on (as in `all on`); `all but x`: everything on, that part back at its defaults.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | defaults | 0.3 | 1 | 2.00 | 3.8 | 4.8 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | all on | 0.3 | 1 | 163.36 | 200.6 | 207.0 | 750 | 2531.2 | 0.00 | 0.0 | 0 | 0 | 0.2 | -22.2 | 0 |
| (nothing moving) | 0 | still | defaults | 0.5 | 1 | 3.54 | 5.6 | 6.4 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.4 | 0 |
| (nothing moving) | 0 | still | all on | 0.5 | 1 | 232.77 | 371.1 | 381.3 | 750 | 5305.7 | 0.00 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| (nothing moving) | 0 | still | only density 4 | 0.3 | 1 | 3.11 | 6.7 | 12.5 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -20.5 | 0 |
| (nothing moving) | 0 | still | only density 4 | 0.5 | 1 | 6.11 | 10.7 | 13.7 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.2 | -20.0 | 0 |
| (nothing moving) | 0 | still | all but density 4 | 0.5 | 1 | 127.61 | 254.3 | 264.9 | 609 | 1106.7 | 0.00 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| (nothing moving) | 0 | still | only place | 0.3 | 1 | 2.24 | 5.1 | 9.3 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -26.0 | 0 |
| (nothing moving) | 0 | still | only place | 0.5 | 1 | 4.04 | 7.5 | 11.0 | 0 | 0.5 | 0.00 | 0.0 | 0 | 0 | 0.1 | -25.2 | 0 |
| (nothing moving) | 0 | still | all but place | 0.5 | 1 | 220.69 | 350.5 | 386.1 | 750 | 4822.2 | 0.00 | 0.0 | 0 | 0 | - | -22.7 | 0 |
| (nothing moving) | 0 | still | only motion | 0.3 | 1 | 3.41 | 6.7 | 16.2 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.0 | -24.9 | 0 |
| (nothing moving) | 0 | still | only motion | 0.5 | 1 | 6.49 | 13.1 | 19.7 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -25.2 | 0 |
| (nothing moving) | 0 | still | all but motion | 0.5 | 1 | 211.41 | 376.3 | 566.8 | 750 | 4452.4 | 0.00 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| (nothing moving) | 0 | still | only doppler | 0.3 | 1 | 2.01 | 3.7 | 4.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | only doppler | 0.5 | 1 | 3.61 | 6.0 | 7.5 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.2 | -20.1 | 0 |
| (nothing moving) | 0 | still | all but doppler | 0.5 | 1 | 229.45 | 371.8 | 429.4 | 750 | 5170.2 | 0.00 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| (nothing moving) | 0 | still | only stretch | 0.3 | 1 | 1.95 | 4.3 | 5.4 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -20.7 | 0 |
| (nothing moving) | 0 | still | only stretch | 0.5 | 1 | 3.50 | 5.7 | 9.0 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -20.3 | 0 |
| (nothing moving) | 0 | still | all but stretch | 0.5 | 1 | 236.20 | 379.5 | 405.6 | 750 | 5444.2 | 0.00 | 0.0 | 0 | 0 | - | -22.2 | 0 |
| (nothing moving) | 0 | still | only strip | 0.3 | 1 | 1.92 | 3.4 | 6.3 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | 0.1 | -21.9 | 0 |
| (nothing moving) | 0 | still | only strip | 0.5 | 1 | 3.64 | 8.4 | 12.5 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.2 | -21.9 | 0 |
| (nothing moving) | 0 | still | all but strip | 0.5 | 1 | 223.56 | 345.2 | 508.9 | 750 | 4937.1 | 0.00 | 0.0 | 0 | 0 | - | -23.0 | 0 |
| (nothing moving) | 0 | still | only excite | 0.3 | 1 | 1.91 | 4.5 | 12.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -19.1 | 0 |
| (nothing moving) | 0 | still | only excite | 0.5 | 1 | 3.59 | 8.6 | 11.4 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -19.1 | 0 |
| (nothing moving) | 0 | still | all but excite | 0.5 | 1 | 229.60 | 359.9 | 372.3 | 750 | 5180.7 | 0.00 | 0.0 | 0 | 0 | - | -25.3 | 0 |
| (nothing moving) | 0 | still | only disperse | 0.3 | 1 | 1.92 | 4.1 | 6.7 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.3 | 0 |
| (nothing moving) | 0 | still | only disperse | 0.5 | 1 | 3.79 | 5.9 | 7.5 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.2 | -20.4 | 0 |
| (nothing moving) | 0 | still | all but disperse | 0.5 | 1 | 238.22 | 377.5 | 416.6 | 750 | 5522.5 | 0.00 | 0.0 | 0 | 1 | 7.1 | -24.1 | 0 |
| (nothing moving) | 0 | still | only prism | 0.3 | 1 | 8.25 | 12.6 | 16.1 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -22.0 | 0 |
| (nothing moving) | 0 | still | only prism | 0.5 | 1 | 15.31 | 20.9 | 24.0 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -21.7 | 0 |
| (nothing moving) | 0 | still | all but prism | 0.5 | 1 | 50.51 | 70.1 | 74.5 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | 0.1 | -23.9 | 0 |
| (nothing moving) | 0 | still | only ratchet | 0.3 | 1 | 5.53 | 9.8 | 13.9 | 0 | 0.3 | 0.00 | 0.0 | 0 | 0 | - | -14.6 | 0 |
| (nothing moving) | 0 | still | only ratchet | 0.5 | 1 | 6.55 | 13.3 | 19.6 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -18.1 | 0 |
| (nothing moving) | 0 | still | all but ratchet | 0.5 | 1 | 192.06 | 326.3 | 345.3 | 750 | 3678.8 | 0.00 | 0.0 | 0 | 0 | - | -25.0 | 0 |
| (nothing moving) | 0 | still | only crush | 0.3 | 1 | 2.89 | 4.8 | 6.9 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.5 | 0 |
| (nothing moving) | 0 | still | only crush | 0.5 | 1 | 6.15 | 9.5 | 11.9 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -19.8 | 0 |
| (nothing moving) | 0 | still | all but crush | 0.5 | 1 | 131.50 | 255.6 | 271.4 | 680 | 1259.1 | 0.00 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| (nothing moving) | 0 | still | only zip | 0.3 | 1 | 5.51 | 10.1 | 16.4 | 0 | 0.3 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.4 | 0 |
| (nothing moving) | 0 | still | only zip | 0.5 | 1 | 8.18 | 13.5 | 22.5 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.2 | -20.1 | 0 |
| (nothing moving) | 0 | still | all but zip | 0.5 | 1 | 219.79 | 352.8 | 362.9 | 750 | 4788.5 | 0.00 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| (nothing moving) | 0 | still | only jump | 0.3 | 1 | 2.01 | 3.9 | 5.9 | 0 | 0.4 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.9 | 0 |
| (nothing moving) | 0 | still | only jump | 0.5 | 1 | 3.70 | 8.3 | 14.2 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.2 | -20.2 | 0 |
| (nothing moving) | 0 | still | all but jump | 0.5 | 1 | 218.51 | 348.3 | 365.0 | 750 | 4734.4 | 0.00 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| (nothing moving) | 0 | still | only well | 0.3 | 1 | 1.90 | 4.0 | 6.8 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | only well | 0.5 | 1 | 3.66 | 6.8 | 13.1 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | all but well | 0.5 | 1 | 230.50 | 360.8 | 394.2 | 750 | 5214.2 | 0.00 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| (nothing moving) | 0 | still | only fog | 0.3 | 1 | 2.01 | 3.6 | 4.8 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | only fog | 0.5 | 1 | 3.71 | 6.0 | 9.0 | 0 | 0.3 | 0.00 | 0.0 | 0 | 0 | 0.2 | -20.1 | 0 |
| (nothing moving) | 0 | still | all but fog | 0.5 | 1 | 226.05 | 356.7 | 393.6 | 750 | 5035.8 | 0.00 | 0.0 | 0 | 0 | - | -25.0 | 0 |
| (nothing moving) | 0 | still | only strings | 0.3 | 1 | 1.99 | 3.2 | 7.5 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | only strings | 0.5 | 1 | 3.42 | 5.6 | 8.6 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | 0.2 | -20.1 | 0 |
| (nothing moving) | 0 | still | all but strings | 0.5 | 1 | 226.35 | 352.4 | 365.3 | 750 | 5048.5 | 0.00 | 0.0 | 0 | 0 | - | -25.8 | 0 |
| (nothing moving) | 0 | still | only glass | 0.3 | 1 | 1.98 | 4.0 | 5.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | only glass | 0.5 | 1 | 3.66 | 6.1 | 7.9 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -20.1 | 0 |
| (nothing moving) | 0 | still | all but glass | 0.5 | 1 | 226.54 | 346.3 | 366.4 | 750 | 5055.8 | 0.00 | 0.0 | 0 | 0 | - | -23.7 | 0 |
