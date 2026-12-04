# Tyndall

A spectral granular sampler (VST3, AU on macOS) by Marlou Audio. Drop in a sound; it is split into
timbre layers, each with its own playhead, and played from MIDI as grains (short time-domain grains
or long spectral tiles), snapped to the key — or to a chord you send it.

一个频谱颗粒采样器：拖进一段声音，它被拆成几个音色层，每层有自己的播放头，用 MIDI 按调（或按你送进来的和弦）演奏出颗粒。

> **Status: test builds.** Current version 0.5.1. Windows (VST3, x64, AVX2) and macOS (Apple silicon,
> VST3 + AU). Not yet tried widely in hosts; expect rough edges.

## Building

Requires CMake, Ninja and a C++17 compiler (MSVC 2022+ on Windows, Xcode/clang on macOS). The two
dependencies are kept as their own checkouts, pinned in [DEPENDENCIES.md](DEPENDENCIES.md):

```bash
git clone --depth 1 --branch 9.0.2 https://github.com/juce-framework/JUCE .deps/JUCE
git clone https://github.com/marton78/pffft extern/pffft
git -C extern/pffft checkout ff917457cfd357d04a0bcaaf686cd9bab047a4dc
cmake -S plugin -B plugin/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build plugin/build
ctest --test-dir plugin/build --output-on-failure
```

On Windows `plugin/build.bat` does the same from a Visual Studio environment. The VST3 to install is
the assembled folder `plugin/build/vst3/Tyndall.vst3` (a small shell plus `engine-avx2.dll`).

## Layout

| Path | What |
|---|---|
| `plugin/src/core` | The engine: analysis, layers, grains and tiles, effects (no JUCE GUI) |
| `plugin/src/plugin` | The plug-in: parameters, state, presets, the editor and its GPU view |
| `plugin/tests`, `plugin/bench` | Tests and measurements |
| `proto` | The Python prototype the engine was worked out in |
| `docs` | Design notes (mostly in Chinese): `PRODUCT_SPEC.md`, `ARCHITECTURE.md`, `ART_DIRECTION.md`, mockups in `docs/art` |

## License

Tyndall is free software under the **GNU Affero General Public License v3.0** — see [LICENSE](LICENSE).
Copyright (C) 2026 Marlou Audio.

Third-party parts, each under its own license:

- [JUCE](https://github.com/juce-framework/JUCE) (used under its AGPLv3 option), which also brings the
  VST3 SDK (MIT).
- [pffft](https://github.com/marton78/pffft) — BSD-like license (`extern/pffft/LICENSE.txt`).
- [Inter](https://rsms.me/inter/) font — SIL Open Font License 1.1 (`plugin/resources/fonts/Inter-LICENSE.txt`).
