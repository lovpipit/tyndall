# K6 instrument: asset with the transients apart vs the whole input (generated)

- transients apart: 567.4 regions per frame on average, at most 1043
- whole input: 775.4 regions per frame on average, at most 1294

| shape | block | helpers | asset | mean % | p99.9 % | max % | notes | late | worst late ms |
|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|
| 0.4 | 256 | 0 | transients apart | 9.52 | 165.1 | 171.7 | 22 | 0 | 0.0 |
| 0.4 | 256 | 0 | whole input | 9.44 | 154.2 | 196.3 | 22 | 0 | 0.0 |
| 0.4 | 256 | 2 | transients apart | 7.11 | 33.6 | 33.7 | 22 | 13 | 10.3 |
| 0.4 | 256 | 2 | whole input | 7.35 | 35.8 | 36.7 | 22 | 14 | 11.5 |
| 0.5 | 256 | 0 | transients apart | 11.86 | 223.1 | 282.2 | 22 | 0 | 0.0 |
| 0.5 | 256 | 0 | whole input | 12.87 | 277.7 | 310.3 | 22 | 0 | 0.0 |
| 0.5 | 256 | 2 | transients apart | 8.77 | 34.3 | 34.5 | 22 | 14 | 11.5 |
| 0.5 | 256 | 2 | whole input | 8.64 | 32.8 | 34.5 | 22 | 14 | 11.1 |
