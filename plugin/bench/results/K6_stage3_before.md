# K6 / K8 instrument: stage 3's heavier settings (S3-4 .. S3-6, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 4 Nov 2026 8:51:26pm
- As the main table (a note every 250 ms for 6 s, real-time pace, block 256, two helpers, medians of 3 runs). Classic
  curves: offset tilt 0.5, speed 0.3, volume 0.5. A/B: B the same sample at 50 %. Random steps: each grain and tile
  up to 1 / 2 scale steps up or down. Memory: the instrument's voices (the 180 s asset apart, as K8).

| shape | settings | mean % | p99.9 % | max % | notes | late | worst late ms | voices MB |
|---:|---|---:|---:|---:|---:|---:|---:|---:|
| 0.3 | Modern (default) | 3.63 | 10.8 | 12.0 | 22 | 0 | 0.0 | 126 |
| 0.3 | Classic, flat | 1.22 | 4.0 | 5.4 | 22 | 0 | 0.0 | 71 |
| 0.3 | Classic, curves | 1.40 | 3.4 | 4.3 | 22 | 0 | 0.0 | 71 |
| 0.3 | A/B 50 % | 6.24 | 17.0 | 19.4 | 22 | 0 | 0.0 | 252 |
| 0.3 | random steps 1 | 7.42 | 32.6 | 38.9 | 22 | 9 | 5.3 | 376 |
| 0.3 | random steps 2 | 11.12 | 41.1 | 42.3 | 22 | 22 | 5.3 | 626 |
| 0.5 | Modern (default) | 9.02 | 32.9 | 36.5 | 22 | 2 | 4.7 | 126 |
| 0.5 | Classic, flat | 4.44 | 15.5 | 16.6 | 22 | 0 | 0.0 | 71 |
| 0.5 | Classic, curves | 4.84 | 15.9 | 18.0 | 22 | 0 | 0.0 | 71 |
| 0.5 | A/B 50 % | 15.41 | 53.2 | 56.2 | 22 | 22 | 14.7 | 252 |
| 0.5 | random steps 1 | 15.97 | 57.9 | 58.6 | 22 | 22 | 15.4 | 376 |
| 0.5 | random steps 2 | 22.68 | 122.6 | 136.8 | 22 | 22 | 26.7 | 626 |
| 1.0 | Modern (default) | 1.82 | 12.0 | 12.8 | 22 | 0 | 0.0 | 126 |
| 1.0 | Classic, flat | 1.80 | 12.0 | 13.5 | 22 | 0 | 0.0 | 71 |
| 1.0 | Classic, curves | 1.93 | 13.2 | 14.1 | 22 | 0 | 0.0 | 71 |
| 1.0 | A/B 50 % | 3.43 | 17.8 | 18.8 | 22 | 0 | 0.0 | 252 |
| 1.0 | random steps 1 | 1.84 | 13.3 | 14.4 | 22 | 0 | 0.0 | 376 |
| 1.0 | random steps 2 | 1.91 | 12.5 | 14.6 | 22 | 0 | 0.0 | 626 |

K6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.
Asset (180 s): 245 MB.
