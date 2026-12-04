# K6 instrument: controls turned while notes sound (stage 3, second batch, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 4 Nov 2026 5:30:25pm
- As the main table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs). Swept: speed, spray, density,
  grain length, snap strength and the layers' volumes set again every block (carried onto the sounding note);
  scrubbed: the same and Position moving too (the note started again on a new voice, every 40 ms at most).

| shape | block | helpers | controls | mean % | p99.9 % | max % | notes | restarts | late | worst late ms |
|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | still | 1.34 | 8.7 | 9.6 | 22 | 0 | 0 | 0.0 |
| 0.0 | 64 | 2 | swept | 1.72 | 10.1 | 11.7 | 22 | 0 | 0 | 0.0 |
| 0.0 | 64 | 2 | scrubbed | 3.14 | 15.9 | 19.2 | 22 | 142 | 0 | 0.0 |
| 0.0 | 256 | 2 | still | 1.08 | 4.1 | 4.4 | 22 | 0 | 0 | 0.0 |
| 0.0 | 256 | 2 | swept | 1.74 | 5.3 | 6.0 | 22 | 0 | 0 | 0.0 |
| 0.0 | 256 | 2 | scrubbed | 3.30 | 8.7 | 8.7 | 22 | 141 | 0 | 0.0 |
| 0.3 | 64 | 2 | still | 4.25 | 14.9 | 18.8 | 22 | 0 | 0 | 0.0 |
| 0.3 | 64 | 2 | swept | 4.96 | 20.8 | 39.1 | 22 | 0 | 0 | 0.0 |
| 0.3 | 64 | 2 | scrubbed | 8.29 | 34.0 | 38.8 | 22 | 142 | 1 | 1.5 |
| 0.3 | 256 | 2 | still | 4.23 | 11.2 | 12.9 | 22 | 0 | 0 | 0.0 |
| 0.3 | 256 | 2 | swept | 4.93 | 12.6 | 14.3 | 22 | 0 | 0 | 0.0 |
| 0.3 | 256 | 2 | scrubbed | 7.59 | 18.2 | 33.8 | 22 | 141 | 1 | 5.8 |
| 0.4 | 64 | 2 | still | 6.84 | 42.4 | 43.2 | 22 | 0 | 14 | 1.2 |
| 0.4 | 64 | 2 | swept | 7.38 | 44.5 | 48.1 | 22 | 0 | 7 | 3.7 |
| 0.4 | 64 | 2 | scrubbed | 11.33 | 63.2 | 70.8 | 22 | 30 | 21 | 4.4 |
| 0.4 | 256 | 2 | still | 6.67 | 25.7 | 28.7 | 22 | 0 | 0 | 0.0 |
| 0.4 | 256 | 2 | swept | 7.67 | 30.8 | 33.0 | 22 | 0 | 5 | 4.5 |
| 0.4 | 256 | 2 | scrubbed | 11.60 | 36.3 | 37.3 | 22 | 29 | 11 | 5.8 |
| 0.5 | 64 | 2 | still | 8.26 | 43.1 | 45.6 | 22 | 0 | 8 | 2.9 |
| 0.5 | 64 | 2 | swept | 9.15 | 46.2 | 58.1 | 22 | 0 | 16 | 5.6 |
| 0.5 | 64 | 2 | scrubbed | 13.89 | 62.5 | 72.1 | 22 | 30 | 37 | 5.8 |
| 0.5 | 256 | 2 | still | 7.95 | 33.6 | 34.1 | 22 | 0 | 10 | 5.7 |
| 0.5 | 256 | 2 | swept | 9.40 | 34.1 | 35.6 | 22 | 0 | 12 | 5.3 |
| 0.5 | 256 | 2 | scrubbed | 12.39 | 39.4 | 41.6 | 22 | 29 | 15 | 5.8 |
| 0.6 | 64 | 2 | still | 1.26 | 22.2 | 25.9 | 22 | 0 | 0 | 0.0 |
| 0.6 | 64 | 2 | swept | 1.70 | 24.3 | 26.3 | 22 | 0 | 0 | 0.0 |
| 0.6 | 64 | 2 | scrubbed | 2.32 | 35.1 | 42.9 | 22 | 30 | 0 | 0.0 |
| 0.6 | 256 | 2 | still | 1.33 | 9.4 | 10.1 | 22 | 0 | 0 | 0.0 |
| 0.6 | 256 | 2 | swept | 1.73 | 9.5 | 10.2 | 22 | 0 | 0 | 0.0 |
| 0.6 | 256 | 2 | scrubbed | 2.52 | 13.8 | 16.3 | 22 | 29 | 0 | 0.0 |
| 1.0 | 64 | 2 | still | 1.35 | 25.4 | 30.6 | 22 | 0 | 0 | 0.0 |
| 1.0 | 64 | 2 | swept | 1.79 | 29.0 | 32.0 | 22 | 0 | 0 | 0.0 |
| 1.0 | 64 | 2 | scrubbed | 2.39 | 36.1 | 43.5 | 22 | 30 | 0 | 0.0 |
| 1.0 | 256 | 2 | still | 1.41 | 10.6 | 13.2 | 22 | 0 | 0 | 0.0 |
| 1.0 | 256 | 2 | swept | 1.85 | 11.2 | 13.2 | 22 | 0 | 0 | 0.0 |
| 1.0 | 256 | 2 | scrubbed | 2.54 | 15.6 | 16.3 | 22 | 29 | 0 | 0.0 |

K6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.
