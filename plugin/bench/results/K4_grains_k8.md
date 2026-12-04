# K4 time-domain grains (1 voice, 6 layers, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 12 cores, Windows 11, 30 Oct 2026 3:37:45am
- 10 s of output in 512-sample blocks per case; the layer streams (+2 steps) are rendered ahead as the grains need.
- Shapes above 0 split each layer into sub-bands (decimated band streams), one grain stream per layer and band;
  rings of 65536 samples per stream (about 1.5 s back), the bands' rings at their own rates.

| case | bands | grains ms/s | layer streams ms/s | worst grain block us | grains sounding | rings per voice MB |
|---|---:|---:|---:|---:|---:|---:|
| shape 0 (30 ms), overlap 2 | 1 | 0.50 | 2.41 | 13 | 12.3 | 3.0 |
| shape 0, overlap 4 | 1 | 0.97 | 2.40 | 20 | 23.9 | 3.0 |
| shape 0, octaves + reverse + random | 1 | 0.91 | 2.41 | 23 | 11.6 | 3.0 |
| shape 0, speed 2x | 1 | 0.51 | 4.82 | 11 | 12.3 | 3.0 |
| shape 0.2 (58 ms) | 4 | 3.17 | 6.16 | 77 | 48.1 | 9.2 |
| shape 0.4 (112 ms) | 8 | 8.71 | 8.55 | 230 | 94.6 | 13.3 |
| shape 0.5 (155 ms) | 11 | 13.77 | 9.22 | 320 | 132.9 | 15.0 |
| shape 0.6 (216 ms) | 18 | 23.06 | 13.79 | 496 | 217.0 | 23.2 |

K4 pass line: grains <= 15 ms/s per voice on the reference machine (about 9 ms/s here).
