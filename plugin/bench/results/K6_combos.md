# K6b heavy combinations, time-domain part of one note (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 29 Oct 2026 11:45:21pm
- A/B and random steps per grain = one set of layer streams per source and step offset, each with its share of
  the grains (Poisson thinning). Fill: up to the first 512 samples, caches flushed, median of 5; wall clock on 4
  helper threads (woken by semaphore). Steady: ms of one thread per second of output. Rings: 65536 samples per
  stream plus the band pool for the narrowest layout.

| combination | sets | layers | shape | fill ms (1 thread) | fill wall ms (4 helpers) | steady ms/s | rings / voice MB |
|---|---:|---:|---:|---:|---:|---:|---:|
| base | 1 | 6 | 0.0 | 1.9 | 0.7 | 3.4 | 26 |
| base | 1 | 6 | 0.4 | 8.6 | 3.3 | 21.3 | 26 |
| base | 1 | 6 | 0.5 | 10.4 | 4.1 | 26.8 | 26 |
| A/B | 2 | 6 | 0.0 | 3.4 | 1.4 | 6.4 | 52 |
| A/B | 2 | 6 | 0.4 | 15.1 | 6.4 | 32.6 | 52 |
| A/B | 2 | 6 | 0.5 | 20.4 | 7.5 | 43.0 | 52 |
| random steps +-1 | 3 | 6 | 0.0 | 4.8 | 1.9 | 9.9 | 79 |
| random steps +-1 | 3 | 6 | 0.4 | 22.9 | 8.3 | 44.3 | 79 |
| random steps +-1 | 3 | 6 | 0.5 | 28.4 | 10.3 | 58.5 | 79 |
| random steps +-2 | 5 | 6 | 0.0 | 8.4 | 2.9 | 16.1 | 131 |
| random steps +-2 | 5 | 6 | 0.4 | 39.5 | 14.6 | 73.8 | 131 |
| random steps +-2 | 5 | 6 | 0.5 | 51.8 | 16.7 | 89.9 | 131 |
| A/B x random +-2 | 10 | 6 | 0.0 | 15.5 | 5.5 | 30.8 | 262 |
| A/B x random +-2 | 10 | 6 | 0.4 | 76.7 | 27.9 | 145.7 | 262 |
| A/B x random +-2 | 10 | 6 | 0.5 | 98.9 | 34.1 | 165.0 | 262 |
| 16 layers | 1 | 16 | 0.0 | 5.0 | 1.6 | 10.4 | 70 |
| 16 layers | 1 | 16 | 0.4 | 20.7 | 7.9 | 55.8 | 70 |
| 16 layers | 1 | 16 | 0.5 | 27.3 | 9.7 | 76.0 | 70 |
| 16 layers x A/B | 2 | 16 | 0.0 | 8.9 | 3.7 | 18.1 | 140 |
| 16 layers x A/B | 2 | 16 | 0.4 | 41.2 | 14.4 | 91.5 | 140 |
| 16 layers x A/B | 2 | 16 | 0.5 | 55.1 | 17.8 | 119.3 | 140 |
| scan 4x | 1 | 6 | 0.0 | 2.3 | 0.9 | 11.8 | 26 |
| scan 4x | 1 | 6 | 0.4 | 15.6 | 6.2 | 49.3 | 26 |
| scan 4x | 1 | 6 | 0.5 | 19.3 | 6.7 | 60.8 | 26 |

Budget: fill wall <= 5.3 ms (the reported latency); steady: 30 % of a core = 300 ms/s on the reference machine
(about 1.7x slower), less what the spectral tiles and the other voice use.
