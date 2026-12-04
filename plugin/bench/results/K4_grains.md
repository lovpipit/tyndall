# K4 time-domain grains (1 voice, 6 layers, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 12 cores, Windows 11, 29 Oct 2026 6:21:04pm
- 10 s of output in 512-sample blocks per case; the layer streams (+2 steps) are rendered ahead as the grains need.
- Shapes above 0 split each layer into sub-bands (decimated band streams), one grain stream per layer and band;
  rings of 65536 samples per stream (about 1.5 s back), the bands' rings at their own rates.

| case | bands | grains ms/s | layer streams ms/s | worst grain block us | grains sounding | rings per voice MB |
|---|---:|---:|---:|---:|---:|---:|
| shape 0 (30 ms), overlap 2 | 1 | 0.56 | 3.33 | 46 | 12.0 | 3.0 |
| shape 0, overlap 4 | 1 | 1.00 | 3.04 | 30 | 24.3 | 3.0 |
| shape 0, octaves + reverse + random | 1 | 0.84 | 2.84 | 20 | 12.0 | 3.0 |
| shape 0, speed 2x | 1 | 0.49 | 5.63 | 15 | 12.0 | 3.0 |
| shape 0.2 (58 ms) | 4 | 2.83 | 7.41 | 100 | 48.9 | 9.2 |
| shape 0.4 (112 ms) | 8 | 7.59 | 9.92 | 144 | 98.1 | 13.3 |
| shape 0.5 (155 ms) | 11 | 11.66 | 10.95 | 244 | 133.0 | 15.0 |
| shape 0.6 (216 ms) | 18 | 20.66 | 17.33 | 610 | 214.7 | 23.2 |

K4 pass line: grains <= 15 ms/s per voice on the reference machine (about 9 ms/s here).
