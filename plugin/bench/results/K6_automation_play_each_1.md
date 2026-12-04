# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `each`)

- AMD Ryzen 9 9900X3D 12-Core Processor (12 cores, 24 threads), Windows 11, 11 Nov 2026 9:37:52pm
- Amaj granular.wav, 48000 Hz, blocks of 256 (5.33 ms), 8 layers (Modern), key and the rest as a new instance has them. Ready: Amaj granular.wav, C major (root key C4), 28.9 s at 48.0 kHz, analysed in 1.7 s; sample in A major (detected, r 0.89), moved +3 st (relative) into C major
- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block (inside the time measured). The processor's own helper threads (as many as it starts in a host).
- **`all on, less`: everything below, with these parts back at their defaults: prism, crush, density.**
- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting (amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.
- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the output over the stretch measured, and the blocks under -80 dBFS.
- Each group alone (a control of every layer / pane / LFO counts as one group, its members given new values at the same instants): new random values over the whole range 8 times a second, 3 s, shape 0.5. `(nothing moving)` rows in between: the same with nothing moving.

| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 17.68 | 27.5 | 36.1 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | 0.2 | -23.7 | 0 |
| mixB | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 17.12 | 25.0 | 27.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| matchLevels | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 17.79 | 29.2 | 32.6 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| gainA | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 18.05 | 27.6 | 31.7 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| gainB | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.15 | 24.3 | 31.0 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| randomAmount | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 18.61 | 59.1 | 179.7 | 4 | 4.3 | 0.01 | 0.0 | 0 | 0 | 0.4 | -23.8 | 0 |
| fixedSeed | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 18.95 | 25.9 | 37.9 | 0 | 0.5 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| onsetRandom | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 18.36 | 24.7 | 28.3 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| width | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 18.39 | 25.4 | 33.5 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -22.7 | 0 |
| tonalBalance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.98 | 24.9 | 45.0 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| freezeOnRelease | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 16.85 | 24.8 | 27.3 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| filterType | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.78 | 23.9 | 27.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -26.7 | 0 |
| filterCutoff | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.76 | 22.3 | 25.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| filterResonance | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.29 | 23.7 | 24.8 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| filterKeyTrack | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.35 | 22.5 | 25.7 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.1 | 0 |
| filterVelocity | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.91 | 23.8 | 29.6 | 0 | 0.3 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| follow | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.67 | 26.4 | 29.8 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| noiseSnap | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.86 | 22.7 | 32.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.0 | 0 |
| quality | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 15.06 | 25.1 | 28.8 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| lowLatency | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.34 | 19.3 | 21.8 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.2 | 0 |
| speedSync | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.44 | 27.5 | 177.2 | 1 | 4.1 | 0.01 | 0.0 | 0 | 0 | 1.2 | -23.7 | 0 |
| speedBars | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.30 | 18.5 | 20.6 | 0 | 0.3 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| densitySync | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 11.57 | 17.1 | 18.1 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| densityNote | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.65 | 20.2 | 24.1 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| beatJump | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.26 | 23.1 | 41.8 | 0 | 0.0 | 0.00 | 0.3 | 0 | 0 | - | -23.6 | 0 |
| beatJumpBeats | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.43 | 19.1 | 20.9 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| lfo*Shape | 4 | 8 Hz steps | all on, less | 0.5 | 1 | 13.19 | 18.9 | 22.3 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| lfo*Rate | 4 | 8 Hz steps | all on, less | 0.5 | 1 | 13.17 | 18.5 | 20.4 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| lfo*Sync | 4 | 8 Hz steps | all on, less | 0.5 | 1 | 13.38 | 18.9 | 22.0 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| lfo*Note | 4 | 8 Hz steps | all on, less | 0.5 | 1 | 12.98 | 18.6 | 20.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| lfo*Retrigger | 4 | 8 Hz steps | all on, less | 0.5 | 1 | 13.20 | 18.7 | 22.0 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 13.57 | 19.1 | 22.0 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| env*Attack | 2 | 8 Hz steps | all on, less | 0.5 | 1 | 13.89 | 20.3 | 24.4 | 0 | 0.3 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| env*Decay | 2 | 8 Hz steps | all on, less | 0.5 | 1 | 13.19 | 18.5 | 21.9 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| env*Sustain | 2 | 8 Hz steps | all on, less | 0.5 | 1 | 14.04 | 20.0 | 24.3 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.4 | 0 |
| env*Release | 2 | 8 Hz steps | all on, less | 0.5 | 1 | 13.49 | 20.7 | 24.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.7 | 0 |
| macro* | 8 | 8 Hz steps | all on, less | 0.5 | 1 | 13.50 | 20.0 | 22.4 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| mod*Source | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.19 | 17.2 | 21.8 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.1 | 0 |
| mod*Target | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 12.79 | 16.8 | 18.7 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| mod*Depth | 16 | 8 Hz steps | all on, less | 0.5 | 1 | 13.08 | 18.5 | 23.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| bendRange | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.54 | 19.6 | 25.4 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| bendSteps | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.15 | 19.1 | 22.2 | 0 | 0.1 | 0.00 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| curveOffsetTilt | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.86 | 18.2 | 19.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| curveOffsetBend | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.15 | 18.0 | 19.5 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.1 | 0 |
| curveSpeedTilt | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.69 | 17.4 | 20.3 | 0 | 0.3 | 0.01 | 0.0 | 0 | 0 | - | -23.4 | 0 |
| curveSpeedBend | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.10 | 18.4 | 22.8 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| curveFreezeTilt | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.79 | 19.7 | 21.8 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| curveFreezeBend | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.92 | 20.7 | 30.6 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| curveSprayTilt | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.82 | 17.3 | 19.3 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.2 | 0 |
| curveSprayBend | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.09 | 17.3 | 19.3 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| curveVolumeTilt | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.94 | 17.4 | 19.3 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.8 | 0 |
| curveVolumeBend | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.49 | 19.7 | 21.3 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.6 | 0 |
| curveABTilt | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.42 | 19.1 | 23.3 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| curveABBend | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.58 | 20.0 | 22.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.9 | 0 |
| shape | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 9.59 | 25.8 | 37.3 | 0 | 0.0 | 0.01 | 6.7 | 0 | 0 | - | -22.2 | 0 |
| position | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 22.53 | 39.1 | 47.9 | 0 | 0.0 | 0.01 | 5.7 | 0 | 0 | - | -24.7 | 0 |
| speed | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.24 | 31.8 | 115.9 | 2 | 0.8 | 0.01 | 0.0 | 0 | 0 | 1.2 | -24.2 | 0 |
| spray | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.67 | 44.0 | 104.1 | 2 | 0.2 | 0.01 | 0.0 | 0 | 0 | 1.2 | -23.8 | 0 |
| density | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 8.98 | 18.5 | 23.8 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -23.5 | 0 |
| grainLength | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 14.44 | 60.6 | 211.9 | 4 | 6.0 | 0.01 | 0.0 | 0 | 1 | 1.5 | -23.9 | 0 |
| snap | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 18.89 | 75.6 | 99.0 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.7 | 0 |
| transientProtect | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.13 | 18.2 | 21.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -24.3 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 12.89 | 17.6 | 28.7 | 0 | 0.2 | 0.00 | 0.0 | 0 | 0 | - | -24.1 | 0 |
| attack | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.01 | 17.2 | 19.7 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.7 | 0 |
| decay | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.93 | 17.2 | 19.9 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -24.0 | 0 |
| sustain | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.29 | 19.2 | 23.1 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -27.4 | 0 |
| release | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.18 | 18.8 | 20.4 | 0 | 0.1 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| velocityDepth | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 12.95 | 17.6 | 19.6 | 0 | 0.2 | 0.01 | 0.0 | 0 | 0 | - | -23.3 | 0 |
| outputGain | 1 | 8 Hz steps | all on, less | 0.5 | 1 | 13.06 | 17.4 | 20.2 | 0 | 0.0 | 0.01 | 0.0 | 0 | 0 | - | -25.0 | 0 |
| (nothing moving) | 0 | still | all on, less | 0.5 | 1 | 12.77 | 17.7 | 19.9 | 0 | 0.0 | 0.00 | 0.0 | 0 | 0 | - | -23.5 | 0 |
