# K6: note-on fills in real time (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 7 Nov 2026 1:57:46am
- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs), two helpers. Fill: from
  handing the fills out to the last done (mean, longest), and the helpers' time on them (mean); due within 5.3 ms.

| shape | block | settings | mean % | p99.9 % | notes | late | worst late ms | fill ms | longest fill ms | fill work ms |
|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.4 | 64 | Modern (default) | 3.01 | 19.4 | 22 | 0 | 0.0 | 4.07 | 4.75 | 7.81 |
| 0.4 | 64 | A/B 50 % | 4.55 | 40.0 | 22 | 22 | 5.3 | 8.29 | 9.72 | 15.29 |
| 0.4 | 64 | random steps 2 | 5.18 | 43.8 | 22 | 22 | 17.3 | 20.67 | 22.60 | 37.96 |
| 0.4 | 256 | Modern (default) | 3.33 | 16.1 | 22 | 0 | 0.0 | 4.20 | 4.98 | 7.76 |
| 0.4 | 256 | A/B 50 % | 5.08 | 36.1 | 22 | 22 | 5.3 | 8.53 | 9.87 | 15.29 |
| 0.4 | 256 | random steps 2 | 5.33 | 42.8 | 22 | 22 | 20.0 | 20.94 | 24.53 | 37.70 |
| 0.5 | 64 | Modern (default) | 4.54 | 27.9 | 22 | 22 | 2.7 | 6.45 | 7.81 | 12.44 |
| 0.5 | 64 | A/B 50 % | 6.23 | 47.8 | 22 | 22 | 9.3 | 12.60 | 14.71 | 24.46 |
| 0.5 | 64 | random steps 2 | 8.29 | 72.3 | 22 | 22 | 31.4 | 32.62 | 36.26 | 61.29 |
| 0.5 | 256 | Modern (default) | 5.05 | 28.0 | 22 | 12 | 5.3 | 6.66 | 7.92 | 12.56 |
| 0.5 | 256 | A/B 50 % | 6.95 | 34.0 | 22 | 22 | 10.7 | 13.18 | 15.92 | 24.61 |
| 0.5 | 256 | random steps 2 | 8.04 | 50.0 | 22 | 22 | 32.0 | 33.15 | 35.89 | 60.37 |
