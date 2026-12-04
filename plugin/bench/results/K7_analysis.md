# K7 analysis time and memory (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 24 logical CPUs, Windows 11, 30 Oct 2026 3:01:03pm
- 3 minutes of stereo at 44100 Hz (the sample looped). Full build: transient split (2048 / 512), STFT 8192 / 2048 of the rest, region table, pitched share, KL-NMF (6 layers, 200 iterations), fold. Times in seconds; 4 threads is the median of 3 runs.
- Extra peak: the process's private bytes during the build above what it held before (sampled every ms; the OS's own peak in brackets where it shows), including the finished asset.

| threads | transients | STFT | regions | pitched share | NMF | fold | total | extra peak MB | asset MB |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 4 | 1.19 | 0.20 | 0.30 | 0.32 | 1.88 | 0.02 | **3.91** | 259 (260) | 190 |
| 2 | 2.24 | 0.36 | 0.27 | 0.63 | 3.19 | 0.04 | **6.73** | 259 | 190 |
| 1 | 3.98 | 0.64 | 0.28 | 1.20 | 5.04 | 0.09 | **11.23** | 259 | 190 |
| 4, no transients, stand-in layers (as before K7) | 0.01 | 0.19 | 0.38 | 0.33 | 0.00 | 0.02 | **0.93** | 178 | 168 |

K7 pass line: 3 minutes on 4 threads <= 20 s, extra peak memory <= 400 MB.
