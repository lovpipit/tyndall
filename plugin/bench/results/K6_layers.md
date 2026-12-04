# K6 instrument: every layer on its own playhead vs all on the main one (stage 3, S3-1, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 4 Nov 2026 1:34:45am
- As the main table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs). Apart: layer k offset
  0.3 k s, speeds 0.5 / 1 / 1.5 / 2 / 0.75 / 1.25 x, sprays 1 / 2 / 0.5 / 1 / 2 / 0.5 x: six playheads, so six
  groups of attacks, each through its filter.

| shape | block | helpers | layers | mean % | p99.9 % | max % | notes | late | worst late ms |
|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | together | 1.63 | 10.8 | 15.3 | 22 | 0 | 0.0 |
| 0.0 | 64 | 2 | apart | 4.43 | 27.3 | 29.9 | 22 | 0 | 0.0 |
| 0.0 | 256 | 2 | together | 1.55 | 6.0 | 7.6 | 22 | 0 | 0.0 |
| 0.0 | 256 | 2 | apart | 4.25 | 11.5 | 12.8 | 22 | 0 | 0.0 |
| 0.3 | 64 | 2 | together | 4.47 | 23.6 | 30.0 | 22 | 0 | 0.0 |
| 0.3 | 64 | 2 | apart | 7.31 | 39.1 | 50.8 | 22 | 0 | 0.0 |
| 0.3 | 256 | 2 | together | 3.85 | 10.7 | 11.2 | 22 | 0 | 0.0 |
| 0.3 | 256 | 2 | apart | 6.87 | 19.4 | 21.2 | 22 | 0 | 0.0 |
| 0.4 | 64 | 2 | together | 7.18 | 39.8 | 45.8 | 22 | 6 | 1.2 |
| 0.4 | 64 | 2 | apart | 10.64 | 58.0 | 69.7 | 22 | 8 | 2.7 |
| 0.4 | 256 | 2 | together | 6.96 | 23.9 | 25.2 | 22 | 0 | 0.0 |
| 0.4 | 256 | 2 | apart | 10.09 | 33.1 | 34.4 | 22 | 2 | 4.9 |
| 0.5 | 64 | 2 | together | 9.53 | 48.6 | 57.5 | 22 | 14 | 2.6 |
| 0.5 | 64 | 2 | apart | 12.33 | 51.7 | 59.1 | 22 | 21 | 4.1 |
| 0.5 | 256 | 2 | together | 8.79 | 33.9 | 35.2 | 22 | 7 | 4.5 |
| 0.5 | 256 | 2 | apart | 12.48 | 39.7 | 42.1 | 22 | 15 | 5.3 |
| 0.6 | 64 | 2 | together | 1.57 | 26.4 | 29.6 | 22 | 0 | 0.0 |
| 0.6 | 64 | 2 | apart | 4.29 | 34.6 | 40.9 | 22 | 0 | 0.0 |
| 0.6 | 256 | 2 | together | 1.58 | 8.6 | 9.9 | 22 | 0 | 0.0 |
| 0.6 | 256 | 2 | apart | 4.37 | 13.5 | 14.3 | 22 | 0 | 0.0 |
| 1.0 | 64 | 2 | together | 1.78 | 34.3 | 35.8 | 22 | 0 | 0.0 |
| 1.0 | 64 | 2 | apart | 4.50 | 46.7 | 50.2 | 22 | 0 | 0.0 |
| 1.0 | 256 | 2 | together | 1.78 | 9.6 | 11.7 | 22 | 0 | 0.0 |
| 1.0 | 256 | 2 | apart | 4.55 | 14.5 | 15.0 | 22 | 0 | 0.0 |

K6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.
