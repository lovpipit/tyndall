# The first measurements on macOS (Apple Silicon), 2026-11-16

GitHub's macos-15 machine: Apple M2 Pro (Virtual), 5 cores, 15 GB, Apple clang 17, arm64. A virtual machine's
numbers: a floor for a Mac on a desk, not what one does. The sample is generated (`bench/make_bench_sample.py`,
sha256 cf013572...), the same file here and there. K6 is its short form (`gss_bench_instrument ... quick`): one run a
line, not the median of three. Put together from the runs' logs; ARCHITECTURE 13.33 says what they mean.

## This machine (Ryzen 9 9900X3D, Windows 11, AVX2), the same sample

| case | median us / voice frame | p99 | us per layer frame |
|---|---:|---:|---:|
| +2 steps, snap 1, with static | 109 | 131 | 18.2 |
| unmoved (0 steps, snap 0) | 108 | 117 | 18.1 |
| +2 steps, snap 1, without static | 107 | 123 | 17.9 |
| +2 steps, snap LFO every frame | 107 | 135 | 17.9 |
| +2 steps, snap 1, speed 2x | 213 | 240 | 17.8 |
| white noise (1002 regions per frame), +2 steps, snap 1 | 113 | 131 | 18.8 |

| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 0.57 | 6.6 | 7.0 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 0.65 | 3.2 | 3.6 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 0 | 1.73 | 33.5 | 34.3 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 2.67 | 13.4 | 21.3 | 22 | 0 | 0.0 | 0 |
| 0.4 | 256 | 2 | 2.77 | 12.5 | 12.9 | 22 | 0 | 0.0 | 0 |
| 0.4 | 256 | 0 | 8.42 | 139.0 | 139.5 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 3.92 | 16.2 | 20.4 | 22 | 0 | 0.0 | 0 |
| 0.5 | 256 | 2 | 4.03 | 13.6 | 14.7 | 22 | 0 | 0.0 | 0 |
| 0.5 | 256 | 0 | 10.35 | 159.5 | 161.4 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 0.26 | 4.7 | 13.2 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 0.33 | 3.4 | 3.6 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 1.41 | 8.5 | 9.1 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.25 | 5.3 | 6.0 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 0.30 | 1.5 | 1.6 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 1.66 | 10.1 | 10.2 | 22 | 0 | 0.0 | 0 |

## Run 43813618539 (e09a874): the portable half conversions; the bench's audio thread an ordinary thread

K3:

- Apple M2 Pro (Virtual), 5 cores, Mac OSX 15.8.2, 16 Nov 2026 6:07:18am
| case | median us / voice frame | p99 | us per layer frame |
|---|---:|---:|---:|
| +2 steps, snap 1, with static | 335 | 370 | 55.8 |
| unmoved (0 steps, snap 0) | 342 | 718 | 57.0 |
| +2 steps, snap 1, without static | 339 | 415 | 56.4 |
| +2 steps, snap LFO every frame | 351 | 398 | 58.6 |
| +2 steps, snap 1, speed 2x | 702 | 839 | 58.5 |
| white noise (1002 regions per frame), +2 steps, snap 1 | 340 | 365 | 56.6 |

K6, helpers asking for the user-interactive class:

- Apple M2 Pro (Virtual), Mac OSX 15.8.2, 16 Nov 2026 6:07:38am
| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 1.97 | 17.9 | 21.3 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 17.73 | 75.0 | 75.7 | 22 | 18 | 17.3 | 0 |
| 0.0 | 256 | 0 | 23.71 | 491.9 | 517.2 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 11.92 | 38.0 | 69.4 | 22 | 22 | 6.1 | 0 |
| 0.4 | 256 | 2 | 19.14 | 78.9 | 117.4 | 22 | 11 | 21.6 | 0 |
| 0.4 | 256 | 0 | 34.36 | 360.7 | 418.5 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 17.90 | 43.0 | 56.4 | 22 | 22 | 5.2 | 0 |
| 0.5 | 256 | 2 | 29.82 | 82.0 | 226.9 | 22 | 17 | 22.7 | 0 |
| 0.5 | 256 | 0 | 39.39 | 438.8 | 516.2 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 0.91 | 6.7 | 12.1 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 17.46 | 80.2 | 83.6 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 17.38 | 87.1 | 96.8 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.83 | 5.2 | 6.2 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 18.00 | 84.1 | 98.6 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 17.47 | 78.7 | 79.8 | 22 | 0 | 0.0 | 0 |

K6, threads as the system starts them:

- Apple M2 Pro (Virtual), Mac OSX 15.8.2, 16 Nov 2026 6:09:22am
| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 2.01 | 16.8 | 17.4 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 16.32 | 123.1 | 216.7 | 22 | 19 | 17.3 | 0 |
| 0.0 | 256 | 0 | 25.28 | 485.7 | 526.1 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 11.93 | 30.6 | 39.8 | 22 | 22 | 3.4 | 0 |
| 0.4 | 256 | 2 | 37.35 | 105.3 | 118.0 | 22 | 18 | 28.1 | 0 |
| 0.4 | 256 | 0 | 41.04 | 513.6 | 538.9 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 17.91 | 43.8 | 91.2 | 22 | 22 | 3.3 | 0 |
| 0.5 | 256 | 2 | 38.51 | 108.7 | 113.5 | 22 | 18 | 16.9 | 0 |
| 0.5 | 256 | 0 | 41.32 | 415.9 | 461.8 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 0.91 | 6.2 | 14.5 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 17.88 | 84.6 | 84.6 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 18.02 | 83.0 | 85.3 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.72 | 4.4 | 5.4 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 16.63 | 80.1 | 248.4 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 16.75 | 80.8 | 81.7 | 22 | 0 | 0.0 | 0 |

## Run 43815786259 (1ac6592): the same code; the bench's audio thread real-time (the time-constraint policy)

K3:

- Apple M2 Pro (Virtual), 5 cores, Mac OSX 15.8.2, 16 Nov 2026 6:20:47am
| case | median us / voice frame | p99 | us per layer frame |
|---|---:|---:|---:|
| +2 steps, snap 1, with static | 340 | 453 | 56.6 |
| unmoved (0 steps, snap 0) | 315 | 447 | 52.6 |
| +2 steps, snap 1, without static | 310 | 412 | 51.7 |
| +2 steps, snap LFO every frame | 310 | 404 | 51.6 |
| +2 steps, snap 1, speed 2x | 654 | 780 | 54.5 |
| white noise (1002 regions per frame), +2 steps, snap 1 | 359 | 538 | 59.9 |

K6, helpers asking for the user-interactive class:

(the audio thread: real-time, granted)
- Apple M2 Pro (Virtual), Mac OSX 15.8.2, 16 Nov 2026 6:21:05am
| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 2.05 | 19.0 | 20.6 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 12.26 | 51.8 | 52.3 | 22 | 22 | 17.3 | 0 |
| 0.0 | 256 | 0 | 19.31 | 463.5 | 516.1 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 12.41 | 32.6 | 37.2 | 22 | 22 | 2.6 | 0 |
| 0.4 | 256 | 2 | 42.88 | 102.1 | 117.1 | 22 | 18 | 17.3 | 0 |
| 0.4 | 256 | 0 | 42.77 | 585.5 | 643.4 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 19.89 | 71.4 | 100.5 | 22 | 22 | 13.9 | 0 |
| 0.5 | 256 | 2 | 28.98 | 75.8 | 85.2 | 22 | 22 | 15.7 | 0 |
| 0.5 | 256 | 0 | 41.77 | 430.3 | 503.9 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 1.05 | 10.6 | 16.3 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 4.84 | 21.9 | 23.9 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 16.75 | 79.2 | 86.9 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.79 | 4.4 | 5.5 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 17.60 | 81.2 | 90.6 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 17.44 | 80.6 | 81.4 | 22 | 0 | 0.0 | 0 |

K6 sampled for 30 s (shapes 0.4 and 0.5 mostly), the waiting left out; 7890 samples of work:

| samples | share of the work | function |
|---:|---:|---|
| 4320 | 55 % | `gss::GrainEngine::renderGrain` |
| 691 | 9 % | `gss::LayerStream::layerSpectrum` |
| 629 | 8 % | `gss::LayerStream::bandSynthesis` |
| 533 | 7 % | `radb4_ps` |
| 467 | 6 % | `gss::TileEngine::accumulateTile` |
| 208 | 3 % | `pffft_real_preprocess` |
| 190 | 2 % | `pffft_zreorder` |
| 129 | 2 % | `gss::accumulateRunsScalar` |
| 108 | 1 % | `radb2_ps` |
| 97 | 1 % | `gss::TileEngine::phaseStep` |

K3 sampled whole (mostly the building of the asset); 37117 samples of work:

| samples | share of the work | function |
|---:|---:|---|
| 15682 | 42 % | `gss::factorise` |
| 14831 | 40 % | `gss::factorise` |
| 1319 | 4 % | `gss::` |
| 1168 | 3 % | `_platform_memmove` |
| 873 | 2 % | `std::__nth_element[abi:ne190102]<std::_ClassicAlgPolicy, std::__less<v` |
| 307 | 1 % | `gss::LayerStream::layerSpectrum` |

## Run 43817176503 (592556a): the halves converted by the processor (FCVT / NEON)

K3:

- Apple M2 Pro (Virtual), 5 cores, Mac OSX 15.8.2, 16 Nov 2026 6:37:56am
| case | median us / voice frame | p99 | us per layer frame |
|---|---:|---:|---:|
| +2 steps, snap 1, with static | 278 | 374 | 46.4 |
| unmoved (0 steps, snap 0) | 292 | 417 | 48.7 |
| +2 steps, snap 1, without static | 297 | 414 | 49.5 |
| +2 steps, snap LFO every frame | 294 | 413 | 49.0 |
| +2 steps, snap 1, speed 2x | 627 | 734 | 52.2 |
| white noise (1002 regions per frame), +2 steps, snap 1 | 309 | 427 | 51.6 |

K6, helpers asking for the user-interactive class:

(the audio thread: real-time, granted)
- Apple M2 Pro (Virtual), Mac OSX 15.8.2, 16 Nov 2026 6:38:15am
| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 1.66 | 17.9 | 20.2 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 8.58 | 49.4 | 111.7 | 22 | 20 | 11.1 | 0 |
| 0.0 | 256 | 0 | 18.55 | 421.5 | 454.8 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 5.42 | 20.2 | 26.3 | 22 | 3 | 1.2 | 0 |
| 0.4 | 256 | 2 | 39.45 | 129.4 | 204.5 | 22 | 20 | 27.3 | 0 |
| 0.4 | 256 | 0 | 39.26 | 588.3 | 646.6 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 9.75 | 34.1 | 40.3 | 22 | 22 | 5.2 | 0 |
| 0.5 | 256 | 2 | 31.99 | 91.2 | 99.9 | 22 | 22 | 19.2 | 0 |
| 0.5 | 256 | 0 | 40.62 | 541.2 | 556.2 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 0.70 | 10.9 | 17.2 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 2.52 | 21.7 | 22.7 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 8.39 | 46.1 | 52.1 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.68 | 5.8 | 74.4 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 8.26 | 50.6 | 52.1 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 10.17 | 53.1 | 62.4 | 22 | 0 | 0.0 | 0 |

K6 sampled for 30 s (shapes 0.4 and 0.5 mostly), the waiting left out; 7147 samples of work:

| samples | share of the work | function |
|---:|---:|---|
| 3032 | 42 % | `gss::GrainEngine::renderGrain` |
| 1075 | 15 % | `gss::LayerStream::layerSpectrum` |
| 878 | 12 % | `radb4_ps` |
| 481 | 7 % | `gss::LayerStream::bandSynthesis` |
| 282 | 4 % | `pffft_real_preprocess` |
| 194 | 3 % | `pffft_zreorder` |
| 151 | 2 % | `gss::accumulateRunsScalar` |
| 129 | 2 % | `radb2_ps` |
| 127 | 2 % | `gss::TileEngine::phaseStep` |
| 121 | 2 % | `` |

K3 sampled whole (mostly the building of the asset); 39707 samples of work:

| samples | share of the work | function |
|---:|---:|---|
| 17431 | 44 % | `gss::factorise` |
| 16347 | 41 % | `gss::factorise` |
| 1266 | 3 % | `gss::` |
| 1135 | 3 % | `_platform_memmove` |
| 800 | 2 % | `std::__nth_element[abi:ne190102]<std::_ClassicAlgPolicy, std::__less<v` |
| 294 | 1 % | `gss::LayerStream::layerSpectrum` |
