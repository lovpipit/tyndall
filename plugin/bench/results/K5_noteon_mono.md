# K5 note-on fill, one note (mono), 6 layers (generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, Windows 11, 30 Oct 2026 3:35:05am
- Steps +2, owns the unpitched share; first block 256 samples; caches flushed before each note-on; medians of 9.
- The 6 layer streams are filled one per job on 1 / 2 / 3 / 6 threads (helpers spinning: best case).

| shape | spray s | bands | 1 thread ms | 2 | 3 | 6 |
|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 0.15 | 1 | 1.40 | 0.73 | 0.52 | 0.47 |
| 0.2 | 0.15 | 4 | 4.05 | 2.14 | 1.48 | 0.75 |
| 0.3 | 0.15 | 5 | 3.76 | 1.98 | 1.35 | 0.75 |
| 0.4 | 0.15 | 8 | 6.63 | 3.46 | 2.35 | 1.31 |
| 0.5 | 0.15 | 11 | 8.20 | 4.37 | 2.89 | 1.56 |
| 0.6 | 0.15 | 18 | 14.23 | 7.75 | 5.09 | 2.64 |
| 0.0 | 0.50 | 1 | 3.14 | 1.62 | 1.11 | 1.02 |
| 0.4 | 0.50 | 8 | 12.16 | 6.32 | 4.31 | 2.37 |

Pass line: <= 5.3 ms wall clock (the reported latency).
