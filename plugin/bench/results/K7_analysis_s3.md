# K7 analysis time and memory (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 24 logical CPUs, Windows 11, 4 Nov 2026 1:22:15am
- 3 minutes of stereo at 44100 Hz (the sample looped). Full build: transient split (2048 / 512), STFT 8192 / 2048 of the rest, region table, pitched share, KL-NMF (6 layers, 200 iterations), fold. Times in seconds; 4 threads is the median of 3 runs.
- Extra peak: the process's private bytes during the build above what it held before (sampled every ms; the OS's own peak in brackets where it shows), including the finished asset.

| threads | transients | STFT | regions | pitched share | NMF | fold | total | extra peak MB | asset MB |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 4 | 1.28 | 0.21 | 0.33 | 0.35 | 2.04 | 0.35 | **4.56** | 260 (260) | 190 |
| 2 | 2.51 | 0.39 | 0.32 | 0.69 | 3.40 | 0.66 | **7.98** | 257 (258) | 190 |
| 1 | 4.76 | 0.74 | 0.33 | 1.37 | 5.94 | 1.28 | **14.43** | 259 | 190 |
| 4, no transients, stand-in layers (as before K7) | 0.01 | 0.21 | 0.42 | 0.35 | 0.00 | 0.11 | **1.09** | 176 | 168 |

K7 pass line: 3 minutes on 4 threads <= 20 s, extra peak memory <= 400 MB.
