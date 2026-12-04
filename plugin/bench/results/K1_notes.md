# K1 notes

Machine: AMD Ryzen 9 9900X3D (Zen 5, 12 cores), Windows 11, MSVC Release, pffft with SSE (4-wide).
This desktop is estimated (not measured) to be roughly 1.5-1.8x faster per core than the budget's reference machines
(i5-12400 / Ryzen 5 5600 / M1), so pass/fail is judged against the budget divided by 1.7.
juce::dsp::FFT here is JUCE's portable fallback (no IPP on Windows): about 10x slower than pffft.
