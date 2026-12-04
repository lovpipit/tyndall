# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `base`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:16:45pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.6 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS.
- The first rows: nothing moving, from the defaults and from everything switched on, one note held; then four notes. The last: no note at all and every automatable parameter moving a little every block (the parameters' own cost: `setting %` is the part spent handing them over).

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | defaults | 0.3 | 1 | 3.03 | 6.9 | 11.9 | 0 | 14.4 | 0.00 | 0.0 | 0 | 0 | 0.5 | -20.3 | 0 |
| (nothing moving) | 0 | still | defaults | 0.5 | 1 | 5.75 | 11.6 | 16.2 | 0 | 14.6 | 0.00 | 0.0 | 0 | 0 | 0.6 | -20.1 | 0 |
| (nothing moving) | 0 | still | defaults | 0.8 | 1 | 1.22 | 12.1 | 16.9 | 0 | 14.9 | 0.00 | 0.0 | 0 | 0 | 0.9 | -19.9 | 0 |
| (nothing moving) | 0 | still | all on | 0.3 | 1 | 159.48 | 179.3 | 279.5 | 1875 | 5945.7 | 0.00 | 0.0 | 0 | 0 | 0.7 | -22.1 | 0 |
| (nothing moving) | 0 | still | all on | 0.5 | 1 | 225.89 | 356.5 | 367.1 | 1875 | 12583.8 | 0.00 | 0.0 | 0 | 1 | 6.3 | -23.7 | 0 |
| (nothing moving) | 0 | still | all on | 0.8 | 1 | 17.56 | 142.3 | 166.2 | 232 | 15.3 | 0.00 | 0.0 | 0 | 1 | 6.9 | -23.3 | 0 |
| (nothing moving) | 0 | still | all on | 0.5 | 4 | 227.80 | 360.8 | 424.2 | 1875 | 12778.4 | 0.00 | 0.0 | 0 | 0 | - | -24.8 | 0 |
| every parameter, no note | 860 | a little every block | all on | 0.5 | 0 | 4.58 | 11.7 | 15.7 | 0 | 13.9 | 2.07 | 0.0 | 27 | 0 | - | -55.2 | 90.9333 |
