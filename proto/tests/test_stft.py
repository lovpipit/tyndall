import numpy as np
import pytest

from gss.stft import istft, stft


@pytest.mark.parametrize('n_fft, hop', [(2048, 512), (16384, 2048)])
def test_roundtrip(n_fft, hop):
    rng = np.random.default_rng(0)
    n = 44100 + 777
    t = np.arange(n) / 44100
    x = 0.5 * np.sin(2 * np.pi * 440 * t) + 0.2 * rng.uniform(-1, 1, n)
    X = stft(x, n_fft, hop)
    assert X.dtype == np.complex64
    assert X.shape[0] == n_fft // 2 + 1
    y = istft(X, n_fft, hop, n)
    assert y.shape == (n,)
    assert np.max(np.abs(y - x)) < 1e-5


def test_frame_count_and_alignment():
    x = np.zeros(10000)
    x[5000] = 1.0
    X = stft(x, 1024, 256)
    assert X.shape[1] == -(-10000 // 256) + 1
    energy = np.sum(np.abs(X) ** 2, axis=0)
    # Centred framing puts the impulse at frame round(5000 / 256) = 20 (uncentred would give 18).
    assert energy.argmax() == 20


def test_short_signal():
    x = np.array([0.1, -0.2, 0.3])
    y = istft(stft(x, 256, 64), 256, 64, len(x))
    assert np.allclose(y, x, atol=1e-6)
