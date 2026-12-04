# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `each`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:43:48pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.7 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less`: everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS.
- Each group alone (a control of every layer / pane / LFO counts as one group, its members given new values at the same instants): new random values over the whole range 8 times a second, 3 s, shape 0.5. `(nothing moving)` rows in between: the same with nothing moving.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 13.95 | 19.2 | 23.6 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.1 | -23.7 | 0 |
| limiter | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.36 | 18.3 | 23.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| loudnessAlign | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.64 | 19.9 | 21.5 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -21.4 | 0 |
| playheadMode | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.66 | 17.5 | 19.5 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.4 | 0 |
| runFree | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.25 | 17.8 | 20.3 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | 0.1 | -24.0 | 0 |
| layerRandomOffset | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 27.89 | 44.9 | 53.4 | 0 | 0.1 | 0.01 | 5.7 | 0 | 0 | - | -22.8 | 0 |
| layerRandomSpeed | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.69 | 30.0 | 34.1 | 0 | 0.0 | 0.01 | 0.3 | 0 | 0 | 0.1 | -23.7 | 0 |
| layerRandomSpray | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.74 | 30.9 | 61.6 | 0 | 0.0 | 0.01 | 0.3 | 0 | 0 | - | -24.4 | 0 |
| grainEnvelope | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.98 | 18.7 | 22.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.1 | 0 |
| grainSkew | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.16 | 18.7 | 20.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| grainSkewRandom | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.22 | 17.3 | 22.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | 0.1 | -23.3 | 0 |
| lengthJitter | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.93 | 22.9 | 62.2 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| volumeRandom | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.95 | 19.4 | 22.1 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -22.8 | 0 |
| panRandom | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.57 | 18.9 | 22.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| reverseChance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.39 | 18.4 | 22.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | 0.1 | -23.7 | 0 |
| octaveChance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.59 | 20.4 | 67.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| layer*Offset | 8 | 8 Hz steps | all on, less | 0.5 | 1 | 26.17 | 39.9 | 47.2 | 0 | 0.1 | 0.01 | 5.7 | 0 | 0 | - | -23.7 | 0 |
| layer*Speed | 8 | 8 Hz steps | all on, less | 0.5 | 1 | 17.61 | 37.6 | 63.2 | 0 | 0.0 | 0.01 | 0.7 | 0 | 0 | - | -24.1 | 0 |
| layer*Freeze | 8 | 8 Hz steps | all on, less | 0.5 | 1 | 19.31 | 37.9 | 48.3 | 0 | 0.1 | 0.01 | 2.0 | 0 | 0 | - | -23.6 | 0 |
| layer*Spray | 8 | 8 Hz steps | all on, less | 0.5 | 1 | 16.99 | 50.0 | 96.2 | 0 | 0.1 | 0.01 | 0.3 | 0 | 0 | 1.2 | -24.3 | 0 |
| layer*Volume | 8 | 8 Hz steps | all on, less | 0.5 | 1 | 14.11 | 26.2 | 44.7 | 0 | 0.1 | 0.01 | 0.3 | 0 | 0 | - | -28.9 | 0 |
| layer*Mute | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 14.14 | 25.5 | 30.7 | 0 | 0.0 | 0.01 | 0.3 | 0 | 0 | - | -26.9 | 0 |
| layer*Solo | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.78 | 24.2 | 26.6 | 0 | 0.0 | 0.01 | 0.3 | 0 | 0 | - | -26.9 | 0 |
| layer*MixB | 8 | 8 Hz steps | all on, less | 0.5 | 1 | 13.68 | 20.8 | 23.6 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| layer*Pan | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.51 | 19.8 | 23.2 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| layer*Distance | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 14.51 | 21.4 | 24.0 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| layer*Spread | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.28 | 18.3 | 26.2 | 0 | 1.2 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| layer*Motion | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.47 | 18.2 | 20.6 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| layer*Flow | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.98 | 17.4 | 30.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| layer*MotionAmount | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.05 | 17.5 | 21.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| layer*Clock | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.68 | 18.7 | 21.4 | 0 | 0.2 | 0.02 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 14.08 | 20.2 | 21.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| layer*Stretch | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.85 | 18.2 | 21.7 | 0 | 0.0 | 0.02 | 0.0 | 0 | 0 | - | -22.6 | 0 |
| layer*StretchMode | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.19 | 17.6 | 20.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.7 | 0 |
| layer*Strip | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.54 | 18.6 | 22.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -25.0 | 0 |
| layer*StripAmount | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.40 | 18.1 | 25.1 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.9 | 0 |
| layer*Excite | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 14.07 | 20.3 | 26.1 | 0 | 0.0 | 0.02 | 0.0 | 0 | 0 | - | -24.7 | 0 |
| layer*Disperse | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.76 | 19.8 | 21.8 | 0 | 0.2 | 0.02 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| layer*DisperseOrder | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.84 | 17.5 | 28.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| layer*Prism | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.90 | 18.5 | 30.9 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| layer*PrismWidth | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.03 | 17.6 | 20.9 | 0 | 0.3 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| layer*PrismAmount | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.08 | 18.6 | 21.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| layer*Doppler | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.95 | 17.9 | 20.0 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.0 | 0 |
| layer*StretchOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.34 | 18.1 | 19.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -22.6 | 0 |
| layer*StripOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.81 | 18.2 | 19.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.0 | 0 |
| layer*ExciteOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.20 | 18.3 | 24.8 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.6 | 0 |
| layer*DisperseOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.49 | 18.9 | 23.0 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| layer*PrismOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 1.42 | 24.5 | 30.3 | 0 | 0.1 | 0.01 | 0.3 | 21 | 0 | - | -37.9 | 95.1957 |
| layer*RatchetOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.81 | 17.6 | 20.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | 0.1 | -24.4 | 0 |
| layer*Ratchet | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.97 | 19.8 | 24.1 | 0 | 0.0 | 0.02 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| layer*CrushOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 18.80 | 24.1 | 30.1 | 0 | 0.0 | 0.02 | 0.0 | 0 | 0 | 0.1 | -24.3 | 0 |
| layer*Crush | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 17.24 | 22.4 | 24.1 | 0 | 0.1 | 0.02 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| layer*ZipOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 16.97 | 23.2 | 26.5 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | 0.2 | -23.3 | 0 |
| layer*Zip | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 14.94 | 21.6 | 26.8 | 0 | 0.3 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| layer*JumpOn | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 14.84 | 22.0 | 23.6 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | 0.2 | -23.9 | 0 |
| layer*Jump | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 14.94 | 22.0 | 24.6 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| layer*CrushMode | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 15.85 | 36.6 | 47.6 | 0 | 0.3 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| layer*ZipMode | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 15.62 | 22.3 | 24.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| attackOwnPlace | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.41 | 21.0 | 25.2 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.2 | -23.1 | 0 |
| attackPan | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.88 | 23.0 | 27.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| attackDistance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.29 | 21.7 | 25.0 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | 0.3 | -23.3 | 0 |
| attackSpread | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.59 | 22.0 | 26.2 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 15.29 | 22.0 | 23.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| wholePan | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.51 | 21.0 | 22.7 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| wholeDistance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.42 | 20.5 | 26.4 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.2 | 0 |
| wholeSpread | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.19 | 19.7 | 27.3 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| wholeMotion | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.14 | 19.5 | 24.4 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| wholeFlow | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.66 | 22.3 | 28.3 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| wholeMotionAmount | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.07 | 21.0 | 27.6 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| wholeClock | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.45 | 20.4 | 24.2 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -23.0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 14.52 | 21.3 | 25.8 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -24.3 | 0 |
