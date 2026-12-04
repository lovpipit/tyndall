# Dependencies

Kept as their own git checkouts, not in this repository (see `.gitignore`).

| Path | Source | Pinned at |
|---|---|---|
| `.deps/JUCE` | https://github.com/juce-framework/JUCE | tag `9.0.2`, commit `72782788ce18c2d4d760b28e0921d6ffc6431102` |
| `extern/pffft` | https://github.com/marton78/pffft | commit `ff917457cfd357d04a0bcaaf686cd9bab047a4dc` |

Fresh checkout:

```bash
git clone --depth 1 --branch 9.0.2 https://github.com/juce-framework/JUCE .deps/JUCE
git clone https://github.com/marton78/pffft extern/pffft
git -C extern/pffft checkout ff917457cfd357d04a0bcaaf686cd9bab047a4dc
```
