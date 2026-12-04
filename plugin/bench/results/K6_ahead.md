# K6: frames ahead on the helpers between blocks (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 7 Nov 2026 2:22:12am
- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs), two helpers. Ahead: the
  next piece's frames to the helpers at the end of each block (default); inline: rendered there on the audio thread.

| shape | block | settings | frames ahead | mean % | p99.9 % | max % | notes | late | worst late ms |
|---:|---:|---|---|---:|---:|---:|---:|---:|---:|
| 0.3 | 64 | Modern (default) | helpers | 2.13 | 10.4 | 14.7 | 22 | 0 | 0.0 |
| 0.3 | 64 | Modern (default) | inline | 3.80 | 16.5 | 25.7 | 22 | 0 | 0.0 |
| 0.3 | 64 | A/B 50 % | helpers | 3.08 | 17.9 | 33.2 | 22 | 0 | 0.0 |
| 0.3 | 64 | A/B 50 % | inline | 6.70 | 29.6 | 40.1 | 22 | 1 | 0.0 |
| 0.3 | 64 | random steps 2 | helpers | 3.35 | 37.5 | 39.0 | 22 | 22 | 8.0 |
| 0.3 | 64 | random steps 2 | inline | 12.18 | 93.0 | 103.5 | 22 | 22 | 6.7 |
| 0.3 | 256 | Modern (default) | helpers | 2.44 | 9.1 | 9.8 | 22 | 0 | 0.0 |
| 0.3 | 256 | Modern (default) | inline | 4.12 | 12.2 | 13.0 | 22 | 0 | 0.0 |
| 0.3 | 256 | A/B 50 % | helpers | 3.72 | 18.5 | 22.8 | 22 | 0 | 0.0 |
| 0.3 | 256 | A/B 50 % | inline | 7.09 | 22.5 | 22.6 | 22 | 0 | 0.0 |
| 0.3 | 256 | random steps 2 | helpers | 3.82 | 38.0 | 41.5 | 22 | 22 | 10.0 |
| 0.3 | 256 | random steps 2 | inline | 12.27 | 44.0 | 48.4 | 22 | 22 | 9.3 |
| 0.5 | 64 | Modern (default) | helpers | 4.41 | 27.4 | 28.5 | 22 | 22 | 2.7 |
| 0.5 | 64 | Modern (default) | inline | 9.31 | 38.8 | 42.4 | 22 | 22 | 2.0 |
| 0.5 | 64 | A/B 50 % | helpers | 6.05 | 34.6 | 51.1 | 22 | 22 | 8.0 |
| 0.5 | 64 | A/B 50 % | inline | 14.76 | 62.0 | 76.5 | 22 | 22 | 8.7 |
| 0.5 | 64 | random steps 2 | helpers | 7.39 | 46.1 | 58.8 | 22 | 22 | 28.0 |
| 0.5 | 64 | random steps 2 | inline | 23.79 | 74.5 | 83.7 | 22 | 22 | 27.4 |
| 0.5 | 256 | Modern (default) | helpers | 4.98 | 27.8 | 27.9 | 22 | 10 | 5.3 |
| 0.5 | 256 | Modern (default) | inline | 9.69 | 33.6 | 33.8 | 22 | 7 | 5.3 |
| 0.5 | 256 | A/B 50 % | helpers | 6.75 | 31.4 | 33.5 | 22 | 22 | 10.7 |
| 0.5 | 256 | A/B 50 % | inline | 15.09 | 41.9 | 43.0 | 22 | 22 | 10.7 |
| 0.5 | 256 | random steps 2 | helpers | 7.63 | 50.7 | 51.2 | 22 | 22 | 29.3 |
| 0.5 | 256 | random steps 2 | inline | 24.42 | 75.1 | 75.5 | 22 | 22 | 26.7 |
