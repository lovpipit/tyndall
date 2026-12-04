# K6 / K8 instrument: stage 3's heavier settings (S3-4 .. S3-6, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 4 Nov 2026 8:57:25pm
- As the main table (a note every 250 ms for 6 s, real-time pace, block 256, two helpers, medians of 3 runs). Classic
  curves: offset tilt 0.5, speed 0.3, volume 0.5. A/B: B the same sample at 50 %. Random steps: each grain and tile
  up to 1 / 2 scale steps up or down. Memory: the instrument's voices (the 180 s asset apart, as K8).

| shape | settings | mean % | p99.9 % | max % | notes | late | worst late ms | voices MB |
|---:|---|---:|---:|---:|---:|---:|---:|---:|
| 0.3 | Modern (default) | 3.85 | 10.9 | 11.1 | 22 | 0 | 0.0 | 126 |
| 0.3 | Classic, flat | 1.29 | 5.1 | 5.8 | 22 | 0 | 0.0 | 71 |
| 0.3 | Classic, curves | 1.40 | 3.7 | 4.1 | 22 | 0 | 0.0 | 71 |
| 0.3 | A/B 50 % | 6.63 | 17.2 | 19.5 | 22 | 0 | 0.0 | 252 |
| 0.3 | random steps 1 | 7.90 | 31.1 | 32.0 | 22 | 18 | 5.3 | 376 |
| 0.3 | random steps 2 | 11.61 | 34.5 | 34.9 | 22 | 22 | 5.3 | 626 |
| 0.5 | Modern (default) | 9.01 | 31.5 | 35.6 | 22 | 3 | 4.7 | 126 |
| 0.5 | Classic, flat | 3.83 | 13.1 | 14.3 | 22 | 0 | 0.0 | 71 |
| 0.5 | Classic, curves | 4.43 | 14.5 | 17.4 | 22 | 0 | 0.0 | 71 |
| 0.5 | A/B 50 % | 14.16 | 44.4 | 45.5 | 22 | 22 | 10.7 | 252 |
| 0.5 | random steps 1 | 16.17 | 48.7 | 49.0 | 22 | 22 | 16.0 | 376 |
| 0.5 | random steps 2 | 23.04 | 54.5 | 56.7 | 22 | 22 | 26.7 | 626 |
| 1.0 | Modern (default) | 1.79 | 13.3 | 13.3 | 22 | 0 | 0.0 | 126 |
| 1.0 | Classic, flat | 1.81 | 10.8 | 12.2 | 22 | 0 | 0.0 | 71 |
| 1.0 | Classic, curves | 1.91 | 13.6 | 13.8 | 22 | 0 | 0.0 | 71 |
| 1.0 | A/B 50 % | 3.41 | 18.2 | 19.3 | 22 | 0 | 0.0 | 252 |
| 1.0 | random steps 1 | 1.84 | 11.4 | 14.3 | 22 | 0 | 0.0 | 376 |
| 1.0 | random steps 2 | 1.88 | 12.8 | 14.2 | 22 | 0 | 0.0 | 626 |

K6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.
Asset (180 s): 245 MB.
