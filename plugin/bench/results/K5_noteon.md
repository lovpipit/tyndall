# K5 note-on fill (8-note chord, 6 layers per voice, generated)

- AMD Ryzen 9 9900X3D 12-Core Processor, 12 cores, Windows 11, 29 Oct 2026 7:49:13pm
- Band layouts: a table of all 146 (4.6 MB) built in 14.3 ms per instance; building one per voice took 74 us.
- Chord steps 0 (owns the unpitched share), -7, -3, +2, +4, +7, +9, +14; first block 256 samples; each note-on at a new
  place in the sample with the caches flushed (512 MB read through) before it. Medians of 9 note-ons.
- Direct: start + render every layer stream up to the first block. Helper threads spin (no wake-up latency: best case).
- Cache: windows for degrees -14..+14 plus the unpitched share, per layer, at the note's start position; a hit copies
  them into the voice's rings.

| shape | spray s | bands | frames / layer | rings / voice MB | 1 voice us | chord ms 1 thread | 2 | 4 | 8 | chord from cache us | top-up frames | window kB | cache MB / slot | cache build ms |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 0.15 | 1 | 14.0 | 3.0 | 2975 | 20.98 | 12.09 | 6.26 | 3.76 | 996 | 0.00 | 211 | 37 | 80 |
| 0.2 | 0.15 | 4 | 16.0 | 9.2 | 8225 | 70.01 | 37.62 | 20.20 | 10.62 | 3110 | 0.00 | 787 | 138 | 267 |
| 0.4 | 0.15 | 8 | 20.0 | 13.3 | 14475 | 111.43 | 59.63 | 32.57 | 18.29 | 5158 | 0.00 | 1490 | 262 | 453 |
| 0.6 | 0.15 | 18 | 29.0 | 46.4 | 30472 | 237.69 | 131.09 | 71.50 | 37.95 | 13014 | 0.00 | 3464 | 609 | 975 |
| 0.0 | 0.50 | 1 | 29.0 | 6.0 | 5660 | 46.54 | 24.96 | 13.09 | 7.69 | 1775 | 0.00 | 467 | 82 | 191 |
| 0.4 | 0.50 | 8 | 35.0 | 26.5 | 26097 | 193.77 | 106.87 | 55.67 | 29.84 | 9682 | 0.00 | 2479 | 436 | 765 |

K5 pass line: the chord's fill <= 5.3 ms wall clock (the reported latency), else the start-window cache is required.
