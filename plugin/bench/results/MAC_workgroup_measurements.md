# macOS (Apple Silicon): the helpers as real-time threads, 2026-11-17

Run 44088682545 (4ab67c7) on GitHub's macos-15 machine (Apple M2 Pro, virtual, 5 cores), the same generated sample and
programs as `MAC_fours_measurements.md`. The short K6 twice in the same run: the helpers asking for the
user-interactive class (as the plug-in's do), then real-time threads too (`GSS_BENCH_HELPERS_REALTIME=1`: no period,
2.9 ms to compute, due in 2.9 ms), which is what the plug-in makes of them when a host gives its audio workgroup
(ARCHITECTURE 13.35). There is no workgroup in the benchmark: this is what being real-time alone does, on a virtual
machine, one run a line (the lines differ from run to run by more than most of the differences below).

K3 (unchanged code, for the run's own level):

| case | median us / voice frame | p99 | us per layer frame |
|---|---:|---:|---:|
| +2 steps, snap 1, with static | 165 | 283 | 27.6 |
| unmoved (0 steps, snap 0) | 168 | 286 | 28.0 |
| +2 steps, snap 1, without static | 167 | 285 | 27.8 |
| +2 steps, snap LFO every frame | 179 | 314 | 29.8 |
| +2 steps, snap 1, speed 2x | 374 | 544 | 31.2 |
| white noise (1002 regions per frame), +2 steps, snap 1 | 173 | 304 | 28.8 |

K6, the helpers user-interactive (the audio thread real-time):

| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 0.89 | 9.8 | 11.0 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 4.39 | 32.5 | 51.6 | 22 | 16 | 9.5 | 0 |
| 0.0 | 256 | 0 | 4.66 | 252.9 | 259.1 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 3.86 | 17.4 | 27.8 | 22 | 1 | 1.0 | 0 |
| 0.4 | 256 | 2 | 31.95 | 107.8 | 125.2 | 22 | 20 | 26.6 | 0 |
| 0.4 | 256 | 0 | 35.58 | 607.5 | 611.4 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 5.69 | 28.5 | 34.8 | 22 | 6 | 1.2 | 0 |
| 0.5 | 256 | 2 | 21.54 | 83.6 | 150.9 | 22 | 17 | 25.0 | 0 |
| 0.5 | 256 | 0 | 38.28 | 646.7 | 664.9 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 0.57 | 11.9 | 28.0 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 1.61 | 21.5 | 22.2 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 9.02 | 48.7 | 50.3 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.43 | 4.5 | 5.7 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 9.01 | 48.6 | 51.7 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 9.28 | 129.0 | 346.2 | 22 | 0 | 0.0 | 0 |

K6, the helpers real-time too (all six granted):

| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 1.24 | 13.5 | 19.6 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 3.57 | 32.9 | 35.3 | 22 | 10 | 9.9 | 0 |
| 0.0 | 256 | 0 | 7.80 | 254.3 | 282.1 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 4.16 | 22.1 | 43.6 | 22 | 0 | 0.0 | 0 |
| 0.4 | 256 | 2 | 13.91 | 78.5 | 125.6 | 22 | 20 | 26.9 | 0 |
| 0.4 | 256 | 0 | 30.18 | 597.9 | 603.9 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 5.48 | 19.5 | 25.4 | 22 | 0 | 0.0 | 0 |
| 0.5 | 256 | 2 | 27.83 | 85.5 | 245.7 | 22 | 17 | 20.7 | 0 |
| 0.5 | 256 | 0 | 37.35 | 679.1 | 689.6 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 0.57 | 11.4 | 55.2 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 1.47 | 5.7 | 7.6 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 6.97 | 38.1 | 39.5 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.52 | 6.0 | 14.6 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 1.02 | 7.6 | 14.9 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 7.34 | 51.5 | 55.4 | 22 | 0 | 0.0 | 0 |
