# macOS (Apple Silicon) with the grains and the layer streams by two fours, 2026-11-16

Run 43821036892 (96b80a9) on GitHub's macos-15 machine (Apple M2 Pro, virtual, 5 cores): the same generated sample and
programs as `MAC_first_measurements.md`, whose tables are the before (and this machine's, for comparison). K6 is its
short form: one run a line. ARCHITECTURE 13.34.

K3:

- Apple M2 Pro (Virtual), 5 cores, Mac OSX 15.8.2, 16 Nov 2026 7:10:01am
| case | median us / voice frame | p99 | us per layer frame |
|---|---:|---:|---:|
| +2 steps, snap 1, with static | 157 | 269 | 26.1 |
| unmoved (0 steps, snap 0) | 157 | 257 | 26.1 |
| +2 steps, snap 1, without static | 155 | 253 | 25.9 |
| +2 steps, snap LFO every frame | 156 | 255 | 25.9 |
| +2 steps, snap 1, speed 2x | 319 | 415 | 26.6 |
| white noise (1002 regions per frame), +2 steps, snap 1 | 163 | 263 | 27.2 |

K6 (the audio thread real-time, the helpers asking for the user-interactive class):

(the audio thread: real-time, granted)
- Apple M2 Pro (Virtual), Mac OSX 15.8.2, 16 Nov 2026 7:10:18am
| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.0 | 64 | 2 | 0.78 | 9.1 | 13.1 | 22 | 0 | 0.0 | 0 |
| 0.0 | 256 | 2 | 3.87 | 29.9 | 30.5 | 22 | 11 | 5.7 | 0 |
| 0.0 | 256 | 0 | 12.92 | 282.3 | 283.2 | 22 | 0 | 0.0 | 0 |
| 0.4 | 64 | 2 | 3.08 | 14.1 | 16.8 | 22 | 0 | 0.0 | 0 |
| 0.4 | 256 | 2 | 18.00 | 65.0 | 76.7 | 22 | 21 | 21.5 | 0 |
| 0.4 | 256 | 0 | 35.83 | 658.4 | 683.2 | 22 | 0 | 0.0 | 0 |
| 0.5 | 64 | 2 | 5.18 | 25.8 | 27.4 | 22 | 4 | 1.1 | 0 |
| 0.5 | 256 | 2 | 25.86 | 90.6 | 97.0 | 22 | 22 | 22.7 | 0 |
| 0.5 | 256 | 0 | 35.16 | 702.5 | 735.6 | 22 | 0 | 0.0 | 0 |
| 0.8 | 64 | 2 | 0.37 | 6.2 | 10.4 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 2 | 1.83 | 21.4 | 27.1 | 22 | 0 | 0.0 | 0 |
| 0.8 | 256 | 0 | 8.28 | 52.0 | 52.2 | 22 | 0 | 0.0 | 0 |
| 1.0 | 64 | 2 | 0.37 | 4.3 | 29.1 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 2 | 8.32 | 58.6 | 61.1 | 22 | 0 | 0.0 | 0 |
| 1.0 | 256 | 0 | 10.63 | 49.2 | 49.7 | 22 | 0 | 0.0 | 0 |

K6 sampled for 30 s (shapes 0.4 and 0.5 mostly), the waiting left out; 5736 samples of work:

| samples | share of the work | function |
|---:|---:|---|
| 1722 | 30 % | `gss::GrainEngine::renderGrain` |
| 970 | 17 % | `radb4_ps` |
| 660 | 12 % | `gss::LayerStream::bandSynthesis` |
| 354 | 6 % | `gss::LayerStream::layerSpectrum` |
| 319 | 6 % | `pffft_real_preprocess` |
| 249 | 4 % | `pffft_zreorder` |
| 184 | 3 % | `gss::accumulateRunsScalar` |
| 166 | 3 % | `radb2_ps` |
| 164 | 3 % | `gss::TileEngine::phaseStep` |
| 162 | 3 % | `gss::TileEngine::accumulateTile` |
| 109 | 2 % | `` |
| 93 | 2 % | `gss::addRotatedRegionsScalar` |

K3 sampled whole (mostly the building of the asset); 38122 samples of work:

| samples | share of the work | function |
|---:|---:|---|
| 16592 | 44 % | `gss::factorise` |
| 15773 | 41 % | `gss::factorise` |
| 1201 | 3 % | `gss::` |
| 1130 | 3 % | `_platform_memmove` |
| 936 | 2 % | `std::__nth_element[abi:ne190102]<std::_ClassicAlgPolicy, std::__less<v` |
| 279 | 1 % | `gss::buildSlotAsset` |
