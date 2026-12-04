# K3 LayerStream (1 voice = 6 layer streams, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 12 cores, Windows 11, 29 Oct 2026 5:17:55pm
- Source looped to 180 s at 44100 Hz; asset 168 MB, built in 1.9 s (STFT, regions with frame-to-frame matches, pitched share, stand-in NMF; one thread)
- Ring per stream 65536 samples x 2 channels; one voice holds 3.0 MB of rings

| case | median us / voice frame | p99 | us per layer frame |
|---|---:|---:|---:|
| +2 steps, snap 1, with static | 131 | 172 | 21.8 |
| unmoved (0 steps, snap 0) | 123 | 147 | 20.4 |
| +2 steps, snap 1, without static | 130 | 155 | 21.6 |
| +2 steps, snap LFO every frame | 130 | 161 | 21.6 |
| +2 steps, snap 1, speed 2x | 260 | 332 | 21.6 |
| white noise (1005 regions per frame), +2 steps, snap 1 | 134 | 267 | 22.3 |

K3 pass line: 300 us per voice frame on the reference machine, i.e. about 175 us here (this desktop is about 1.7x faster per core).
