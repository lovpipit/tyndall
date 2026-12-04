# Granular Spectral Synth — 离线原型规格（路线 3+1）

> 2026-10-30：下文提到的 `out/`、`out_stereo/` 试听文件已按用户要求删除（放进了回收站）。需要时先用 `run_demo.py` 生成 `out_stereo/02_snapped_full.wav` 等输入，再跑其他演示脚本。

## 目标

验证这条处理链能否产出"无论颗粒怎么随机移调都始终在调内"的颗粒云：

1. **路线 3**：把音频的分音逐个吸附到选定调性（峰值锁定相位声码器）。
2. **路线 1**：按调内音级把吸附后的频谱切成 7 层（每层只含一个音名的所有八度）。
3. 每层独立做颗粒，grain 只在**调内音级之间**移调（diatonic shift），因此天然不会跑调。

同时渲染"Quanta / Portal 式"对照组：对整段原声做颗粒，grain 的移调量被量化为调内音程，但整个 grain 被整体平移——用来证明这种做法会跑调。

## 约束

- Python 3.11，依赖只用 `numpy`、`scipy`、`soundfile`、`pytest`。**核心代码不得依赖 librosa**（方便以后移植到 C++/JUCE）。
- 处理用单声道 float64；STFT 矩阵存 `complex64`，形状 `(n_bins, n_frames)`。
- 函数尽量纯函数，不用全局状态；随机性一律通过传入的 `np.random.Generator` 或 seed。
- 带类型标注，docstring 简短。不要写多余注释。

## 目录

```
proto/
  SPEC.md
  run_demo.py
  gss/__init__.py
  gss/scale.py
  gss/stft.py
  gss/hpss.py
  gss/snap.py
  gss/layers.py
  gss/granular.py
  gss/measure.py
  tests/conftest.py      # 把 proto/ 加入 sys.path
  tests/test_scale.py
  tests/test_stft.py
  tests/test_hpss.py
  tests/test_snap.py
  tests/test_layers.py
  tests/test_granular.py
  tests/test_measure.py
```

运行测试：`cd proto && python -m pytest -q`

---

## 1. `gss/scale.py` — 调性与音高

- `NOTE_NAMES = ['C','C#','D','D#','E','F','F#','G','G#','A','A#','B']`
- `MODES`：`major (0,2,4,5,7,9,11)`、`minor (0,2,3,5,7,8,10)`、`dorian (0,2,3,5,7,9,10)`、`phrygian (0,1,3,5,7,8,10)`、`lydian (0,2,4,6,7,9,11)`、`mixolydian (0,2,4,5,7,9,10)`。
- `@dataclass(frozen=True) class Key: root_pc: int; mode: str`
  - `intervals` → 该调式音程元组
  - `pcs` → 按级数顺序的绝对音级元组（A major → `(9,11,1,2,4,6,8)`）
  - `triad_pcs` → 主和弦音级（第 0、2、4 级）
- `parse_key(name: str, mode: str = 'major') -> Key`：接受 `A`、`a`、`C#`、`Db`、`Bb` 等；非法输入抛 `ValueError`。
- `freq_to_midi(f, a4=440.0)`、`midi_to_freq(m, a4=440.0)`：支持标量和 ndarray。
- `snap_midi(midi: float, key: Key, tie_cents: float = 20.0) -> int`
  - 找出 `midi` 两侧最近的调内整数音 `lo <= midi <= hi`（若 `midi` 恰为调内整数音则直接返回）。
  - 若 `|(midi-lo) - (hi-midi)| * 100 <= tie_cents` 视为**平局**：恰有一个是主和弦音则选它，否则选低的那个。
  - 否则选更近的。
- `snap_midi_array(midi: np.ndarray, key, tie_cents=20.0) -> np.ndarray[int]`：向量化实现，语义与 `snap_midi` 完全一致（不要用 `np.vectorize` 包装标量版本）。
- `degree_index(pc, key) -> int`：不在调内抛 `ValueError`。
- `degree_offset(deg: int, key) -> int`：任意整数级数（可为负）相对根音的半音数 = `12*(deg//7) + intervals[deg % 7]`。
- `diatonic_shift_semitones(src_pc, steps, key) -> int` = `degree_offset(d+steps) - degree_offset(d)`，`d = degree_index(src_pc)`。
- `quantized_scale_shift(steps, key) -> int` = `degree_offset(steps)`（对照组用的"Quanta 式"量化移调量）。

## 2. `gss/stft.py`

- `stft(x, n_fft, hop) -> complex64 (n_fft//2+1, n_frames)`
  - 窗：周期 Hann，`scipy.signal.get_window('hann', n_fft)`。
  - 两端各补 `n_fft//2` 个零（居中），末尾再补零使最后一帧完整；第 m 帧从补零后信号的 `m*hop` 开始。
- `istft(X, n_fft, hop, length) -> float64 (length,)`
  - 每帧 irfft × 同一 Hann 窗，重叠相加；除以窗平方的 OLA 和（和 ≤ 1e-8 的位置输出 0）；去掉前端补零，裁到 `length`。
- 要求：`istft(stft(x))` 与 `x` 的最大绝对误差 < 1e-5，对 `(2048, 512)` 和 `(16384, 2048)` 都成立。

## 3. `gss/hpss.py` — 谐波 / 噪声分离

`hpss(x, sr, n_fft=2048, hop=512, kernel_time=31, kernel_freq=31, power=2.0) -> (harmonic, noise)`

- `S = |X|`；`H = median_filter(S, size=(1, kernel_time))`；`P = median_filter(S, size=(kernel_freq, 1))`（`scipy.ndimage.median_filter`, `mode='reflect'`）。
- `Mh = H**p / (H**p + P**p + 1e-12)`；`harmonic = istft(X * Mh)`；`noise = x - harmonic`（保证两者相加严格还原）。

## 4. `gss/snap.py` — 分音吸附到调内（核心，Laroche–Dolson 峰值锁定）

```python
@dataclass(frozen=True)
class SnapConfig:
    n_fft: int = 16384
    hop: int = 2048
    fmin: float = 50.0
    fmax: float = 5000.0
    peak_rel_db: float = -50.0   # 峰值须 >= 本帧频段内最大幅度 * 10**(peak_rel_db/20)
    abs_floor: float = 1e-7
    tie_cents: float = 20.0
    strength: float = 1.0        # 0 = 不动，1 = 完全吸附
    a4: float = 440.0
    track_tol_bins: int = 3

@dataclass
class SnapResult:
    band: np.ndarray          # complex64，吸附后的 [fmin, fmax] 频段（频段外为 0）
    out_of_band: np.ndarray   # complex64，频段外原样保留的内容（频段内为 0）
    labels: np.ndarray        # int8，频段内每个 bin 的目标音级 0..11，频段外为 -1
    n_fft: int
    hop: int
    length: int
    stats: dict
```

`snap_to_key(x, sr, key, cfg=SnapConfig()) -> SnapResult`：

1. `X = stft(x)`，取 `mag`、`phase`。频段 bin 范围 `k_lo = ceil(fmin*N/sr)`，`k_hi = floor(fmax*N/sr)`。`out_of_band` = X 把频段内清零。`Y`（band）初始化为 0，`labels` 初始化为 -1。
2. **瞬时频率**（Hz）：`omega_k = 2πk/N`；m ≥ 1 时 `dphi = wrap(phase[:,m] - phase[:,m-1] - omega_k*hop)`（wrap 到 (-π, π]），`inst = (omega_k + dphi/hop) * sr / (2π)`；m = 0 时 `inst = k*sr/N`。
3. 逐帧 m：
   1. **找峰**：`k ∈ [k_lo+1, k_hi-1]`，`mag[k] > mag[k-1]` 且 `mag[k] >= mag[k+1]` 且 `mag[k] >= max(abs_floor, 频段内最大幅度 * 10**(peak_rel_db/20))`。
   2. 没有峰：频段原样拷进 Y（不移动），labels 用各 bin 中心频率吸附后的音级，进入下一帧。
   3. **影响区域**：相邻两峰之间的边界 = 两峰之间幅度最小的 bin（边界 bin 归右侧区域）；第一个区域起点 = `k_lo`，最后一个区域终点 = `k_hi`。
   4. 对每个峰（bin `kp`，瞬时频率 `fp`）：
      - 若 `fp` 不在 `[fmin, fmax]`：Δ = 0、θ = 0，目标音 = 该 bin 中心频率吸附的结果。
      - 否则 `midi_p = freq_to_midi(fp)`，`t = snap_midi(midi_p)`，`ft = fp * 2**((t - midi_p) * strength / 12)`。
      - 整数 bin 位移 `Δ = round((ft - fp) * N / sr)`。
      - **相位旋转**：在上一帧的峰里找 `|k_prev - kp| <= track_tol_bins` 的最近峰（只按位置匹配，不要求目标音相同，这样分音跨过平局边界时相位仍连续），`θ = θ_prev + 2π(ft - fp)*hop/sr`；找不到就是新轨迹，`θ = 2π(ft - fp)*hop/sr`。
      - 区域 `[a, b]` 整体搬移：`Y[a+Δ : b+Δ+1, m] += X[a : b+1, m] * exp(1j(θ + πΔ))`。帧从窗口起点开始，bin k 自带 `(-1)^k` 相位项，所以奇数 Δ 必须翻转符号，否则 Δ 变化时轨迹会跳 π、重叠相加时相互抵消。落到 `[k_lo, k_hi]` 之外的部分丢弃（用切片，不要逐 bin 循环）。
      - **标签**：对每个目标 bin，记录贡献能量 `|X|²` 最大的那个区域的目标音级 `t % 12`。
   5. 本帧频段内仍为 -1 的 bin：用 bin 中心频率吸附后的音级填上（保证频段内标签全覆盖）。
   6. 保存本帧的峰列表 `(kp, t, θ)` 供下一帧追踪（用 `np.searchsorted` 之类，不要 O(n²)）。
4. `stats`：峰的能量加权平均位移（cents）、改变了音级的峰能量占比、平均每帧峰数、帧数。
5. 另外提供 `snapped_signal(res) -> np.ndarray` = `istft(res.band + res.out_of_band, ...)`。

不变量：`strength = 0` 时 Δ = 0、θ = 0，输出应与输入几乎一致。

## 5. `gss/layers.py` — 按音级分层

- `layer_names(key) -> list[tuple[int, int, str]]`：`(degree, pc, name)`，按级数顺序。
- `layer_stft(res, pc) -> complex64` = `res.band * (res.labels == pc)`。
- `render_layers(res, key) -> dict[str, np.ndarray]`：键为音名（如 `'A'`、`'C#'`），逐层 istft（**一次只算一层**，省内存）；另加 `'residual'` = `istft(out_of_band + 标签不在调内的 band 部分)`。
- 不变量：所有层 + residual 之和 ≈ `snapped_signal(res)`（误差 < 峰值的 1e-4）。

## 6. `gss/granular.py` — 颗粒引擎

```python
@dataclass(frozen=True)
class GrainParams:
    grain_ms: float = 120.0
    grain_jitter: float = 0.3        # grain 长度相对抖动 ±
    density: float = 10.0            # 每条流每秒 grain 数（泊松过程）
    scan_start: float = 0.0          # 输出开头对应的源位置（0..1）
    scan_end: float = 1.0            # 输出结尾对应的源位置（0..1）
    pos_jitter_s: float = 0.3
    degree_jitter: int = 2           # 随机级数 ∈ [-dj, dj]
    octave_prob: float = 0.15        # 额外 ±12 半音的概率（正负随机）
    harmony_steps: tuple[int, ...] = ()  # 每个 grain 额外按这些级数生成和声副本
    harmony_gain: float = 0.6
    pan_spread: float = 0.8
    gain: float = 1.0
```

- `granulate(src, sr, out_len, semis_fn, params, rng) -> ndarray (out_len, 2)`：通用引擎。
  - onset 按密度为 `density` 的泊松过程生成。
  - 每个 grain：长度 `L = grain_ms*(1+U(-gj,gj))` 毫秒换算成样本；`semis_fn(rng) -> list[int]`，第一个是主 grain，其余是和声副本（增益 × `harmony_gain`）。
  - 每个移调值：`ratio = 2**(semis/12)`；源起点 = 扫描位置 × 源长 + `U(-pj, pj)*sr`，夹在 `[0, len(src) - L*ratio - 1]`；用 `np.interp` 按 `ratio` 步长读取 L 个样本；乘对称 Hann 窗。
  - 声像 `p ∈ U(-pan_spread, pan_spread)`，等功率：`l = cos((p+1)π/4)`，`r = sin((p+1)π/4)`。
  - 每个 grain 增益 `params.gain / sqrt(max(1, density * grain_ms / 1000))`。
- `cloud_layered(layers: dict[int, ndarray], noise: ndarray | None, sr, key, out_len, params, seed) -> ndarray (out_len, 2)`
  - `layers` 的键是音级 pc。每层用 `np.random.default_rng([seed, pc])`。
  - 主 grain 移调 = `diatonic_shift_semitones(pc, s)`（`s` 在 `[-dj, dj]` 随机）+ 可能的 ±12；和声副本 = `diatonic_shift_semitones(pc, s + h)`（同样加上该 grain 的八度偏移）。
  - `noise` 不为 None 时也做颗粒，但不移调、不加和声，rng 用 `[seed, 99]`。
- `cloud_naive(src, sr, key, out_len, params, seed) -> ndarray (out_len, 2)`
  - 对整段信号做颗粒，rng 用 `np.random.default_rng([seed, 0])`。
  - 主 grain 移调 = `quantized_scale_shift(s)` + 可能的 ±12；和声副本 = `quantized_scale_shift(s + h)`（同样加八度偏移）。

## 7. `gss/measure.py` — 客观指标

- `pitch_class_profile(x, sr, n_fft=16384, hop=4096, fmin=60.0, fmax=4000.0, rel_threshold=0.05, a4=440.0) -> tuple[np.ndarray, float]`
  - 立体声先取均值。用 `gss.stft`。逐帧找峰（≥ 本帧 `[fmin, fmax]` 内最大值 × rel_threshold），对对数幅度做抛物线插值求精确频率，取最近整数 MIDI 音，`mag²` 累加到 `profile[n % 12]`。
  - 返回归一化后的 12 维 profile，以及所有峰偏离 12-TET 的 |cents| 中位数。
- `out_of_key_ratio(profile, key) -> float`：调外音级能量占比。
- `format_table(rows: list[tuple[str, float, float]]) -> str`：Markdown 表格（名称、调外能量 %、中位偏差 cents）。

## 8. `run_demo.py`

参数：`--input`（必填）、`--key A`、`--mode major`、`--out <proto>/out`、`--seed 7`、`--strength 1.0`、`--fmax 5000`、`--duration`（颗粒云时长，默认等于源长度）。

步骤与输出（float32 WAV，采样率同源文件，文件名带序号方便按顺序试听）：

1. 读入 → 多声道取均值 → `00_original_mono.wav`
2. HPSS → `01_harmonic.wav`、`01_noise.wav`
3. 吸附 harmonic，并把电平补偿回 harmonic 的 RMS（补偿量限制在 0 ~ +3 dB）→ `02_snapped_tonal.wav`；`02_snapped_full.wav` = snapped_tonal + noise
4. 分层 → `03_layer_{级数}_{音名}.wav`（如 `03_layer_1_A.wav` … `03_layer_7_G#.wav`）、`03_layer_residual.wav`
5. 颗粒云：
   - `04_cloud_inkey.wav` = `cloud_layered(layers, noise)`
   - `04_cloud_naive.wav` = `cloud_naive(mono)`
   - `05_cloud_inkey_harmony.wav`、`05_cloud_naive_harmony.wav`（`harmony_steps=(2, 4)`，即叠三度、五度的调内三和弦）
   - 响度：所有颗粒云文件归一到**同一个** RMS（-20 dBFS；若任一文件峰值会超过 0.99，就整体降到让它不超的电平），方便公平 A/B。
   - 00–03 组不做归一；若其中任何文件峰值 > 0.999，整组乘同一个系数避免削波。
6. 指标（只在音调成分上测，避免噪声干扰），行：
   - `original_harmonic`（01_harmonic）
   - `snapped_tonal`（02_snapped_tonal）
   - `cloud_inkey_tonal`（`cloud_layered(layers, noise=None)`，同 seed）
   - `cloud_naive_tonal`（`cloud_naive(01_harmonic)`，同 seed）
   - `cloud_inkey_harmony_tonal`、`cloud_naive_harmony_tonal`
   - 打印 Markdown 表格并写入 `out/metrics.md`，同时打印吸附统计和各步骤耗时。

## 9. 测试（pytest，全部用合成信号，sr = 44100，总耗时 < 60 s）

- `test_scale.py`
  - `parse_key('A').pcs == (9,11,1,2,4,6,8)`；`parse_key('Bb', 'minor')` 正常。
  - A major 下 `snap_midi`：`69→69`、`70→69`（平局→主和弦音 A）、`72→73`、`75→76`、`77→76`、`79→78`（平局且都不是主和弦音→低的）、`70.3→71`、`70.05→69`、`69.4→69`。
  - `snap_midi_array` 与 `snap_midi` 在 `np.linspace(40, 90, 2001)` 上逐点一致。
  - `diatonic_shift_semitones`（A major）：`(A,+2)=4`、`(B,+2)=3`、`(G#,+1)=1`、`(E,-1)=-2`、`(C#,+7)=12`。
  - `quantized_scale_shift`：`+2→4`、`-1→-1`、`-2→-3`。
- `test_stft.py`：两组参数的往返误差。
- `test_hpss.py`：`harmonic + noise == x`；纯正弦 > 90% 能量在 harmonic；脉冲串 > 90% 能量在 noise。
- `test_snap.py`（辅助函数：对中间 50% 做长零填充 FFT + 抛物线插值求主频）
  - 450 Hz 正弦（2 s）→ 440 Hz（±1 Hz），且 200–800 Hz 能量中 ≥ 90% 落在 440±10 Hz。
  - 466.16 Hz（A#4）→ 440 Hz（平局→主和弦音）。
  - 480 Hz → 493.88 Hz。
  - C 大三和弦（261.63, 329.63, 392.00）→ 峰在 277.18、329.63、369.99 Hz（各 ±1.5 Hz）。
  - `strength=0` → 输出与输入在中间部分的 SNR > 40 dB。
  - 频段内 labels 只含调内音级。
- `test_layers.py`：分层求和不变量；A3+C#4+E4 和弦分层后，每层 ≥ 90% 能量在自己的音级上（用 `pitch_class_profile`）。
- `test_granular.py`：相同 seed 输出完全一致；只含 A（A3+A4 正弦）的层在 `degree_jitter=3, octave_prob=0.2` 下颗粒化后调外能量 < 3%；对 A+C#+E 和弦做 `cloud_naive(degree_jitter=2)` 后调外能量 > 10%；输出形状 `(out_len, 2)` 且全部有限值。
- `test_measure.py`：调内和弦调外占比 < 2%；单个调外正弦（D#）调外占比 > 90%。

## 10. 第二轮：保留原音色的路线

**动机**：按音级分层会把一个音的泛音拆进不同层（A2 的第 3 次泛音在 E 层），各层独立移调后原音色被打散。本轮做三种**整段声音不按音级拆开**的颗粒云，保留原音色，同时仍在调内：

| 路线 | 颗粒的来源 | 移调规则 | 调内保证 |
|---|---|---|---|
| A. 整段 + 八度 | 吸附后的完整声音 | 只允许 0 / ±12 半音 | 严格（八度不改变音名） |
| B. NMF 音色层 + 八度 | 吸附后完整声音的 K 个音色层（Novum 式） | 只允许 0 / ±12 半音；每层颗粒参数不同 | 严格 |
| C. 按主音移调 | 吸附后的完整声音 | 按该 grain 的**主导音名**做调内级数移调 | 主导音在调内；泛音可以不在（真实乐器也是如此） |

### 10.1 `gss/nmf.py`（新文件）

`nmf_layers(x, sr, k=6, n_fft=4096, hop=1024, n_iter=200, seed=0) -> tuple[list[np.ndarray], np.ndarray, np.ndarray]`

- `X = stft(x)`；`V = |X|`（float64）`+ 1e-10`。
- KL 散度 NMF，Lee–Seung 乘法更新，`rng = np.random.default_rng(seed)`；`W = rng.random((F, k)) + 0.1`，`H = rng.random((k, T)) + 0.1`，先整体缩放使 `mean(W@H) == mean(V)`。
  - 每次迭代：`H *= (W.T @ (V / WH)) / W.sum(0)[:, None]`；`WH = W @ H`；`W *= ((V / WH) @ H.T) / H.sum(1)[None, :]`；再把 W 每列归一到和为 1、H 对应行乘回同一系数。
- 按 W 每列的**对数频率重心**（几何重心，忽略 50 Hz 以下，单位 Hz）升序排序分量。线性重心会被微弱的宽带尾巴拉高，导致有音高的主体排在后面。
- 软遮罩：`M_k = W_k H_k / (Σ_j W_j H_j + 1e-12)`，`layer_k = istft(X * M_k)`。遮罩之和为 1，所以**所有层相加 == x**。
- 返回 `(layers, W, H)`，三者顺序一致（已排序）。另提供 `spectral_centroids(W, sr, n_fft) -> np.ndarray`。

### 10.2 `gss/layers.py` 新增

- `chroma_per_frame(res: SnapResult) -> np.ndarray (n_frames, 12)`：每帧按 `labels` 把 `|band|²` 累加到对应音级（label = -1 的不计）。
- `grain_dominant_pc(chroma, hop, start, length) -> int`：把帧中心落在 `[start, start + length]`（单位：样本）内的帧的 chroma 相加（第 m 帧中心 = `m*hop`），取 argmax；没有帧落在区间内就用离区间中点最近的那一帧；总能量为 0 返回 -1。

### 10.3 `gss/granular.py` 新增

- `granulate(...)` 增加可选参数 `pos_semis_fn: Callable[[np.random.Generator, float, int], list[int]] | None = None`（参数：rng、grain 源起点（样本，夹紧前的 `base`）、grain 长度 L）。
  - 提供 `pos_semis_fn` 时，每个 grain 的随机数抽取顺序为：长度抖动 → 位置抖动 → `pos_semis_fn` → 声像。
  - **不提供时，现有代码路径和随机数顺序必须完全不变**（已有 `cloud_layered` / `cloud_naive` 输出要逐位一致）。
- `cloud_whole_octave(src, sr, out_len, params, seed) -> (out_len, 2)`：rng = `[seed, 1]`；每个 grain 的移调只有 `[_octave(rng, params.octave_prob)]`，忽略 `degree_jitter` 和 `harmony_steps`。
- `cloud_timbre_layers(layers: list[ndarray], sr, out_len, params_list: list[GrainParams], seed) -> (out_len, 2)`：第 k 层用 `params_list[k]`、rng = `[seed, 200 + k]`，移调规则同 `cloud_whole_octave`。
- `timbre_layer_params(k: int, base: GrainParams = GrainParams()) -> list[GrainParams]`：第 i 层（按重心从低到高）`grain_ms = 200 * 0.3 ** (i / (k - 1))`（k = 1 时为 200），`density = 1.5 / (grain_ms / 1000)`，其余字段沿用 `base`。低音色层颗粒长而稀，高音色层短而密。
- `cloud_pitch_aware(src, chroma, hop, sr, key, out_len, params, seed) -> (out_len, 2)`：rng = `[seed, 2]`；用 `pos_semis_fn`：
  - `d = grain_dominant_pc(chroma, hop, start, L)`；`d == -1` 或 `d` 不在调内时只做八度移调。
  - 抽完 `s` 和八度后，按这个移调实际读取的源区间（夹紧后的起点、长度 `ln*ratio`）重新查主导音名；若与 `d` 不同就换成新的 `d` 再算，最多 4 次（查表不消耗随机数）。
  - 否则 `s` 在 `[-dj, dj]` 随机，`oct = _octave(...)`；主 grain = `diatonic_shift_semitones(d, s) + oct`；和声副本 = `diatonic_shift_semitones(d, s + h) + oct`。
  - `src` 必须与 `chroma` 来自同一时间轴（同长度的吸附后信号）。

### 10.4 `gss/measure.py` 新增

- 把 `pitch_class_profile` 里的找峰逻辑抽成内部函数（返回每个峰的帧号、MIDI 音高、能量），`pitch_class_profile` 的结果不能变。
- `dominant_out_of_key_ratio(x, sr, key, n_fft=16384, hop=4096, fmin=60.0, fmax=4000.0, rel_threshold=0.05) -> float`：每帧把峰能量按音级累加，取该帧主导音级；按该帧峰总能量加权，返回主导音级在调外的帧的能量占比。没有峰返回 0.0。
- `format_table` 改为接收 `(name, partial_ratio, dominant_ratio, median_cents)` 四元组，表头：`name | 分音调外 % | 主导音调外 % | 中位偏差 cents`。

### 10.5 `run_demo.py` 新增

在现有输出之后：
- `snapped_full = tonal + noise`（与 `02_snapped_full` 相同）。
- `nmf_layers(snapped_full, sr, k=6)` → `06_nmf_{i}_{重心取整}Hz.wav`（i = 1..6，按重心升序）。
- 颗粒云（与 04/05 一起参与"同一 RMS"归一）：
  - `07_cloud_whole_octave` = `cloud_whole_octave(snapped_full, ..., GrainParams())`
  - `07_cloud_nmf` = `cloud_timbre_layers(nmf 层, ..., timbre_layer_params(6))`
  - `08_cloud_pitchaware` = `cloud_pitch_aware(snapped_full, chroma_per_frame(res), res.hop, ..., GrainParams())`
  - `08_cloud_pitchaware_harmony`：同上，`harmony_steps=(2, 4)`
- 指标表增加"主导音调外 %"列；新增行（只用音调成分，与已有行一致）：
  - `cloud_whole_octave_tonal` = `cloud_whole_octave(tonal)`
  - `cloud_nmf_tonal` = `cloud_timbre_layers(nmf_layers(tonal, k=6))`
  - `cloud_pitchaware_tonal`、`cloud_pitchaware_harmony_tonal` = `cloud_pitch_aware(tonal, ...)`

### 10.6 新增测试

- `tests/test_nmf.py`
  - 相同 seed 结果一致；层数 = k；`spectral_centroids` 升序。
  - 所有层相加 == 输入（最大误差 < 峰值的 1e-5）。
  - 分离：前 2 s 是 220 Hz 的谐波音（1–6 次泛音），后 2 s 是 2–4 kHz 的带通噪声，k = 2 → 第 0 层（低重心）与谐波音源的相对误差能量 < 0.2，第 1 层与噪声源 < 0.2。
- `tests/test_layers.py`：`chroma_per_frame` 对 C#4 正弦的主导音级是 C#；`grain_dominant_pc` 在"前半段 A、后半段 E"的信号上，起点在前半段返回 A、在后半段返回 E。
- `tests/test_granular.py`
  - 不传 `pos_semis_fn` 时 `cloud_layered`、`cloud_naive` 与改动前逐位一致（在修改前先用固定输入算出结果的哈希/校验和写进测试）。
  - `cloud_whole_octave` 作用于 A3+C#4+E4 和弦：分音调外 < 3%。
  - `cloud_pitch_aware` 作用于逐个音的调内旋律（A3、C#4、E4、B3、D4、F#4、G#3 各 0.6 s，每个音含 1–4 次泛音）：主导音调外 < 5%；同样旋律做 `cloud_naive`：主导音调外 > 15%。
  - `cloud_timbre_layers` 输出形状、有限值、同 seed 一致；`timbre_layer_params(6)` 的 grain_ms 单调递减、首项 200、末项 60。
- `tests/test_measure.py`：`dominant_out_of_key_ratio` 对调内和弦为 0，对 D# 正弦为 1；"强 A + 弱 D#（-20 dB）"时主导音调外 < 5%，而分音调外 > 0；`pitch_class_profile` 结果与重构前一致。

## 11. 第三轮：时频块颗粒（spectral tile granular）

**动机**：前两轮的颗粒都是在时域里切一段（一颗里所有频率来自同一时刻）。本轮把颗粒搬到频谱图上：**纵向按时间、横向按频率**切成时频块，每块像一颗 grain 一样从别的时刻取来、可选地在频率上移到别的调内音，再拼回去。另加**阈值门**，决定哪些部分参与打散。

**调性**：只在时间上挪动不会改变任何频率；频率移动只允许"从调内音到调内音"（半音频带模式）或升降八度（宽频带模式），所以对吸附后的素材结果仍在调内。

### 11.1 `gss/tiles.py`（新文件）

```python
@dataclass(frozen=True)
class TileParams:
    n_fft: int = 8192
    hop: int = 1024
    fmin: float = 40.0              # 低于此频率的 bin 不参与打散，原样保留
    band_semitones: int = 1         # 频带宽度：1 = 每个半音一带；12 = 每八度一带
    tile_ms: float = 250.0          # 每块在时间上的长度
    tile_jitter: float = 0.3        # 块长度相对抖动 ±
    overlap: float = 2.0            # 同一频带内相邻块的重叠倍数（同步调度，保证不断档）
    time_spread_s: float = 0.3      # 源时间相对扫描位置的随机偏移 ±；负数表示"整段随机"
    scan_start: float = 0.0
    scan_end: float = 1.0
    degree_jitter: int = 0          # 频率移动：随机调内级数 ∈ [-dj, dj]（仅 band_semitones == 1 时生效）
    octave_prob: float = 0.0        # 额外 ±12 半音的概率（任何频带宽度都可用）
    gate: str = 'all'               # 'all' | 'strong' | 'weak'
    threshold_db: float = -30.0     # 相对本帧最大幅度
    knee_db: float = 6.0
    phase: str = 'locked'           # 'locked' | 'random'
    stereo: bool = True
```

**1. 分析**：`X = stft(x, n_fft, hop)`，`M = |X|`，`φ = angle(X)`；瞬时频率 `IF[k, m]`（Hz）用相邻帧相位差算（与 `snap.py` 相同公式，m = 0 用 bin 中心频率）。

**2. 频带**：`band_layout(n_fft, sr, key, fmin, band_semitones) -> (centers_hz, notes, weights)`
- 中心放在 12 平均律音上：MIDI 音 n 满足 `(n - key.root_pc) % band_semitones == 0`（宽频带时对齐到主音），范围覆盖 `[fmin, sr/2]`。
- 权重 `weights` 形状 `(n_bands, n_bins)`：相邻两个中心之间按对数频率做升余弦交叉（`x = log(f/c_i)/log(c_{i+1}/c_i)`，左带 `cos²(πx/2)`、右带 `sin²(πx/2)`）；低于第一个中心（但 ≥ fmin）全给第一带，高于最后一个中心全给最后一带；`f < fmin` 的 bin 权重全为 0。
- 不变量：`f >= fmin` 的每个 bin，各带权重之和 = 1。

**3. 阈值门**：`gate_mask(M, threshold_db, knee_db) -> g`（0..1）
- `rel = 20*log10(M / 帧最大值)`；`g = clip((rel - (threshold_db - knee_db/2)) / knee_db, 0, 1)`。
- `'all'`：打散源 = `M`，原位保留 = 0；`'strong'`：打散源 = `M*g`，原位保留 = `X*(1-g)`；`'weak'`：打散源 = `M*(1-g)`，原位保留 = `X*g`。
- `f < fmin` 的 bin 总是原位保留（`X`），不参与打散。

**4. 调度与拼贴**（每个频带独立，rng 来自 seed 和频带序号）：
- 块长 `L` 帧 = `tile_ms*(1±tile_jitter)` 换算成帧，至少 2 帧；同一频带内块的起点按同步调度：间隔 = `L / overlap` 帧，每个间隔再加 ±20% 抖动，从输出第 0 帧铺到最后一帧（保证覆盖）。
- 源起始帧 = 扫描位置（输出帧在全长中的比例映射到 `scan_start..scan_end`）+ `U(-spread, spread)` 换算成帧；`time_spread_s < 0` 时源起始帧在 `[0, 总帧数 - L]` 内均匀随机。夹紧到合法范围。
- 时间包络：对称 Hann（长度 L，两端不为 0，用 `np.hanning(L + 2)[1:-1]`）。
- **频率移动**：`band_semitones == 1` 且该带中心音在调内时，`s ∈ [-dj, dj]` 随机，目标音 = `diatonic_shift_semitones` 得到的调内音；另外以 `octave_prob` 加减 12 半音；比例 `r = 2**(半音数/12)`。中心音不在调内或宽频带时只允许八度移动。
- 块写入输出：目标 bin `k`（落在 `[lo*r, hi*r]` 内，lo/hi 是该带权重非零的 bin 范围）对应源分数 bin `k/r`，幅度沿频率线性插值，乘该带权重（在 `k/r` 处插值）和时间包络 e；`IF` 同样插值后乘 `r`。
- 累加（每个输出 bin、帧）：`num += e*w*M_src²`，`den += e*w`；同时记录"贡献 `e*w*M_src²` 最大的那块"的 `IF*r` 和源相位 `φ_src`。
- 输出幅度 `Y = sqrt(num / den)`（`den` 很小处为 0）。

**5. 相位重建**：
- `'locked'`：在 `ψ = φ + πk` 域里做（去掉帧起点带来的 `(-1)^k` 项，频率移动后源 bin 与目标 bin 奇偶不同也正确）。逐帧 `ψ_out[k] = ψ_out_prev[k] + 2π * IF_best[k] * hop / sr`（峰值 bin），峰值 = Y 的局部最大值；其余 bin 按峰值区域做 identity phase locking：`ψ_out[k] = ψ_out[peak] + (ψ_src[k] - ψ_src[peak])`，**但只锁定与峰值来自同一块的 bin**（记录每个 bin 的胜出块编号）；胜出块不同的 bin 按自己的瞬时频率独立推进。区域边界同 `snap._region_bounds`。最后 `φ = ψ - πk`。
- `'random'`：每帧每 bin 相位均匀随机（Paulstretch 式）。随机相位的帧在重叠相加时不相干叠加，Hann 窗下只保留 `hop/n_fft` 的功率，所以幅度乘 `sqrt(n_fft/hop)` 补偿。
- `Y_tiled = Y * exp(jφ_out)`；`Y_total = Y_tiled + 原位保留部分`；`istft` 回时域。

**6. 输出**：`tile_cloud(x, sr, key, params, seed) -> ndarray (len(x), 2)`。`stereo=True` 时左右声道用不同 rng（`[seed, 0]` 与 `[seed, 1]`）各跑一次，得到去相关的立体声；否则两声道相同。

### 11.2 `run_demo.py` 新增

源 = `snapped_full`（吸附后完整声音）。渲染以下文件（与 04–08 一起参与"同一 RMS"归一）：

| 文件 | 参数（未列出的用默认值） | 要听什么 |
|---|---|---|
| `09_tiles_spread_50ms` | `time_spread_s=0.05` | 接近原声，轻微闪烁 |
| `09_tiles_spread_300ms` | 默认（0.3） | 起音变软、旋律变糊 |
| `09_tiles_spread_full` | `time_spread_s=-1` | 只剩素材的平均音色，像铺底 |
| `10_tiles_octave_bands` | `band_semitones=12` | 宽频带：泛音更多地一起走，对比 09_300ms |
| `11_tiles_gate_strong` | `gate='strong'` | 只有强分音被打散，背景原位 |
| `11_tiles_gate_weak` | `gate='weak'` | 主体原位，底噪被搅散 |
| `12_tiles_inkey_moves` | `degree_jitter=2, octave_prob=0.15` | 时间打散 + 频率落到调内音：调内谐波马赛克 |
| `12_tiles_random_phase` | `phase='random'` | 与 09_300ms 对比相位重建方式 |

指标表新增（源换成 `tonal`，只测音调成分）：`tiles_spread300_tonal`、`tiles_inkey_moves_tonal`。

### 11.3 测试 `tests/test_tiles.py`

- `band_layout`：`f >= fmin` 的 bin 权重和 = 1（误差 < 1e-9），`f < fmin` 全为 0；`band_semitones=12` 时中心都是主音（A）的八度。
- `gate_mask`：远高于阈值 → 1，远低于 → 0，在 knee 内单调。
- 透明性：`time_spread_s=0`、`tile_jitter=0`、无频率移动、`gate='all'`、`stereo=False`，输入 440 Hz + 1000 Hz 正弦（3 s）→ 输出中间部分的主频仍是 440/1000 Hz（±1 Hz），RMS 与输入相差 < 1 dB。
- 时间打散：在 1.0 s 处的 50 ms 音头（1 kHz）、`time_spread_s=0.3` → 输出能量落在 [0.4, 1.6] s 之外的 < 5%（±0.3 s 偏移 + 半块长 + 半个 FFT 窗），且 0.95 s 之前的能量 > 10%（被提前了）。
- 调性：A3+C#4+E4 和弦（3 s），`degree_jitter=2, octave_prob=0.2, time_spread_s=0.5` → `pitch_class_profile` 分音调外 < 3%；`band_semitones=12, octave_prob=0.3` 同样 < 3%。
- 阈值门：响的 440 Hz 正弦 + 很轻的白噪声，`gate='weak'`、`time_spread_s=0.5` → 输出里 440 Hz 的电平与输入相差 < 1 dB（强分音原位保留）。
- 相同 seed 输出完全一致；`stereo=True` 时左右声道不同；`phase='random'` 能跑通且输出有限。
- 性能：`tile_cloud` 处理 10 s 单声道（44.1 kHz，默认参数）< 15 s。

## 12. 第四轮：联动立体声处理

**动机**：原素材左右声道几乎不相关（相关系数 0.09，侧声道占 46% 能量，26% 的 100 ms 片段左右负相关）。开头取 `(L+R)/2` 会抵消掉大量只在一侧出现或左右反相的内容，之后的处理都只作用在剩下的一半上。

**原则（与立体声联动压缩器相同）**：**判断只做一次、两个声道共用；数据按声道分别处理。**
- 判断：吸附到哪个音、峰值区域、标签、HPSS 遮罩、NMF 分解、阈值门、颗粒 / 时频块的调度与位置、频率移动——都基于**合并能量** `C = sqrt(|X_L|² + |X_R|²)`（或合并后的信号特征）只算一次。
- 执行：同样的操作分别作用于左、右声道的数据，保留原来的左右电平差和相位差。
- **单声道输入、以及所有现有的单声道 API，结果必须与改动前逐位一致**（已有测试与哈希回归必须继续通过）。立体声支持通过"输入是 `(n, 2)` 数组"或新增的 `*_stereo` 函数进入，不改变单声道代码路径。

### 12.1 HPSS：`hpss_stereo(x, sr, ...) -> (harmonic (n,2), noise (n,2))`
- 用合并幅度 `C` 计算 H/P 中值滤波和遮罩 `Mh`，同一遮罩作用于两个声道；每个声道 `noise = x - harmonic`，保证逐声道严格还原。

### 12.2 吸附：`snap_to_key_stereo(x (n,2), sr, key, cfg) -> SnapResultStereo`
- 峰值、区域边界、标签、跟踪都基于合并幅度 `C`。
- 每个峰的瞬时频率：取该峰所在 bin 上**本帧幅度更大的那个声道**，用该声道在相邻两帧的相位差计算（同一声道的两帧，避免混用）。
- 每个峰算出的 `Δ`、`θ` 对两个声道**完全相同**：`Y_c[a+Δ : b+Δ+1] += X_c[a : b+1] * exp(1j(θ + πΔ))`。这样左右之间的相位差和电平差原样保留。
- `SnapResultStereo`：`band`、`out_of_band` 形状 `(2, n_bins, n_frames)`（complex64），`labels` 共用 `(n_bins, n_frames)`；`stats` 同单声道。
- `snapped_signal_stereo(res) -> (n, 2)`。
- 实现上建议把现有单声道算法抽成"判断用的幅度/相位 + 若干声道的数据"的核心函数，单声道 API 用一个声道调用它，**输出必须与改动前逐位一致**。

### 12.3 分层与 chroma
- `render_layers_stereo(res_stereo, key) -> dict[str, (n,2)]`：共用标签，逐声道 istft。所有层 + residual 之和 ≈ `snapped_signal_stereo`（逐声道）。
- `chroma_per_frame` 支持 `SnapResultStereo`：按标签累加两个声道的功率之和。

### 12.4 NMF：`nmf_layers_stereo(x (n,2), sr, k, ...) -> (layers: list[(n,2)], W, H)`
- 在合并幅度 `C` 上做 NMF（算法、排序与单声道相同），得到的软遮罩分别作用于两个声道。逐声道：所有层之和 == 输入。

### 12.5 颗粒（时域）：立体声源
- `granulate` 的 `src` 可以是 `(n, 2)`：每颗 grain 在**同一位置、同一速率**读取左右两个声道，保留源的立体声像。随机数抽取顺序与单声道完全相同。
- 声像：立体声源时 `pan_spread` 作为"平衡"使用，增益 `gl = √2·cos((p+1)π/4)`、`gr = √2·sin((p+1)π/4)`（p = 0 时两边都是 1）。单声道源保持原有声像律不变。
- `cloud_layered / cloud_naive / cloud_whole_octave / cloud_timbre_layers / cloud_pitch_aware` 都接受立体声源（以及立体声层）。

### 12.6 时频块：`TileParams.stereo_mode: str = 'linked'`
- 输入为 `(n, 2)` 时：
  - `'linked'`（新默认）：分析、阈值门（用合并幅度 `C` 计算 `g`）、频带调度、源位置、频率移动都**只算一次、左右共用**（每个频带一个 rng 流，例如 `[seed, 0, band]`）。每个声道用自己的幅度累加 `num_c`；`den` 共用；"胜出块"按两声道合计贡献选出并共用块编号；每个声道记录该块对应的自己的源相位与瞬时频率。**相位只重建一次**：用合并幅度找峰，以胜出块里更响的那个声道为参考推进相位，得到一张共用的相位偏移场 `Φ`，每个声道的输出相位 = `Φ + 该声道的源相位`（同块锁定规则同 §11.1.5，按共用块编号判断；合并幅度为 0 的 bin 取 `Φ = 0`）。这样输出的左右相位差始终等于胜出块在源里的左右相位差，不会因为两个声道各自积分而漂移。`phase='random'` 时两个声道共用同一个随机 `Φ`。这样 spread = 0 时逐声道还原，左右反相的内容保持反相，只在左边的内容仍只在左边。
  - `'mono_wide'`：旧行为（取均值后用两个不同 seed 各渲染一个声道），输出必须与改动前逐位一致。
- 单声道输入行为不变（`stereo` 参数含义不变）。

### 12.7 指标
- `pitch_class_profile`、`dominant_out_of_key_ratio` 对立体声输入改为**逐声道 STFT 后合并功率**再找峰，不再先取均值（避免反相内容抵消）。单声道输入结果不变（已有的重构前数值回归测试必须通过）。
- 新增 `stereo_stats(x (n,2)) -> dict`：`lr_corr`（整段左右相关）、`side_share`（侧声道能量占比）、`neg_window_share`（100 ms 窗内左右负相关的比例）。

### 12.8 `run_demo.py`
- 默认按立体声处理：读入后**不再取均值**；单声道文件按单声道处理。新增 `--mono` 开关：恢复旧行为（先取均值，全程单声道），用于对比。
- 所有分析/吸附/分层/NMF/颗粒/时频块都走立体声 API；输出文件保持原文件名，均为立体声。`00_original_mono` 在立体声模式下改名 `00_original`。
- 指标表增加一节"立体声保留"：对 `00_original`、`02_snapped_full`、`04_cloud_inkey`、`07_cloud_whole_octave`、`08_cloud_pitchaware`、`09_tiles_spread_300ms`、`12_tiles_inkey_moves` 输出 `lr_corr` 与 `side_share`。
- 运行时间：29 s 立体声样本整体 < 3 分钟。

### 12.9 测试 `tests/test_stereo.py`
- 单声道回归：现有全部测试通过；新增"单声道 API 与内部核心函数单声道调用结果逐位一致"的测试（吸附、HPSS）。
- HPSS：逐声道 `harmonic + noise == x`；两声道用同一遮罩（L 为纯正弦、R 为同一正弦乘 0.5 → 输出 R ≈ 0.5·L）。
- 吸附：
  - L = 450 Hz 正弦、R = 同一正弦 → 两声道都到 440 Hz，且 L、R 输出几乎相同（差的能量 < -60 dB）。
  - L = s、R = -s（反相）→ 两声道都到 440 Hz，且输出仍反相（相关 < -0.99）。旧的"先取均值"做法会得到静音。
  - L = 450 Hz、R = 480 Hz（左右不同音）→ L 到 440、R 到 493.88（各 ±1 Hz），且 R 中 440 Hz 附近能量 < L 中的 1%（不串声）。
  - L 与 R 为同频正弦但 R 相位超前 90° → 输出左右相位差仍约 90°（±10°）。
- 分层 / NMF：逐声道求和不变量。
- 颗粒：立体声源 L = R → 输出 L = R（`pan_spread=0`）；源 L = s、R = -s → 输出相关 < -0.99；单声道哈希回归不变。
- 时频块 `'linked'`：
  - spread = 0、无移动：逐声道 SNR > 60 dB。
  - 只有左声道有内容 → 输出右声道能量比左声道低 > 40 dB。
  - 反相输入、`time_spread_s=0.3` → 输出左右相关 < -0.95。
  - `'mono_wide'` 对立体声输入与改动前逐位一致（改动前先算好哈希写进测试）。
- 指标：反相正弦对 `pitch_class_profile` 能检出该音（旧做法为空）；`stereo_stats` 对 L = R 给出 `lr_corr ≈ 1`、`side_share ≈ 0`，对 L = -R 给出 `lr_corr ≈ -1`、`side_share ≈ 1`。

## 13. 阶段 1-①：颗粒形状旋钮

**依据**：`docs/PRODUCT_SPEC.md` 第 6 节。一个参数 `s ∈ [0, 1]`（0 = 竖，1 = 横）同时决定每颗颗粒的时长和频率宽度，此消彼长。本轮只验证"形状"本身：不做调内移调、不做层偏移曲线（那是 ②、③ 项）。

### 13.1 `gss/shape.py`（新文件）

- `shape_dims(s) -> (dur_ms, bw_semitones)`：`s` 夹到 [0, 1]；`dur_ms = 30 * (800/30) ** s`；`bw_semitones = 120 * (1/120) ** s`。即 s=0 → 30 ms / 120 半音（覆盖全部频率）；s=0.5 → 约 155 ms / 约 11 半音（约一个八度）；s=1 → 800 ms / 1 半音。
- `@dataclass(frozen=True) class ShapeProgram`：`start_s=4.0`（起始位置，秒）、`speed=1.0`、`spray_s=0.15`（位置抖动 ±）、`overlap=2.0`（每个时刻约有几颗颗粒重叠）、`grain_jitter=0.2`、`onset_preroll=False`（为 True 时引擎 T 的颗粒出现时刻从 `-dur·(1+grain_jitter)` 开始生成，起点在 0 之前的颗粒只写入尾部，使输出从第 0 个样本起就处于稳态密度；默认关，输出逐位不变；MIDI 渲染总是打开）。
- **子频带拆分** `iter_subbands(x (n,2), sr, bw_semitones, fmin=40.0, n_fft=8192, hop=1024)`：逐个产出 `(center_hz, band_signal (n,2))`（生成器，一次只在内存里放一个频带）。
  - `bw_semitones >= 120`：只产出一个"频带" = 输入本身（逐位相同）。
  - 否则：中心频率从 `fmin` 起每隔 `bw_semitones` 个半音一个，直到 `sr/2`；相邻中心之间在对数频率上做升余弦交叉（同 `tiles.band_layout` 的做法，权重和 = 1）；`f < fmin` 的 bin 归第一个频带。所有频带相加 == 输入（逐声道，联动：同一权重作用于左右）。
  - 能量低于全体 1e-6 的频带直接跳过（不产出）。
- **引擎 T（时域颗粒）** `shape_cloud_time(layer (n,2), sr, s, prog, seed, out_len) -> (out_len, 2)`：
  - `dur, bw = shape_dims(s)`；对每个子频带用现有 `granular.granulate`（立体声源）：`grain_ms=dur`、`grain_jitter=prog.grain_jitter`、`density = prog.overlap / (dur/1000)`、`scan_start/scan_end` 由 `start_s` 和 `speed` 换算（按源长度归一化）、`pos_jitter_s=prog.spray_s`、`pan_spread=0`；不移调（`semis_fn = lambda r: [0]`）；每个频带 rng = `[seed, 0, band_index]`（频带之间独立随机）。
- **引擎 S（频谱块）** `shape_cloud_spectral(layer (n,2), sr, key, s, prog, seed, out_len)`：调用 `tiles.tile_cloud`，`TileParams(band_semitones=max(1, round(bw)), tile_ms=dur, time_spread_s=prog.spray_s, scan_start/scan_end 同上, overlap=prog.overlap, tile_jitter=prog.grain_jitter, stereo_mode='linked')`；`dur >= 300 ms` 用 `n_fft=8192, hop=1024`，否则 `n_fft=4096, hop=512`。
- **混合** `shape_cloud(layer, sr, key, s, prog, seed, out_len)`：
  - `s <= 0.4` 只用 T；`s >= 0.6` 只用 S；之间两者都渲染，各自先把 RMS 匹配到同一目标（输入层的 RMS），再按 `w = (s - 0.4) / 0.2` 做等功率交叉（`cos/sin(w·π/2)`）。
  - 引擎切换处听感要连续：`s = 0.4` 与 `s = 0.6` 两侧各自也做同样的 RMS 匹配。
- `shape_render(layers: list[(n,2)], sr, key, s, prog, seed, out_len)`：对每个层调用 `shape_cloud`（层 i 的 seed = `[seed, i]` 派生），求和。Modern = NMF 音色层列表；Classic = `[整段信号]`。
- `shape_sweep(layers, sr, key, s_points, prog, seed, out_len)`：对 `s_points`（如 0, 0.125, …, 1 共 9 个）各渲染一份全长输出，再沿时间做分段等功率交叉，使时刻 t 的等效 `s = t / out_len`，模拟"慢慢拧动旋钮"。

### 13.2 `run_shape_demo.py`（新脚本，放在 `proto/` 下）

- 参数：`--input`（默认 `out_stereo/02_snapped_full.wav`）、`--key A --mode major`、`--out`（默认 `out_stereo/shape_demo`）、`--seed 7`。
- Modern 层：`nmf_layers_stereo(x, sr, k=6)`；Classic 层：`[x]`。
- 固定点：`ShapeProgram(start_s=4.0, speed=1.0, spray_s=0.15)`，输出 20 秒；`s ∈ {0, 0.25, 0.5, 0.75, 1}` → `modern_s000.wav … modern_s100.wav`、`classic_s000.wav … classic_s100.wav`。
- 扫描：`ShapeProgram(start_s=2.0, speed=0.8, spray_s=0.15)`，输出 30 秒，`s` 从 0 到 1 → `modern_sweep_0to1.wav`、`classic_sweep_0to1.wav`。
- 参照：`S0_source_4-24s.wav`（原素材 4–24 秒）。
- 所有文件统一到同一 RMS（-20 dBFS，峰值超限则整体降低）。
- 打印每个文件的 `stereo_stats`、与原素材的时间结构相关（10 ms 包络）、"颗粒感"（10 ms RMS 包络的标准差/均值）、各步耗时；写入 `shape_demo/metrics.md`。
- 运行时间目标：整个脚本 < 6 分钟（29 秒立体声素材）。

### 13.3 测试 `tests/test_shape.py`

- `shape_dims`：两端精确值；`s=0.5` 时 150–160 ms、10–12 半音；单调。
- 子频带：`bw=120` 时只有一个频带且与输入逐位相同；`bw=12` 时所有频带之和 == 输入（误差 < 峰值 1e-6），左右用同一权重。
- 引擎 T、`s=0`、`spray=0`：440 Hz 正弦输入，输出主频仍为 440 Hz（±1 Hz）。
- **颗粒感随形状下降**：持续的和弦输入（A3+C#4+E4，3 秒），`s=0` 的包络起伏（std/mean）> `s=1` 的。
- **频率独立性随形状上升**：输入 = 220 Hz 音（0.5–1.5 秒）+ 1760 Hz 音（1.0–2.0 秒），`spray=0.4`；分别提取两音在输出里的能量包络，二者相关性：`s=0` 时明显高于 `s=1`（至少高 0.2）。即竖着切时两个频率同进同退，横着切时各走各的。
- 交叉连续：`s = 0.4, 0.5, 0.6` 的输出都有限，三者 RMS 相差 < 1.5 dB。
- `shape_sweep`：输出长度正确、有限。
- 相同 seed 输出一致。
- 联动立体声：只有左声道有内容时，`s ∈ {0, 0.5, 1}` 输出右声道比左声道低 > 40 dB。

## 14. 阶段 1-②：每层独立播放头 + 曲线

**依据**：`docs/PRODUCT_SPEC.md` 第 5 节。在第 13 节"颗粒形状"的基础上，让每一层（Modern 的音色层 / Classic 的每个频率位置）有自己的播放头。本轮只做 5 条曲线中的 **位置偏移、速度倍率、定格、随机量、音量**；"来源 A↔B"留到第 ④ 项。

### 14.1 `gss/curves.py`（新文件）

- `@dataclass(frozen=True) class Curve`：`tilt: float = 0.0`（-1..1）、`bend: float = 0.0`（-1..1）、`points: tuple[tuple[float, float], ...] = ()`（可选断点 (x, y)，x、y 都在 0..1 / -1..1）。
- `curve_value(c, x) -> float | ndarray`（x ∈ [0, 1]，0 = 最低频 / 最暗层，1 = 最高频 / 最亮层；向量化）：
  - 有断点时：按 x 排序后线性插值（两端外推取端点值），忽略 tilt/bend。
  - 否则：`u = x ** (2 ** (-2 * bend))`（bend>0 中间凸起、<0 凹下，bend=0 为直线），`y = tilt * (2u - 1)`，结果在 [-1, 1]。
- 参数映射（全部向量化）：
  - `offset_seconds(y, range_s=2.0) = y * range_s`
  - `speed_multiplier(y) = 2 ** (2 * y)`（0.25×–4×）
  - `is_frozen(y) = y > 0`（定格曲线：值为正的区域定格）
  - `spray_multiplier(y) = 2 ** (2 * y)`
  - `gain_db(y) = 12 * y`
- `@dataclass(frozen=True) class PlayheadCurves`：`offset: Curve`、`speed: Curve`、`freeze: Curve`、`spray: Curve`、`volume: Curve`，默认全是平的（tilt=0、无断点 → 不改变任何东西）；`offset_range_s: float = 2.0`。
- `layer_program(prog: ShapeProgram, curves, x) -> tuple[ShapeProgram, float]`：返回该位置的有效播放程序和线性增益：
  - `start_s = prog.start_s - offset`（**偏移为正 = 该层 / 频带更晚发声**，即播放头在素材里更靠前；审查后从 `+` 改为 `-`，与"高频比低频晚"的说法一致）；`speed = 0 if frozen else prog.speed * speed_mult`；`spray_s = prog.spray_s * spray_mult`；`gain = 10 ** (gain_db / 20)`。
  - 曲线全平时返回的 `ShapeProgram` 必须与输入完全相同、增益为 1.0。

### 14.2 引擎改动

- **频率坐标**：Classic 下，一个频带的 x = `log(center / 40) / log(16000 / 40)`，夹到 [0, 1]。
- **引擎 T（`shape.py`）**：`shape_cloud_time` 增加可选参数 `curves: PlayheadCurves | None = None`。不为 None 时，每个子频带按其中心频率的 x 取 `layer_program`，用各自的扫描范围、抖动和增益做颗粒。`curves=None` 或全平曲线时输出必须与改动前**逐位一致**。
- **引擎 S（`tiles.py`）**：`tile_cloud` 增加可选参数 `band_program: Callable[[float], tuple[float, float, float, float]] | None = None`（输入频带中心频率 Hz，返回 `(起始偏移秒, 速度倍率, 抖动倍率, 线性增益)`；速度倍率 0 表示定格）。不为 None 时，每个频带的取材位置 = 该频带自己的扫描（起点 + 偏移，按速度倍率前进）+ 自己的抖动；该频带写入的幅度乘增益。`band_program=None` 时所有现有输出**逐位不变**（单声道回归哈希测试必须继续通过）。
  - 扫描起止由 `TileParams.scan_start/scan_end` 给出的主播放头换算成"起点秒 + 速度"，再叠加每个频带的偏移和倍率；越过素材首尾时夹住（定格在端点）。
- **`shape.py`**：`shape_cloud_spectral`、`shape_cloud`、`shape_render`、`shape_sweep` 增加可选参数 `curves`，Classic 下把曲线换算成 `band_program` 传给 `tile_cloud`，并传给引擎 T。颗粒形状越"竖"，频带越宽，每颗颗粒只用其覆盖范围中心的播放头——曲线效果自然变弱，**不需要额外处理**。
- **Modern**：`shape_render` 增加可选参数 `layer_curves: PlayheadCurves | None = None`：第 i 层（共 N 层）的 x = `i / (N - 1)`（N=1 时 x=0），用 `layer_program` 得到该层自己的程序和增益，再调用 `shape_cloud`（层内不再按频率细分曲线）。
- RMS 匹配：每层 / 每频带仍按它**实际读取的源区间**匹配电平（定格时就是定格点附近 ± 抖动），再乘曲线增益。

### 14.3 `run_curves_demo.py`（新脚本，放在 `proto/` 下）

- 输入 `out_stereo/02_snapped_full.wav`，A 大调，输出到 `out_stereo/curves_demo/`，每个文件 20 秒，主播放头 `ShapeProgram(start_s=4.0, speed=1.0, spray_s=0.15)`。
- Modern（6 个 NMF 音色层，用 `layer_curves`）与 Classic（整段，用 `curves`）各渲染下面 5 个场景，形状 `s = 0.8`：

| 场景 | 曲线设置 | 预期听感 |
|---|---|---|
| `P0_flat` | 全平 | 对照：和第 13 节 s=0.8 一样 |
| `P1_offset_tilt` | 位置偏移 tilt=+0.75（高频 / 亮层晚 1.5 秒，低频 / 暗层早 1.5 秒） | 高低错位、频谱色散 |
| `P2_freeze_low` | 定格 tilt=-1（低半边定格）、bend=0 | 低频 / 暗层定格成持续铺底，上面照常走 |
| `P3_speed_tilt` | 速度倍率 tilt=+0.5（低 0.5×，高 2×） | 越往后高低拆得越开 |
| `P4_spray_tilt` | 随机量 tilt=+1（低 0.25×，高 4×） | 低频稳定、高频很乱 |

- 形状交互：Classic + `P1_offset_tilt`，形状 `s ∈ {0.0, 0.4, 1.0}` → `classic_P1_shape000/040/100.wav`，用来听"越竖曲线越弱"。
- 参照：`S0_source_4-24s.wav`。所有文件统一到同一 RMS。打印 `stereo_stats`、耗时，写 `curves_demo/metrics.md`。另外对 P1 输出给出"低频（<300 Hz）与高频（>2 kHz）包络的最佳对齐时差"（互相关峰值位置），用来客观确认错位量。
- 运行时间目标 < 6 分钟。

### 14.4 测试 `tests/test_curves.py`

- `curve_value`：平曲线全 0；tilt=1 时 x=0 → -1、x=1 → +1、x=0.5 → 0；bend 改变中点值（bend>0 时 x=0.5 的值 > 0，bend<0 时 < 0，tilt>0 前提下）；断点插值与端点外推。
- 映射：`speed_multiplier(±1)` = 4 / 0.25，`is_frozen` 的阈值，`gain_db(1)` = 12。
- `layer_program`：全平曲线时返回的程序 `==` 输入、增益 1.0。
- 全平曲线（以及 `curves=None`）下 `shape_cloud`（s = 0、0.5、1）输出与不传曲线时逐位一致。
- **位置偏移生效（Classic）**：输入 = 220 Hz 与 1760 Hz 两个音，各自每 1 秒开关一次（同步开关），offset tilt 使 1760 Hz 比 220 Hz 晚约 0.8 秒；s=1 与 s=0.3 两种形状下，输出里两音包络的互相关峰值时差在 0.8±0.25 秒（s=1）；s=0 时（全频一颗）时差 < 0.15 秒（曲线失效）。
- **定格生效**：低频音（220 Hz）由强变弱（前 1 秒响、之后安静），定格曲线让低频定格在起点 → 输出里 220 Hz 一直保持响；高频（1760 Hz）不定格 → 跟着源变化。
- **Modern 层偏移**：两层（层 0 = 220 Hz 开关信号，层 1 = 1760 Hz 开关信号），`layer_curves` offset tilt 使层 1 晚 0.8 秒 → 输出两音包络时差 0.8±0.25 秒。
- `tile_cloud(band_program=None)` 与改动前逐位一致（哈希回归，改动前先算好）。
- 音量曲线：tilt=+1 时高频比低频响约 24 dB（±4 dB，用两个等幅正弦测）。

## 15. 阶段 1-③：MIDI 调内移调

**依据**：`docs/PRODUCT_SPEC.md` 第 7 节。按键 = 在调内走几级；每个分音按自己的音名走相同级数；调外键折算到最近的调内音；不提供半音移调（本节只为对比试听实现一个半音移调版本，不进入产品）。

### 15.1 移调核心（复用吸附核心）

- `snap._snap_core` 增加可选参数 `extra_semitones_fn: Callable[[np.ndarray], np.ndarray] | None = None`：输入每个峰吸附后的目标 MIDI 整数音 `t_in`（数组），返回每个峰**额外**要移动的半音数。给定时：`ft = fp * 2 ** (((t_in - midi_p) * strength + extra) / 12)`，输出标签 = `(t_in + round(extra)) % 12`。`extra` 可以是小数（频率按小数移动，标签按取整；整数时与之前逐位一致），供 `transpose_semitones` 移动没有音名的噪声与瞬态。`None` 时行为与现在**逐位一致**。
- 新文件 `gss/transpose.py`：
  - `transpose_diatonic(x, sr, key, steps, n_fft=16384, hop=2048) -> 同形状数组`：单声道或 `(n, 2)`（联动立体声）。用吸附核心，`strength=0`（不再修音准，只移调），`extra = diatonic_shift_semitones(t_in % 12, steps, key)`（`t_in` 不在调内时先折算到最近调内音）。频段 `fmin=30 Hz`、`fmax=0.45·sr`（高频也要一起移，不能停在 5 kHz）。`steps=0` 时近似恒等。
  - `transpose_chromatic(x, sr, semitones, ...)`：同一核心，所有峰移动同样的半音数（只用于对比）。
  - `midi_to_scale_steps(note, root_midi, key, tie_cents=20) -> int`：先用 `snap_midi` 把 `note` 折算到最近调内音（与吸附同规则），再算它相对 `root_midi` 在调内走了几级（跨八度累计，例：A 大调根音 57：57→0、61→2、64→4、69→7、56→-1、60→2）。

### 15.2 MIDI 演奏渲染（新文件 `gss/midi.py`）

- `@dataclass(frozen=True) class Note`：`start_s`、`dur_s`、`midi`、`velocity=100`。
- `@dataclass(frozen=True) class VoiceParams`：`attack_s=0.02`、`release_s=0.5`、`velocity_depth=0.5`、`mode='diatonic'`（或 `'chromatic'`，仅对比用）。
- `render_midi(notes, layers, sr, key, root_midi, s, prog, seed, out_len, voice=VoiceParams(), curves=None, layer_curves=None, cache=None, crop_span_s=None) -> (out_len, 2)`：
  - 每个音：`diatonic` 模式算 `steps = midi_to_scale_steps(...)`，把**每一层**用 `transpose_diatonic` 移调（同一层、同一 steps 只算一次并缓存）；`chromatic` 模式用 `transpose_chromatic(note - root_midi)`。`steps = 0`（或半音数 = 0）时不移调，直接用裁剪后的层。
  - 移调后的电平补偿：增益 = `clamp(rms_in / rms_out, 1, +1 dB)`（整数 bin 移位的叠加会损失 0.5–0.9 dB；超过 0.45·sr 的高频损失不补）。
  - 移调前先把各层裁到播放头会读到的范围（`prog.start_s` ± 抖动 ± 音长 + 2 秒余量），节省计算；`crop_span_s` 给定时裁剪长度 = `max(所需长度, crop_span_s)`（必须是有限非负数），多次调用共用同一值时窗口相同、缓存可复用。
  - `cache`（可选 dict，可跨调用共用）：键包含 `sr`、调性、声部模式、层序号、层形状、裁剪窗口内容的完整哈希、级数/半音数、裁剪范围，换了素材、调性或采样率不会拿到旧结果。
  - 起音：总是打开 `onset_preroll`（忽略调用者 `prog` 里的值），避免颗粒形状偏竖时音头晚到 20–70 ms。
  - 重新触发：每个音的颗粒云从 `prog.start_s` 开始（第 14 节的播放头曲线照常生效），长度 = 音长 + 释放时间，种子 = `[seed, 音的序号]`。
  - 包络：线性起音 `attack_s`，保持到音结束，再线性释放 `release_s`；力度增益 = `1 - velocity_depth · (1 - velocity/127)`。
  - 放到输出的 `start_s` 位置叠加。

### 15.3 `run_midi_demo.py`（新脚本，放在 `proto/` 下）

- 输入 `out_stereo/02_snapped_full.wav`，A 大调，根音 A3（MIDI 57），输出到 `out_stereo/midi_demo/`。主播放头 `ShapeProgram(start_s=4.0, speed=1.0, spray_s=0.15)`；Modern = 6 个 NMF 层，Classic = 整段。
- 旋律（单音）：A3 C#4 E4 F#4 E4 C#4 B3 A3（MIDI 57 61 64 66 64 61 59 57），每个 0.9 秒、间隔 0.1 秒。
- 和弦进行：I – vi – IV – V = (57,61,64) (54,57,61) (50,54,57) (52,56,59)，每个 2 秒。
- 文件：`melody_modern_s05`、`melody_classic_s05`、`melody_classic_s00`、`chords_modern_s05`、`chords_classic_s05`、`chords_classic_s10`、`chords_classic_s05_chromatic`（半音移调对比），以及 `S0_source_4-12s`。统一到同一 RMS。
- 指标（写入 `midi_demo/metrics.md`）：每个文件的分音调外 %、主导音调外 %、`stereo_stats`；旋律文件逐音检查移调是否正确：把该音实际读取区间的素材 chroma 按该音的级数映射，与听到的 chroma 求相关，并看最佳级数是否与真实级数（模 7）一致。（审查后修改：原来的"主导音名 == 按键音名"只有在素材该处主导音恰好是根音时才可能成立，不能用来判断对错。）
- 运行时间目标 < 6 分钟。

### 15.4 测试 `tests/test_midi.py`

- `midi_to_scale_steps`：上面列出的 6 个例子。
- `transpose_diatonic`：
  - A3+C#4+E4 和弦，`steps=2` → 峰在 C#4、E4、G#4（各 ±1.5 Hz）。
  - `steps=7` → 所有峰频率翻倍（±0.3%）。
  - `steps=0` → 与输入的 SNR > 40 dB（中间部分）。
  - 高频也移动：7040 Hz（A8）分音 `steps=1` → 约 7902 Hz（B8，±10 Hz）。
  - 联动立体声：只有左声道有内容时，输出右声道低 > 40 dB。
  - 调内保证：随机调内分音组合（6 个），任意 `steps ∈ [-7, 7]`，输出分音调外 < 1%。
- `extra_semitones_fn=None` 时吸附核心输出与改动前逐位一致（先算哈希）。
- `render_midi`：
  - 起音时刻：输出能量在音的 `start_s` 之后 30 ms 内出现，之前（除前一个音的释放外）几乎静音。s ∈ {0, 0.25, 0.4} 多种子合并：前 30 ms 能量 / 稳态能量 ≥ 0.7（无预滚时只有 0.41 / 0.14 / 0.01）；s = 0.5、1 守护频谱引擎自身的起音。
  - 预滚单元测试：负起点颗粒只写尾部（单声道、立体声带声像），负起点的读取位置线性外推。
  - 裁剪路径：`start_s = 4`、lo > 0 时与不裁剪的 `shape_render` 一致（含曲线、每层曲线、非零级数）。
  - 缓存：跨不同层 / 调性 / 采样率 / 局部改动（3 ms 点击）共用缓存时结果与新缓存相同。
  - 电平补偿、层长校验、`crop_span_s` 非法值。
  - 释放：音结束后约 `release_s` 内衰减到 -40 dB 以下。
  - 复音：两个同时的音，输出 ≈ 两个单独渲染之和（同种子，误差 < 1e-9）。
  - 对比：A 大调和弦素材按和弦进行演奏，`diatonic` 模式分音调外 < 3%，`chromatic` 模式 > 10%。
  - 缓存：同一层同一 steps 只调用一次移调（用 monkeypatch 计数）。

## 16. 阶段 1-③ 补充：瞬态检测、瞬态保护、噪声与瞬态跟随移调

**依据**：用户反馈"原素材实、输出飘、缺质感"，诊断见修订记录"质感诊断"。素材的质感由大量细小瞬态构成（约 10% 的格子、近半在 2 kHz 以上），位置随机和长窗口移调把它们抹平。

### 16.1 `gss/transient.py`（新文件）

- `TransientParams`：`n_fft=2048, hop=512`；突然变大线索 `rise_db=9`（相对前 `rise_frames=4` 帧的平均，频率方向先平均 5 个 bin；信号开头当作从静音开始）；竖线线索为中值比较（`kernel=17`），竖向占比在 `vert_lo=0.3`–`vert_hi=0.8` 之间线性映射；两者相乘；比全局最响格低 `floor_db=100` 的格子不算；再按 `hold=(0.5, 1, 1, 0.7, 0.4)` 铺到 t-1 … t+3 帧。尺寸按 44.1 kHz 设定。
- `transient_mask(power)`：(bins, frames) 功率 → 每格瞬态度 [0, 1]。
- `harmonic_mask(power)`：每格在时间方向的中值比频率方向的中值高出多少 dB，3 dB 以下记为噪声、12 dB 以上记为有音高；平稳噪声接近 0（普通 `h²/(h²+v²)` 软掩码会把约一半噪声算作有音高，移调后电平掉约 3 dB）。
- `split_transients(x, sr)` → (瞬态, 其余)；`split_three(x, sr)` → (瞬态, 有音高, 噪声)：先用 2048 点取出瞬态，其余再用 8192 点分有音高与噪声（低音的分音才分得开）。立体声联动（左右合并能量算一个掩码），各部分相加严格等于输入。

### 16.2 颗粒引擎的瞬态保护

- `ShapeProgram.transient_protect`（默认 0，输出与之前逐位一致）：大于 0 且 `spray_s > 0` 时，每层拆成瞬态与其余；其余照常渲染，瞬态部分的位置随机乘 `1 - protect`；两部分各自匹配电平后相加。`shape_cloud`、`shape_sweep` 都支持；`render_midi` 里每个移调后的层只拆一次（放进缓存）。

### 16.3 MIDI 移调：噪声与瞬态跟随

- `VoiceParams.noise_follow`、`transient_follow`（0–1，原型默认 1 = 整层移调，与之前逐位一致；产品默认打算用 0）：小于 1 时三分；有音高的部分按级数移调；噪声与瞬态按 `follow × 根音键的移动半音数` 移动（`transpose_semitones`，瞬态用 2048 点短窗口，避免预回声）；为 0 时原样不动。根音键的移动按 `root_midi` 折算到调内后计算。整体电平补偿最多 +1 dB。
- 同时按下（相差 ≤ 10 ms）的几个音里，不移动的部分只由一个音发声（时值最长的，其次力度最大），避免和弦把同一个咔嚓叠成几层。

### 16.4 测试 `tests/test_transient.py`、`tests/test_midi_follow.py`

- 合成 click + 正弦：瞬态部分抓到 click 能量 > 90%，正弦误判 < 0.1%；白噪声误判 < 10%；文件第一个样本的音头、比音调低 54 dB 的轻微 click 都能抓到；hold 的帧权重；联动立体声；有音高部分不含 click、白噪声 < 5%、55 Hz 低音 > 95%。
- 保护：s = 0.5 / 1 时高频包络与原素材相关从 < 0.5 升到 > 0.9；保护量只作用于瞬态部分的随机；无随机时不起作用；扫描也生效。
- 跟随：用替身部分检查每部分移动的半音数与窗口；不动的噪声电平变化 < 1 dB、位置不变；短窗口预回声 < -50 dB；和弦里不动的部分只出现一次。

## 17. 阶段 1-④：A/B 按概率抽颗粒渐变

**依据**：`docs/PRODUCT_SPEC.md` 第 3、8 节。每颗颗粒（或频谱块）按概率来自 A 或 B，不是音量交叉淡化；Modern 每层一个 A↔B，Classic 用"来源 A↔B"曲线（随频率变化）；播放头按百分比对齐；两槽各自检测调性、各自对齐到同一目标调。

### 17.1 引擎

- `GrainParams.keep(t)`：每颗颗粒按起点时刻的概率保留。Poisson 流按 p 与 1-p 稀疏化得到两条独立的 Poisson 流，所以"A 保留 1-p 的云 + B 保留 p 的云"就等于"每颗颗粒各自从 A 或 B 取"（只对 Poisson 出现时刻成立）。
- `tiles.TileAlt` / `tile_cloud(alt=)`：每个频谱块先抽一次是否从 B 取（B 有自己的帧与扫描范围）；低于 fmin 的未平铺部分按功率权重 sqrt(1-p)、sqrt(p) 混合。
- `shape.Morph(source, prob(t, x))`：t 为输出秒数，x 为曲线轴上的频带位置（与播放头曲线相同的频带重心）。B 的程序把起点与速度乘以 len(B)/len(A)，所以两段在同一百分比、同时走完。时域引擎 = A 按 1-p 稀疏 + B 按 p 稀疏（不同子种子）；频谱引擎 = 逐块选源；交叉区两者都做。
- 电平目标：把 A、B 在各自读取范围内的功率按曲线轴分成 24 个频带，每带用该位置的时间平均概率加权：target² = tA²·Σ(1-p̄)a_b + tB²·Σ p̄·b_b（概率与频率无关时等于 (1-p)tA² + p tB²）。
- 概率处处为 0 时只渲染 A；处处为 1 时只渲染 B。瞬态保护打开时 B 也拆成瞬态与其余，各自跟随 A 的对应部分。暂不支持与播放头曲线同用。
- `shape_render(morph_layers=, morph_prob=)`：B 的第 i 层与 A 的第 i 层配对（两边都按暗→亮排序）；`morph_prob` 为一个函数或每层一个。

### 17.2 调性检测与对齐（`gss/keydetect.py`）

- `detect_key`：峰值能量音名分布与 Krumhansl–Kessler 大小调模板求相关。可信 = 相关 ≥ 0.75 且比"音集合不同的最佳调"高 ≥ 0.05（关系大小调共用同一套音，不算竞争）。静音返回不可信。
- 在用户素材上不稳：12 个文件里，按文件名标注的调只有少数被正确检出（Amaj granular → A 大调 0.89；Cmaj arp → B 小调 0.66，不可信；c melody → G 大调；cmin melody1 → F 大调等）。取调顺序（用户确认）：手动指定 > 可信的检测 > 不移调直接吸附；不从文件名读调（曾试过 `key_from_name`，已删除）。演示脚本把 B 槽按手动设定的 C 大调处理（`--b-key C`，`auto` = 只用检测）。
- `align_shift(src, dst, mode)`：relative = 音集合相同的最小移动（F 小调 → C 大调 +4；C 大调 → A 大调 -3）；tonic = 主音对主音；none = 不移。`align_to_key`：三分后只把有音高的部分在源调里吸附、移动、落到目标调最近的音；噪声和瞬态默认不动（见第 18 节的噪声 / 瞬态吸附强度）；电平补偿 ≤ +3 dB。
- 载入时把 B 的音量对齐到 A（原型在演示里按整段 RMS 做；用户确认产品默认打开、可关，正式实现只按有声音的部分测响度），否则渐变会同时改变响度。

### 17.3 瞬态检测补充

- 第三条线索"不是频谱峰"：在频率方向上比邻域（9 bin 中值）高 4–12 dB 的格子是分音，即使音很短也算有音高，不算瞬态。有音高 / 噪声判断的时间中值从 17 帧（约 0.4 s）缩短为 5 帧（约 0.12 s）。合成快速琶音（每音 90 ms，带拨弦声，含失谐）有 62–86% 判为有音高，瞬态 3–14%（之前大部分被判为瞬态）。
- Cmaj arp 在新判定下仍有约 75% 判为瞬态：每秒约 11 个起音，能量集中在明显分音上的只有 16%（A 为 58%），音名分布接近均匀（调外约 35%，均匀为 42%）。所以它在对齐时大多不被吸附；这类素材留给阶段 1-⑤ 的"噪声吸附强度"。

### 17.4 `run_morph_demo.py` 与测试 `tests/test_morph.py`

- 演示输出到 `out_stereo/morph_demo/`：A、B 原样与对齐后的参照；Modern 在颗粒形状 0.15 / 0.5 / 0.85 下 A→B 渐变 20 s；Classic 渐变；音量交叉淡化对照；各一半；暗层取 A 亮层取 B 及反过来；Classic 低频取 A 高频取 B。程序：A 从 4 s 开始，速度 1，随机 0.15 s，瞬态保护 100%（P2 设定）。
- 测试：常数概率决定 B 的功率占比；随时间变化；不同电平与按频率取源时的电平；两个引擎的频带轴；两个引擎、B 更短或更长时的百分比对齐；A、B 颗粒相互独立；低于 fmin 的部分随概率；常数 0 / 1 只用一个源；参数校验；保护路径指纹；调性检测、可信度的差距条件、对齐移动量与吸附结果。

## 18. 阶段 1-⑤：吸附速度与噪声 / 瞬态吸附强度

**依据**：`docs/PRODUCT_SPEC.md` 第 3 节：吸附强度、吸附速度（像 Auto-Tune 的 Retune Speed：快 = 硬吸附拉平颤音，慢 = 保留颤音与滑音）、噪声吸附强度（0–100%，默认 0%，吸附后噪声带音高、有金属 / 共鸣感）。

### 18.1 吸附速度（`SnapConfig.retune_ms`，默认 0 = 立即，与之前逐位一致）

- 关键发现：16384 点帧里，5–6 Hz 的颤音表现为不动的边带（载波被抑制），无论速度多慢都会被逐峰拉平（颤音标准差 25 → 5–15 音分，且随速度不单调）。4096 / 2048 点帧能跟上颤音：速度 0 / 60 / 200 ms 时标准差约 2 / 21 / 25 音分（原声 25）。所以吸附速度大于 0 时用 4096 点帧、hop = n_fft / 16（时间常数只有在远大于一个 hop 时才是真正的毫秒）。速度 0 仍用 16384 点（分辨率更好），所以"最快"一端在 0 与最小速度之间分辨率会变。
- `_retune_step`（每帧、每个追踪到的峰）：音高中心按 `centre_ms`（150 ms）平滑，目标音从中心吸附；施加的修正量按 `retune_ms` 一阶平滑地追随"目标 − 实测音高"；新轨迹从 0 修正开始，以吸附速度靠拢（像 Auto-Tune 慢档的逐渐靠拢）。
- 一帧内音高离中心超过 `centre_jump_semitones`（1 半音）视为新音（连奏跳进、滑音），中心与修正量重来；否则低音跳进会被拉回旧音约 250 ms。超出频段的峰不延续轨迹。
- 迟滞 `hysteresis_cents`（50）：目标音只有在中心离另一个调内音明显更近（再近 50 音分）时才换，中心停在两个音中点附近时不会来回跳。迟滞只在中心已稳定时生效（音高相对中心的平滑偏差 < 0.25 半音）：滑音后中心从旧音那侧慢慢靠过来，若照样保持，新音会在旧音上卡约 0.6 s。
- 合成人声线（6 个略偏音、延迟颤音、短滑音；原声颤音 21 音分、偏差 15）：速度 0 → 颤音 2.8 音分、偏差 0.3（机器人感）；60 ms → 18、0.9；200 ms → 22、4.3；600 ms → 21、8.6（颤音完整，一个音内只修正一部分音准）。

### 18.2 噪声 / 瞬态吸附（`keydetect.align_to_key`）

- `noise_strength`（0–1）：噪声部分直接吸附进目标调（不带对齐移动——噪声没有音名；噪声里残留的微弱音高成分因此落在目标调最近的音上，而不是跟随对齐移动）。
- `transient_strength`（0–1）：瞬态部分用 2048 点帧吸附（长帧会把音头抹掉一半以上）。
- 三部分来自软掩码，彼此重叠，分别处理再相加会掉 0.4–1.5 dB；最后整体再按输入电平补偿一次（≤ +3 dB）。
- 用户素材（`out_stereo/snap_demo/metrics.md`）：Amaj granular 噪声吸附 0 / 50 / 100%：调外 19 / 7 / 5%，清晰分音能量占比 0.42 / 0.54 / 0.69。Cmaj arp 大部分是瞬态，噪声吸附几乎无效；瞬态短帧吸附：调外 35 → 24%，起音 flux 0.42 → 0.36；长帧吸附：调外 1%，但 flux 0.16。

### 18.3 测试 `tests/test_snap_speed.py`、演示 `run_snap_demo.py`

- 测试：立即吸附拉平颤音、慢速保留颤音且随速度单调、稳定偏音在各速度下被纠正、长帧做不到、连奏跳进落到新音、中点附近不翻、宽颤音靠平滑中心、新音按速度靠拢、部分强度、hop 影响小、超范围峰不延续轨迹、噪声吸附把噪声拉进调且不带对齐移动、短帧吸附瞬态、整体电平、参数校验；变异体（不重置跳进、无迟滞、中心不平滑、修正不延续、平滑反向、噪声带移动、瞬态用长帧、无整体补偿、慢速仍用长帧）都能被抓到。
- 演示输出到 `out_stereo/snap_demo/`。

## 验收

- 全部测试通过。
- `run_demo.py` 在约 30 秒的立体声样本上 3 分钟内跑完。

## 修订记录

- 吸附相位加入 `(-1)^Δ` 项（代码审查发现）：真实样本上的重叠相加能量损失从 -2.6 dB 降到 -0.55 dB，吸附后调外能量 1.06% → 0.23%，中位偏差 4.0 → 2.3 cents。新增滑音回归测试。
- 峰追踪改为只按位置匹配。
- 颗粒在源太短时缩短 grain 长度，而不是用最后一个样本补齐。
- 新增非根音层（E、B）的调内测试，用来区分"调内级数移调"和"Quanta 式量化移调"。
- 第二轮审查修正：`cloud_pitch_aware` 改为按 grain 实际读取的源区间查主导音名，逐 grain 审计的违规比例从 2–4% 降到 0–0.4%（seed 7–12）；NMF 分量改用对数频率重心排序；`run_demo` 重跑前清掉旧的 `06_nmf_*` 文件。
- 已知局限：表里"主导音调外 %"按 0.37 s 的帧统计，一帧里叠着多个不同移调的 grain，对路线 C 的逐 grain 正确性不敏感，且随 seed 波动 ±1.2 个百分点；"分音调外 %"在真实素材上有约 3–4% 的颗粒窗旁瓣底噪。
- 第三轮审查修正：时频块的相位锁定原先会把来自不同块（不同源时刻、不同频带）的相位差混在一起，导致低音和落在频带边界上的持续音电平起伏（82 Hz 正弦最大 26 dB）；改为只锁定同一块的 bin 后起伏消失（新增 55 / 82 / 453 Hz 回归测试）。频率移动映射到两个 bin 之间的窄低频带改为原位保留（之前约 6% 的块被直接丢弃）。随机相位补偿 +9 dB。`11_tiles_gate_*` 的阈值改为 -15 dB（强 / 弱部分约 65% / 30% 能量），-30 dB 时弱部分只有约 5%，几乎听不出差别。内存峰值降低。
- 已知局限（时频块）：`out_len` 与源长度不同时，原位保留部分不跟随扫描位置；八度下移的块电平偏低约 3–4 dB（未补偿频谱主瓣压缩）。
- 第四轮审查修正（联动立体声）：时频块原先逐声道各自积分相位，左右相位差会随机游走，输出左右几乎完全不相关（真实素材 lr_corr 0.00，源为 0.13）；改为共用一张相位偏移场、各声道叠加自己的源相位后，恢复到 0.13–0.16，接近源。新增"部分相关噪声保持相关性""左右互换等变"等回归测试。
- 指标：立体声模式另列"逐声道分音调外 %"（合并功率会掩盖只在一侧的跑调分音）；`--mono` 模式按声道均值测量，与旧表可比。`run_demo` 默认输出目录：立体声 `out_stereo/`，`--mono` 为 `out/`。
- 已知局限（联动立体声）：吸附时两个声道共用位移，左右内容不同时较弱一侧可能略偏离调内（逐声道调外 L 0.67% / R 0.46%，单声道版 0.23%），其中绝大部分在 300 Hz 以下，主要受频率分辨率限制；逐声道单独吸附的收益很小且会破坏声像，因此保持共用。
- 阶段 1-① 颗粒形状（第 13 节）审查修正：引擎 T 的子频带改用 sqrt 权重（各带独立做颗粒时按功率相加，原来有 ±1.5 dB 的频谱波纹）；播放头位置改为颗粒内容的中心（原来是颗粒起点，定格时位置会随形状移动约 0.4 s）；播放头整段越过素材末尾时按尾部 1 秒的电平匹配（原来按整层电平，可能放大 15 dB 以上）；s≥0.6 纯 S 区和交叉区用同一个子种子；扫描点去重。尝试过"均匀加抖动"的颗粒起点（电平更稳），但会削弱竖端的颗粒感，故仍用随机（泊松）起点，`GrainParams.onset_mode` 保留为可选项。
- 阶段 1-② 每层播放头审查修正：位置偏移方向改为"正 = 更晚发声"；冻结 / 越过素材开头时的电平匹配不再退回整段（原来可能放大 40 dB）；全频单带按 800 Hz（x=0.5）取曲线值；宽频带按频带的对数频率重心取曲线值（原来取极端位置，会出现重影和电平跳变）；演示改用逐频带的取材位置跟踪来验证偏移量。
- 已知局限（原型扫描）：`shape_sweep` 是把多个固定 s 的渲染沿时间交叉，S 区两份渲染对持续不变的纯音可能相互抵消（真实素材上不明显）；正式插件里旋钮是同一个引擎连续变化，不存在这个问题。
- 阶段 1-② 补充：各频带取曲线值的位置改为该频带的对数频率重心（按 bin 权重，范围 40 Hz–16 kHz），引擎 T、S 与电平目标一致；宽频带（s≈0.02–0.25）下一个音仍可能被两侧频带各取一次，但错位被压缩到约 ±0.6 秒以内（原来约 ±1.1 秒）。因此 14.4 的音量曲线测试在 s=0.3 时预期约 21 dB（±4），不再是 24 dB。演示的 `metrics.md` 改用逐频带取材位置跟踪表（`read_*` 实测、`exp_*` 理论值、`flags` 标出偏差 > 0.25 秒的频带）；Modern 的理论值是按层能量加权的近似，速度曲线（P3）因为偏移随时间漂移，跟踪只作参考。
- 阶段 1-③ MIDI 审查结论：移调数学全部正确；"按 A 听起来像 E/B"不是 bug——听到的音 = 素材读取处的主导音 + 按键级数，而素材 4 秒处的主导音是 B/E（两者几乎平局）。修正：低颗粒形状（s ≲ 0.45）的起音延迟（预滚颗粒起点，避免音头晚到 30–56 ms）、裁剪路径与缓存键的测试/健壮性、移调电平补偿（≤ +1 dB）、演示指标改为 chroma 映射相关；提速（区域复制向量化、移调不算标签、steps=0 跳过、共享裁剪）。产品备注：多声部同时发声没有增益控制，8 声部约 +9 dB，需要声部增益归一或依赖输出限幅器。
- 产品决定（用户确认）：按键不一定听到该音名——按键 = 相对素材走几级，按根音键 = 素材原样；不做自动对准按键音名。
- 质感诊断（用户反馈"原素材实、输出飘、缺质感"）：逐级渲染在 `out_stereo/texture_diag/`（指标见其中 `metrics.md`、`midi/metrics.md`）。
  - 最大原因是位置随机 `spray_s = 0.15`：输出起伏与原素材的相关从约 1.0 降到约 0.45，瞬态 flux 少约 20%，Modern 低频占比 5.1% → 3.1%。`spray_s = 0` 时相关回到 0.83–0.97，低频基本回来。
  - 第二是移调：16384 点相位声码器把瞬态抹开（flux 0.239 → 0.167）；只移调谐波部分、噪声与瞬态不移调（HPSS 分离）时为 0.213。
  - MIDI 演奏中：现版 flux 0.160 / 0.151（旋律 / 和弦），位置随机 0 → 0.177 / 0.173，再加"噪声瞬态不移调" → 0.203 / 0.217；原素材 0.246。同步颗粒（规则出现时刻、按位置取材）与后者相当，不需要。
  - 时域引擎在 `spray = 0`、规则出现时刻、`grain_jitter = 0` 时可以近乎逐样本还原素材（相关 0.99），即"实"的一端在引擎上可达。
- 瞬态检测（已实现，见第 16 节）：逐帧逐频段两条线索相乘得"瞬态度"——①该频段比前 4 帧平均突然变大（dB）；②中值比较像竖线（与上下频段一样响）而非横线；可再加相位偏离预期作第三线索。用户素材 4–13 s：门槛 0.5 时约 10% 的格子判为瞬态，其中约 47% 在 2 kHz 以上，85% 的帧至少有一格——素材的质感由大量细小瞬态构成。候选处理：移调时瞬态格子相位重置（或换短窗口）；三分为有音高 / 瞬态 / 其余噪声，各自"跟随移调""跟随随机"；颗粒与频谱块在瞬态格子上不做位置随机、对齐音头。
- 第 16 节实现后的审查修正：有音高 / 噪声改用峰值高出量的掩码（原软掩码把一半平稳噪声算作有音高、电平掉 3 dB）；信号开头当作静音（第一个音头能检测到）；地板 70 → 100 dB（响的音调不再盖住轻微 click）；根音移动按 `root_midi` 计算；跟随移调的瞬态用短窗口；`render_midi` 里每层只拆一次；`shape_sweep` 支持保护；无随机时跳过保护；和弦里不动的部分只发声一次。
- 第 16 节在用户素材上的渲染（`out_stereo/texture_diag/protect/`，Modern、s = 0.5，瞬态 flux 旋律 / 和弦，原素材 0.246）：现版 0.160 / 0.151；只加保护（移调照旧）0.168 / 0.165——瞬态在移调时已被抹开，保护必须配合"瞬态不移调"；保护 + 噪声瞬态都不移调（随机仍 ±0.15 s）0.192 / 0.191；噪声跟随、瞬态不移 0.184 / 0.174；随机 0.05 + 保护 + 都不移调 0.197 / 0.199；全部不随机（F）0.203 / 0.217。注意：这段素材约 36% 的低频（< 150 Hz）被判为噪声（不够稳定、没有清晰分音），所以不跟着移调，和弦里只出一份，和弦的低频占比 3.3% → 2.2%。
- 阶段 1-④ 实现与审查修正（见第 17 节）：按频带加权的电平目标（与频率有关的 A↔B 曲线不再跳 3 dB 以上）、两引擎频带位置一致、常数概率只用一个源、静音与单声道输入、可信度加差距条件、文件名取调、演示不再删除输出目录里的其他文件；瞬态检测增加"不是频谱峰"线索。
- 阶段 1-⑤ 实现与审查修正（见第 18 节）：吸附速度用短帧；连奏跳进重置、超范围峰不延续、目标迟滞；噪声 / 瞬态吸附强度；整体电平补偿；参数校验。
- 用户确认取调顺序：手动 > 有把握的自动检测 > 不移调直接吸附，不用文件名；删除 `key_from_name`。
- 用户确认：载入时两槽音量对齐默认打开（可关，关时用每槽增益旋钮）。
