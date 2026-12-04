# K2 spectral tile engine (1 voice, 6 layers, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 12 cores, Windows 11, 29 Oct 2026 5:17:47pm
- Source looped to 180 s at 44100 Hz; asset 168 MB, built in 2.0 s (STFT, regions, pitched share, stand-in NMF; one thread)
- Magnitude + phase planes 121 MB, region table 32 MB
- Frames 3877, regions per frame 775 (max 1294)

Median: the lowest of three passes (the least disturbed by other programs); p99 over all three.

| shape | bands | steps | snap strength | median us/frame | p99 us/frame | ms/s per voice | 8 voices % of a core |
|---:|---:|---:|---|---:|---:|---:|---:|
| 0.6 | 16 | 0 | 1.0 | 176 | 246 | 3.79 | 3.0 |
| 0.6 | 16 | 2 | 1.0 | 177 | 251 | 3.81 | 3.0 |
| 0.8 | 37 | 0 | 1.0 | 201 | 287 | 4.33 | 3.5 |
| 0.8 | 37 | 2 | 1.0 | 204 | 276 | 4.39 | 3.5 |
| 1.0 | 110 | 0 | 1.0 | 279 | 491 | 6.01 | 4.8 |
| 1.0 | 110 | 2 | 1.0 | 296 | 407 | 6.38 | 5.1 |
| 1.0 | 110 | 2 | 0.5 | 298 | 425 | 6.43 | 5.1 |
| 1.0 | 110 | 2 | LFO every frame | 316 | 439 | 6.80 | 5.4 |
| 1.0 | 110 | 2 | 1.0, without static share | 232 | 322 | 5.00 | 4.0 |

K2 pass line: 600 us per voice frame on the reference machine, i.e. about 350 us here (this desktop is about 1.7x faster per core).

| shape | steps | snap strength | render RMS vs source (dB) |
|---:|---:|---:|---:|
| 1.0 | 0 | 1.0 | -6.00 |
| 1.0 | 2 | 1.0 | -6.19 |
| 1.0 | -3 | 1.0 | -6.21 |
| 1.0 | 0 | 0.0 | -5.22 |
| 0.6 | 0 | 1.0 | -5.83 |
| 0.6 | 2 | 1.0 | -6.07 |

The layers are soft masks that sum to one in amplitude, so six independent layer clouds carry less power than the source; the expected-power gain table (architecture §3) makes this up. What matters here is that steps and snap strength barely move the level.

White noise, 1005 regions per frame (max 1043):

| shape | bands | steps | median us/frame | p99 us/frame |
|---:|---:|---:|---:|---:|
| 0.6 | 16 | 0 | 206 | 281 |
| 1.0 | 110 | 0 | 323 | 550 |
| 1.0 | 110 | 2 | 354 | 495 |
