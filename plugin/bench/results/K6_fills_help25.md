# K6: note-on fills in real time (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 7 Nov 2026 2:05:42am
- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs), two helpers. Fill: from
  handing the fills out to the last done (mean, longest), and the helpers' time on them (mean); due within 5.3 ms.

| shape | block | settings | mean % | p99.9 % | notes | late | worst late ms | fill ms | longest fill ms | fill work ms |
|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.4 | 64 | Modern (default) | 3.19 | 31.1 | 22 | 0 | 0.0 | 3.60 | 4.46 | 7.43 |
| 0.4 | 64 | A/B 50 % | 4.70 | 52.2 | 22 | 22 | 4.0 | 7.49 | 9.16 | 14.89 |
| 0.4 | 64 | random steps 2 | 5.34 | 56.2 | 22 | 22 | 16.0 | 18.81 | 20.57 | 37.62 |
| 0.4 | 256 | Modern (default) | 3.72 | 29.1 | 22 | 0 | 0.0 | 3.89 | 4.80 | 7.67 |
| 0.4 | 256 | A/B 50 % | 5.45 | 35.7 | 22 | 22 | 5.3 | 7.85 | 9.33 | 15.10 |
| 0.4 | 256 | random steps 2 | 5.75 | 44.7 | 22 | 22 | 17.3 | 18.79 | 21.51 | 37.31 |
| 0.5 | 64 | Modern (default) | 4.87 | 32.7 | 22 | 21 | 1.3 | 5.84 | 6.78 | 11.92 |
| 0.5 | 64 | A/B 50 % | 6.44 | 48.9 | 22 | 22 | 8.0 | 11.40 | 13.33 | 23.56 |
| 0.5 | 64 | random steps 2 | 7.66 | 60.0 | 22 | 22 | 28.0 | 30.32 | 32.76 | 59.72 |
| 0.5 | 256 | Modern (default) | 5.34 | 29.3 | 22 | 3 | 4.0 | 6.16 | 6.82 | 12.02 |
| 0.5 | 256 | A/B 50 % | 7.24 | 34.4 | 22 | 22 | 10.7 | 12.07 | 12.64 | 23.70 |
| 0.5 | 256 | random steps 2 | 8.26 | 50.7 | 22 | 22 | 34.0 | 30.92 | 38.29 | 61.42 |
