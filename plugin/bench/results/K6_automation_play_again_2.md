# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `again`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:59:27pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.6 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less`: everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.
- Slice 2 of 2 of the 28 groups `each` found costly (the note started again, an instrument built anew, the mean more than 2 points or the 99th percentile more than 6 points over nothing moving: 15.24 % / 21.3 %): at shapes 0.3 and 0.8 (8 Hz steps), and at 0.5 moving a little (up to 2 % of the range) every block. Last: nothing moving, by shape.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| layerRandomOffset | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 14.31 | 24.5 | 27.0 | 0 | 0.1 | 0.01 | 8.0 | 0 | 0 | - | -23.9 | 0 | 32 | 0 | 50 |
| layerRandomOffset | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 7.82 | 13.2 | 17.7 | 0 | 0.2 | 0.01 | 5.8 | 0 | 0 | - | -23.1 | 0 | 0 | 0 | 0 |
| layerRandomOffset | 1 | a little every block | all on, less | 0.5 | 1 | 31.02 | 42.7 | 50.1 | 0 | 0.1 | 0.03 | 5.5 | 0 | 0 | - | -23.3 | 0 | 22 | 0 | 40 |
| layerRandomSpeed | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 16.12 | 21.8 | 29.0 | 0 | 0.1 | 0.01 | 0.2 | 0 | 0 | 0.1 | -22.0 | 0 | 1 | 0 | 3 |
| layerRandomSpeed | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 5.71 | 9.6 | 13.2 | 0 | 0.1 | 0.01 | 0.2 | 0 | 0 | - | -23.0 | 0 | 0 | 0 | 0 |
| layerRandomSpeed | 1 | a little every block | all on, less | 0.5 | 1 | 21.19 | 35.4 | 44.7 | 0 | 0.0 | 0.03 | 0.2 | 0 | 0 | 0.2 | -24.5 | 0 | 1 | 0 | 1 |
| layerRandomSpray | 1 | 8 Hz steps | all on, less | 0.3 | 1 | 15.85 | 24.2 | 31.3 | 0 | 0.2 | 0.00 | 0.2 | 0 | 0 | - | -22.3 | 0 | 1 | 0 | 4 |
| layerRandomSpray | 1 | 8 Hz steps | all on, less | 0.8 | 1 | 5.66 | 8.6 | 15.7 | 0 | 0.2 | 0.01 | 0.2 | 0 | 0 | - | -23.3 | 0 | 0 | 0 | 0 |
| layerRandomSpray | 1 | a little every block | all on, less | 0.5 | 1 | 20.90 | 33.5 | 42.9 | 0 | 0.1 | 0.03 | 0.2 | 0 | 0 | - | -24.1 | 0 | 1 | 0 | 2 |
| layer*Offset | 8 | 8 Hz steps | all on, less | 0.3 | 1 | 14.25 | 24.6 | 28.2 | 0 | 0.2 | 0.01 | 8.0 | 0 | 0 | - | -24.2 | 0 | 32 | 0 | 57 |
| layer*Offset | 8 | 8 Hz steps | all on, less | 0.8 | 1 | 7.51 | 11.1 | 14.6 | 0 | 0.1 | 0.01 | 5.8 | 0 | 0 | - | -22.7 | 0 | 0 | 0 | 0 |
| layer*Offset | 8 | a little every block | all on, less | 0.5 | 1 | 31.44 | 44.2 | 51.1 | 0 | 0.3 | 0.06 | 5.8 | 0 | 0 | - | -23.4 | 0 | 22 | 0 | 54 |
| layer*Speed | 8 | 8 Hz steps | all on, less | 0.3 | 1 | 15.96 | 29.0 | 56.0 | 0 | 0.1 | 0.01 | 0.2 | 0 | 0 | - | -21.8 | 0 | 1 | 0 | 17 |
| layer*Speed | 8 | 8 Hz steps | all on, less | 0.8 | 1 | 5.92 | 10.2 | 17.1 | 0 | 0.0 | 0.01 | 0.5 | 0 | 0 | - | -23.7 | 0 | 0 | 0 | 0 |
| layer*Speed | 8 | a little every block | all on, less | 0.5 | 1 | 21.48 | 36.6 | 47.1 | 0 | 0.3 | 0.08 | 0.2 | 0 | 0 | - | -23.4 | 0 | 1 | 0 | 1 |
| layer*Freeze | 8 | 8 Hz steps | all on, less | 0.3 | 1 | 15.23 | 24.0 | 34.9 | 0 | 0.1 | 0.01 | 1.8 | 0 | 0 | - | -22.9 | 0 | 7 | 0 | 44 |
| layer*Freeze | 8 | 8 Hz steps | all on, less | 0.8 | 1 | 5.91 | 9.9 | 14.1 | 0 | 0.2 | 0.01 | 1.8 | 0 | 0 | - | -22.6 | 0 | 0 | 0 | 0 |
| layer*Freeze | 8 | a little every block | all on, less | 0.5 | 1 | 17.14 | 29.8 | 33.0 | 0 | 0.1 | 0.02 | 0.5 | 0 | 0 | - | -24.7 | 0 | 2 | 0 | 6 |
| layer*Spray | 8 | 8 Hz steps | all on, less | 0.3 | 1 | 16.42 | 36.4 | 62.8 | 0 | 0.0 | 0.01 | 0.2 | 0 | 0 | - | -22.4 | 0 | 1 | 0 | 1 |
| layer*Spray | 8 | 8 Hz steps | all on, less | 0.8 | 1 | 5.79 | 10.5 | 16.8 | 0 | 0.3 | 0.01 | 0.5 | 0 | 0 | - | -23.2 | 0 | 0 | 0 | 0 |
| layer*Spray | 8 | a little every block | all on, less | 0.5 | 1 | 21.65 | 36.2 | 49.2 | 0 | 0.2 | 0.08 | 0.2 | 0 | 0 | - | -23.9 | 0 | 1 | 0 | 1 |
| layer*Volume | 8 | 8 Hz steps | all on, less | 0.3 | 1 | 12.96 | 18.2 | 21.9 | 0 | 0.2 | 0.01 | 0.2 | 0 | 0 | - | -22.1 | 0 | 1 | 0 | 4 |
| layer*Volume | 8 | 8 Hz steps | all on, less | 0.8 | 1 | 3.19 | 5.8 | 7.3 | 0 | 0.2 | 0.01 | 0.2 | 0 | 0 | - | -23.0 | 0 | 0 | 0 | 0 |
| layer*Volume | 8 | a little every block | all on, less | 0.5 | 1 | 17.12 | 29.2 | 39.6 | 0 | 0.0 | 0.06 | 0.2 | 0 | 0 | - | -18.4 | 0 | 1 | 0 | 1 |
| layer*Mute | 16 | 8 Hz steps | all on, less | 0.3 | 1 | 12.99 | 18.1 | 21.2 | 0 | 0.0 | 0.01 | 0.2 | 0 | 0 | - | -26.0 | 0 | 1 | 0 | 2 |
| layer*Mute | 16 | 8 Hz steps | all on, less | 0.8 | 1 | 3.16 | 5.5 | 11.4 | 0 | 0.1 | 0.01 | 0.2 | 0 | 0 | - | -27.4 | 0 | 0 | 0 | 0 |
| layer*Mute | 16 | a little every block | all on, less | 0.5 | 1 | 16.24 | 28.0 | 31.6 | 0 | 0.1 | 0.03 | 0.2 | 0 | 0 | - | -23.8 | 0 | 1 | 0 | 1 |
| layer*Solo | 16 | 8 Hz steps | all on, less | 0.3 | 1 | 13.36 | 18.1 | 21.4 | 0 | 0.0 | 0.01 | 0.2 | 0 | 0 | - | -25.8 | 0 | 1 | 0 | 2 |
| layer*Solo | 16 | 8 Hz steps | all on, less | 0.8 | 1 | 2.64 | 5.3 | 6.7 | 0 | 0.1 | 0.01 | 0.2 | 0 | 0 | - | -26.6 | 0 | 0 | 0 | 0 |
| layer*Solo | 16 | a little every block | all on, less | 0.5 | 1 | 13.14 | 21.9 | 26.4 | 0 | 0.1 | 0.04 | 0.2 | 0 | 0 | - | -24.6 | 0 | 1 | 0 | 1 |
| layer*PrismOn | 16 | 8 Hz steps | all on, less | 0.3 | 1 | 4.56 | 18.2 | 27.7 | 0 | 0.1 | 0.01 | 3.5 | 32 | 0 | - | -27.0 | 56 | 14 | 0 | 22 |
| layer*PrismOn | 16 | 8 Hz steps | all on, less | 0.8 | 1 | 0.65 | 4.2 | 7.0 | 0 | 0.1 | 0.01 | 0.8 | 30 | 0 | - | -30.9 | 84.2667 | 0 | 0 | 0 |
| layer*PrismOn | 16 | a little every block | all on, less | 0.5 | 1 | 7.82 | 21.5 | 26.2 | 0 | 0.2 | 0.03 | 0.2 | 1 | 0 | 0.1 | -26.4 | 39.2 | 1 | 0 | 3 |
| layer*CrushOn | 16 | 8 Hz steps | all on, less | 0.3 | 1 | 11.79 | 15.8 | 18.5 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.5 | 0 | 0 | 0 | 0 |
| layer*CrushOn | 16 | 8 Hz steps | all on, less | 0.8 | 1 | 2.16 | 4.0 | 6.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 | 0 | 0 | 0 |
| layer*CrushOn | 16 | a little every block | all on, less | 0.5 | 1 | 12.78 | 17.3 | 31.0 | 0 | 0.0 | 0.03 | 0.0 | 0 | 0 | - | -23.8 | 0 | 0 | 0 | 0 |
| layer*CrushMode | 16 | 8 Hz steps | all on, less | 0.3 | 1 | 10.53 | 13.2 | 15.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | 0.0 | -22.4 | 0 | 0 | 0 | 0 |
| layer*CrushMode | 16 | 8 Hz steps | all on, less | 0.8 | 1 | 2.18 | 4.1 | 5.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 | 0 | 0 | 0 |
| layer*CrushMode | 16 | a little every block | all on, less | 0.5 | 1 | 12.60 | 16.4 | 19.6 | 0 | 0.0 | 0.04 | 0.0 | 0 | 0 | 0.1 | -23.7 | 0 | 0 | 0 | 0 |
| glass*Type | 3 | 8 Hz steps | all on, less | 0.3 | 1 | 12.23 | 17.8 | 21.3 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -21.3 | 0 | 0 | 0 | 0 |
| glass*Type | 3 | 8 Hz steps | all on, less | 0.8 | 1 | 3.70 | 6.3 | 7.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 | 0 | 0 | 0 |
| glass*Type | 3 | a little every block | all on, less | 0.5 | 1 | 13.38 | 18.6 | 20.3 | 0 | 0.1 | 0.03 | 0.0 | 0 | 0 | - | -23.4 | 0 | 0 | 0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.3 | 1 | 10.49 | 14.1 | 15.3 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -22.2 | 0 | 0 | 0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 12.42 | 15.7 | 17.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.2 | 0 | 0 | 0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.8 | 1 | 2.09 | 3.9 | 7.5 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.2 | 0 | 0 | 0 | 0 |
