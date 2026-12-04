# K6: note-on fills in real time (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 7 Nov 2026 2:15:25am
- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs), two helpers. Fill: from
  handing the fills out to the last done (mean, longest), and the time spent on them (mean); due within 5.3 ms.
- Help share 0.000000.

| shape | block | settings | mean % | p99.9 % | notes | late | worst late ms | fill ms | longest fill ms | fill work ms | longest wait ms | slow waits |
|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.4 | 64 | Modern (default) | 2.94 | 19.0 | 22 | 0 | 0.0 | 3.96 | 4.62 | 7.53 | 0.15 | 0 |
| 0.4 | 64 | A/B 50 % | 4.31 | 40.8 | 22 | 22 | 4.0 | 8.07 | 8.83 | 15.20 | 0.08 | 0 |
| 0.4 | 64 | random steps 2 | 5.06 | 41.2 | 22 | 22 | 18.0 | 19.66 | 22.85 | 38.37 | 0.16 | 0 |
| 0.4 | 256 | Modern (default) | 3.36 | 18.2 | 22 | 0 | 0.0 | 4.25 | 5.66 | 7.74 | 0.12 | 0 |
| 0.4 | 256 | A/B 50 % | 5.47 | 39.5 | 22 | 22 | 5.3 | 9.70 | 11.38 | 17.28 | 0.12 | 0 |
| 0.4 | 256 | random steps 2 | 5.37 | 43.8 | 22 | 22 | 21.3 | 20.57 | 27.04 | 39.87 | 0.19 | 0 |
| 0.5 | 64 | Modern (default) | 5.02 | 28.3 | 22 | 22 | 2.7 | 6.68 | 7.79 | 12.74 | 0.00 | 0 |
| 0.5 | 64 | A/B 50 % | 6.12 | 41.8 | 22 | 22 | 8.0 | 12.20 | 13.41 | 24.48 | 0.00 | 0 |
| 0.5 | 64 | random steps 2 | 8.94 | 64.2 | 22 | 22 | 39.3 | 36.89 | 44.24 | 71.64 | 0.23 | 0 |
| 0.5 | 256 | Modern (default) | 4.87 | 28.0 | 22 | 8 | 4.7 | 6.48 | 7.13 | 12.13 | 0.14 | 0 |
| 0.5 | 256 | A/B 50 % | 6.73 | 31.3 | 22 | 22 | 10.7 | 12.71 | 13.16 | 24.21 | 0.14 | 0 |
| 0.5 | 256 | random steps 2 | 7.55 | 50.8 | 22 | 22 | 29.4 | 30.82 | 33.17 | 60.48 | 0.25 | 0 |
