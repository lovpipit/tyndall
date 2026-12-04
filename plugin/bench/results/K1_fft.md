# K1 real FFT, forward + inverse (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 12 cores, Windows 11
- 29 Oct 2026 4:30:58am

| N | pffft packed us (median / p99) | pffft ordered us | juce::dsp::FFT us | round-trip max error |
|---:|---:|---:|---:|---:|
| 2048 | 2.32 / 2.61 | 2.63 / 2.72 | 28.9 / 29.6 | 3.58e-07 |
| 4096 | 4.82 / 4.95 | 5.53 / 5.69 | 49.0 / 52.0 | 3.28e-07 |
| 8192 | 11.30 / 11.74 | 13.20 / 13.40 | 126.7 / 131.5 | 4.17e-07 |
| 16384 | 24.03 / 24.77 | 27.87 / 29.37 | 236.9 / 263.9 | 4.47e-07 |

Hot-cache timing, 41 rounds after a 100 ms warm-up. K1 pass line: 8192 <= 30 us.
