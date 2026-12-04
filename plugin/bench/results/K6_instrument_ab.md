# K6 mono instrument in real time (6 layers, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 29 Oct 2026 10:02:03pm
- A note every 250 ms for 6 s (a quarter of them legato), steps -7..+7, latency 256 samples; blocks requested at
  real-time pace; time measured on the audio thread (raised priority). Helpers: raised priority, woken per note.
- p99.9 / max: block time against the block's length (pass: p99.9 <= 50 %). Late: notes whose time-domain part
  started after the note (it then fades in over 10 ms). Medians of 3 runs, configurations interleaved.

| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.2 | 64 | 2 (no frame ahead) | 3.98 | 59.8 | 96.6 | 22 | 0 | 0.0 | 0 |
| 0.2 | 64 | 2 | 4.47 | 24.5 | 31.3 | 22 | 0 | 0.0 | 0 |
| 0.2 | 256 | 2 (no frame ahead) | 3.76 | 19.9 | 20.5 | 22 | 0 | 0.0 | 0 |
| 0.2 | 256 | 2 | 4.18 | 12.9 | 20.2 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 (no frame ahead) | 7.04 | 87.0 | 95.7 | 22 | 7 | 2.9 | 0 |
| 0.4 | 64 | 2 | 6.97 | 40.6 | 55.1 | 22 | 9 | 1.7 | 0 |
| 0.4 | 256 | 2 (no frame ahead) | 6.66 | 31.6 | 33.3 | 22 | 4 | 4.5 | 0 |
| 0.4 | 256 | 2 | 7.00 | 31.7 | 35.4 | 22 | 2 | 4.1 | 0 |
| 0.5 | 64 | 2 (no frame ahead) | 7.68 | 76.6 | 178.4 | 22 | 22 | 2.6 | 0 |
| 0.5 | 64 | 2 | 8.11 | 50.9 | 215.8 | 22 | 20 | 2.7 | 0 |
| 0.5 | 256 | 2 (no frame ahead) | 7.65 | 45.7 | 62.1 | 22 | 7 | 4.5 | 0 |
| 0.5 | 256 | 2 | 7.69 | 35.4 | 47.4 | 22 | 5 | 4.1 | 0 |

K6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.
