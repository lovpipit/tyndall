# K8 memory (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 30 Oct 2026 3:37:59am
- Sample rate 44100 Hz; rings for sprays up to +-0.4 s: 131072 samples per stream.
- Private bytes of the process before and after each allocation; the counted column adds up the objects' own buffers.

| item | private MB | counted MB |
|---|---:|---:|
| slot asset, 3 min stereo, 6 layers | 174.1 | 168.1 |
| band layout table (per instance) | 5.5 | 4.6 |
| instrument, 4 voice slots (time-domain streams, grains, tiles) | 142.4 | 123.2 |
| one more set of layer streams (per voice slot: A/B or a random step) | 34.1 | 30.8 |
| the same with 65536-sample rings (sprays up to about +-0.15 s) | 22.0 | 19.2 |

K8 pass line: <= 300 MB per slot.
