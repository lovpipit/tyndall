# K6: frames ahead on the helpers between blocks (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 6 Nov 2026 9:44:25pm
- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs), two helpers. Ahead: the
  next piece's frames to the helpers at the end of each block (default); inline: rendered there on the audio thread.

| shape | block | settings | frames ahead | mean % | p99.9 % | max % | notes | late | worst late ms |
|---:|---:|---|---|---:|---:|---:|---:|---:|---:|
| 0.3 | 64 | Modern (default) | helpers | 2.67 | 13.4 | 25.0 | 22 | 0 | 0.0 |
| 0.3 | 64 | Modern (default) | inline | 5.24 | 21.9 | 32.9 | 22 | 0 | 0.0 |
| 0.3 | 64 | A/B 50 % | helpers | 4.59 | 31.0 | 38.2 | 22 | 22 | 3.3 |
| 0.3 | 64 | A/B 50 % | inline | 9.56 | 55.7 | 64.3 | 22 | 21 | 4.0 |
| 0.3 | 64 | random steps 2 | helpers | 4.92 | 50.3 | 59.4 | 22 | 22 | 16.7 |
| 0.3 | 64 | random steps 2 | inline | 16.92 | 130.7 | 147.2 | 22 | 22 | 16.0 |
| 0.3 | 256 | Modern (default) | helpers | 2.66 | 11.7 | 11.9 | 22 | 0 | 0.0 |
| 0.3 | 256 | Modern (default) | inline | 4.70 | 16.0 | 16.4 | 22 | 0 | 0.0 |
| 0.3 | 256 | A/B 50 % | helpers | 4.47 | 30.0 | 33.6 | 22 | 12 | 5.3 |
| 0.3 | 256 | A/B 50 % | inline | 8.32 | 34.6 | 37.0 | 22 | 12 | 5.3 |
| 0.3 | 256 | random steps 2 | helpers | 4.65 | 41.9 | 44.7 | 22 | 22 | 16.7 |
| 0.3 | 256 | random steps 2 | inline | 14.98 | 56.2 | 58.4 | 22 | 22 | 16.0 |
| 0.5 | 64 | Modern (default) | helpers | 7.81 | 52.7 | 54.6 | 22 | 22 | 6.0 |
| 0.5 | 64 | Modern (default) | inline | 12.46 | 53.7 | 57.3 | 22 | 22 | 5.3 |
| 0.5 | 64 | A/B 50 % | helpers | 11.38 | 79.1 | 90.5 | 22 | 22 | 16.7 |
| 0.5 | 64 | A/B 50 % | inline | 20.01 | 86.7 | 100.5 | 22 | 22 | 16.0 |
| 0.5 | 64 | random steps 2 | helpers | 12.74 | 115.7 | 145.6 | 22 | 22 | 48.7 |
| 0.5 | 64 | random steps 2 | inline | 31.88 | 125.4 | 146.4 | 22 | 22 | 44.7 |
| 0.5 | 256 | Modern (default) | helpers | 7.56 | 34.3 | 35.3 | 22 | 22 | 5.3 |
| 0.5 | 256 | Modern (default) | inline | 11.64 | 36.9 | 38.2 | 22 | 22 | 5.3 |
| 0.5 | 256 | A/B 50 % | helpers | 11.06 | 53.4 | 54.4 | 22 | 22 | 16.0 |
| 0.5 | 256 | A/B 50 % | inline | 18.58 | 59.2 | 60.4 | 22 | 22 | 16.0 |
| 0.5 | 256 | random steps 2 | helpers | 11.89 | 53.9 | 55.4 | 22 | 22 | 52.0 |
| 0.5 | 256 | random steps 2 | inline | 30.55 | 76.7 | 87.1 | 22 | 22 | 44.0 |
