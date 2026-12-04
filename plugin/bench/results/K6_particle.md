# K6: the particle stage's cost (stage 5d, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 8 Nov 2026 8:01:59pm
- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, two helpers, medians of 3 runs, the settings in
  turn). Every layer: prism at amount 0.5; dispersion 200 ms random; orbit 0.8 with Doppler. Memory: the voices.

| shape | block | settings | mean % | p99.9 % | max % | notes | late | voices MB |
|---:|---:|---|---:|---:|---:|---:|---:|---:|
| 0.3 | 64 | Modern (default) | 1.95 | 8.2 | 14.3 | 22 | 0 | 130 |
| 0.3 | 64 | dispersion 200 ms | 1.67 | 9.4 | 11.9 | 22 | 0 | 130 |
| 0.3 | 64 | orbit + Doppler | 5.69 | 17.4 | 22.5 | 22 | 0 | 130 |
| 0.3 | 64 | prism 3rd + 5th | 4.17 | 26.9 | 31.3 | 22 | 8 | 389 |
| 0.3 | 64 | prism 3rd + 5th + 8ve | 5.59 | 32.0 | 35.8 | 22 | 22 | 518 |
| 0.3 | 256 | Modern (default) | 2.43 | 9.2 | 10.1 | 22 | 0 | 130 |
| 0.3 | 256 | dispersion 200 ms | 2.03 | 7.6 | 8.7 | 22 | 0 | 130 |
| 0.3 | 256 | orbit + Doppler | 5.04 | 15.2 | 15.4 | 22 | 0 | 130 |
| 0.3 | 256 | prism 3rd + 5th | 4.87 | 28.6 | 30.0 | 22 | 14 | 389 |
| 0.3 | 256 | prism 3rd + 5th + 8ve | 6.29 | 32.7 | 37.9 | 22 | 22 | 518 |
| 0.5 | 64 | Modern (default) | 4.11 | 19.6 | 33.3 | 22 | 0 | 130 |
| 0.5 | 64 | dispersion 200 ms | 3.43 | 26.6 | 30.5 | 22 | 3 | 130 |
| 0.5 | 64 | orbit + Doppler | 11.66 | 45.1 | 49.7 | 22 | 1 | 130 |
| 0.5 | 64 | prism 3rd + 5th | 9.20 | 37.8 | 42.9 | 22 | 22 | 389 |
| 0.5 | 64 | prism 3rd + 5th + 8ve | 11.86 | 46.6 | 54.3 | 22 | 22 | 518 |
| 0.5 | 256 | Modern (default) | 4.42 | 21.7 | 27.7 | 22 | 1 | 130 |
| 0.5 | 256 | dispersion 200 ms | 4.19 | 26.8 | 29.0 | 22 | 9 | 130 |
| 0.5 | 256 | orbit + Doppler | 9.66 | 29.2 | 33.6 | 22 | 8 | 130 |
| 0.5 | 256 | prism 3rd + 5th | 10.05 | 44.5 | 46.2 | 22 | 22 | 389 |
| 0.5 | 256 | prism 3rd + 5th + 8ve | 12.19 | 41.1 | 47.8 | 22 | 22 | 518 |
| 0.8 | 64 | Modern (default) | 0.43 | 9.3 | 18.9 | 22 | 0 | 130 |
| 0.8 | 64 | dispersion 200 ms | 0.42 | 9.7 | 19.8 | 22 | 0 | 130 |
| 0.8 | 64 | orbit + Doppler | 0.83 | 12.0 | 18.4 | 22 | 0 | 130 |
| 0.8 | 64 | prism 3rd + 5th | 0.45 | 6.6 | 17.7 | 22 | 0 | 389 |
| 0.8 | 64 | prism 3rd + 5th + 8ve | 0.51 | 12.1 | 20.1 | 22 | 0 | 518 |
| 0.8 | 256 | Modern (default) | 0.40 | 4.9 | 7.9 | 22 | 0 | 130 |
| 0.8 | 256 | dispersion 200 ms | 0.37 | 4.5 | 5.9 | 22 | 0 | 130 |
| 0.8 | 256 | orbit + Doppler | 0.75 | 4.5 | 5.3 | 22 | 0 | 130 |
| 0.8 | 256 | prism 3rd + 5th | 0.44 | 4.9 | 5.2 | 22 | 0 | 389 |
| 0.8 | 256 | prism 3rd + 5th + 8ve | 0.41 | 5.0 | 5.4 | 22 | 0 | 518 |
