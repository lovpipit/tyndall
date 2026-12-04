# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `each`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:49:43pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.6 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less`: everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS.
- Each group alone (a control of every layer / pane / LFO counts as one group, its members given new values at the same instants): new random values over the whole range 8 times a second, 3 s, shape 0.5. `(nothing moving)` rows in between: the same with nothing moving.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 16.15 | 22.5 | 26.9 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -23.7 | 0 |
| wholeStretch | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.44 | 21.9 | 26.5 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| wholeStretchMode | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.00 | 21.7 | 23.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | 0.2 | -24.3 | 0 |
| wholeStrip | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.75 | 21.2 | 23.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| wholeStripAmount | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.08 | 20.5 | 23.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| wholeExcite | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.86 | 19.7 | 25.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| wholeDisperse | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.36 | 23.5 | 24.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| wholeDisperseOrder | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.94 | 22.0 | 25.5 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| wholePrism | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.39 | 21.6 | 25.5 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | 0.3 | -23.3 | 0 |
| wholePrismWidth | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.02 | 22.7 | 29.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| wholePrismAmount | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.72 | 21.5 | 25.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| wholeDoppler | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.07 | 21.8 | 25.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| wholeStretchOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.62 | 20.6 | 23.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| wholeStripOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.98 | 21.1 | 25.6 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| wholeExciteOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.17 | 22.3 | 24.1 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.1 | 0 |
| wholeDisperseOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.67 | 21.9 | 26.7 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| wholePrismOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.02 | 20.9 | 23.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | 0.3 | -23.6 | 0 |
| wholeRatchetOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.72 | 20.5 | 22.3 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.0 | 0 |
| wholeRatchet | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.69 | 20.4 | 24.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| wholeCrushOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.33 | 21.5 | 28.0 | 0 | 0.4 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| wholeCrush | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.78 | 22.3 | 25.7 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| wholeZipOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.82 | 20.7 | 24.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| wholeZip | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.13 | 22.1 | 25.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| wholeJumpOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.07 | 22.9 | 26.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| wholeJump | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.25 | 21.5 | 27.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| wholeCrushMode | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.38 | 22.9 | 26.1 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| wholeZipMode | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.60 | 23.1 | 24.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| glitchAttacks | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.22 | 20.9 | 26.6 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| wellOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.01 | 21.2 | 25.5 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| wellAmount | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.07 | 20.9 | 26.9 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| wellX | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.02 | 22.1 | 26.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.2 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 16.49 | 22.1 | 24.2 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| wellDistance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.88 | 21.4 | 22.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| wellSize | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.64 | 21.2 | 23.9 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| wellMode | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.96 | 22.1 | 26.2 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| fogOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.14 | 22.0 | 25.8 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| fogAmount | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.66 | 21.3 | 22.8 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.4 | 0 |
| fogTail | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.59 | 24.0 | 27.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.1 | 0 |
| fogInKey | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.40 | 21.6 | 23.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| stringsOn | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.80 | 20.7 | 24.2 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -24.6 | 0 |
| stringsAmount | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.97 | 21.9 | 24.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.6 | 0 |
| stringsDistance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.90 | 21.1 | 22.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -25.3 | 0 |
| stringsTuning | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.83 | 21.6 | 24.5 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| stringsDecay | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.64 | 21.0 | 22.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -21.3 | 0 |
| glass*On | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 14.91 | 21.1 | 23.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | 0.3 | -23.2 | 0 |
| glass*Amount | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 16.14 | 21.5 | 25.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| glass*X | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 16.32 | 21.7 | 24.0 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| glass*Distance | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 15.25 | 20.3 | 21.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| glass*Size | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 16.42 | 22.0 | 25.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.5 | 0 |
| glass*Colour | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 15.80 | 21.5 | 23.7 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| glass*Type | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 18.41 | 24.6 | 27.8 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| glass*Tone | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 16.08 | 23.5 | 28.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| glass*Shift | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 16.21 | 22.7 | 26.2 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| glass*ShiftMode | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 15.45 | 21.3 | 26.1 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| glass*Tuning | 3 | 8 Hz steps | all on, less | 0.5 | 1 | 15.59 | 22.3 | 24.6 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| motionStagger | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.70 | 22.3 | 25.1 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| spaceWidth | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.97 | 22.2 | 23.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| spaceDepth | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.61 | 21.6 | 22.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| spaceSpread | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.13 | 21.8 | 24.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| motionMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.27 | 22.9 | 26.6 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.5 | 0 |
| fxStretchMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.53 | 20.0 | 21.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| fxStripMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.95 | 21.9 | 23.3 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 15.72 | 23.1 | 31.0 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| fxExciteMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.59 | 21.2 | 24.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| fxDisperseMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.97 | 22.4 | 25.2 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| fxPrismMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.07 | 20.7 | 23.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| fxRatchetMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.17 | 22.2 | 25.5 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| fxCrushMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.14 | 20.6 | 26.1 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| fxZipMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.38 | 22.7 | 27.0 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| fxJumpMaster | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.92 | 20.1 | 21.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 15.24 | 20.2 | 27.1 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.5 | -24.2 | 0 |
