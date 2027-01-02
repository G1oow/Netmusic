# 调性模型换为 drone-v2、BPM 取整显示与内嵌 MiSans Bold 统一界面字体

<!-- status: accepted (supersedes ADR 0010) -->

> 状态：已接受。**取代 ADR 0010**：调性模型从 MusicalKeyCNN 的 ONNX 导出 `keynet.onnx` 换成 drone-v2 的 `drone-v2.onnx`（MIT，462,056 字节），前端改为 drone 官方单速率 CQT（n_fft 32768、hop 4096、208 个 24-bins/octave 小波、1% L1 稀疏化、取 `log1p(|CQT|)` 行 8..199 → 192 bins @ 22050 Hz）；模型指纹改为 `beat-this-small0+drone-v2`，分析旁挂缓存升级为 `version=7`（3/4/5/6 全部拒绝）。同时记录两项界面/数值决策：Beat This! 的 BPM 结果四舍五入到整数显示与复制（不换 DeepRhythm），以及全界面统一内嵌 MiSans Bold（移除字体选择器、字体字节作为 PE 资源链接进 `Netmusic.vst3`、ComboBox 闭合面改 D2D 绘制）。ADR 0010 中「MusicalKeyCNN + rosa CQT + 4 个 keynet 许可 + 44100 Hz 调性输入」的部分全部废止；Beat This! BPM 模型、许可门禁与随包许可机制继续有效。

## 背景

1. 用户实测 92 BPM 的曲目显示为 92.6。对 `Without you` 的 MP3 物理拍速拟合证明真实拍速约 92.64 BPM（155 个内点拍跨 189 拍 / 122.37 s，残差 std 11.4 ms），因此误差来自「显示一位小数」而不是估计错误：决定保留 Beat This!，把结果四舍五入到整数显示与复制。
2. 调性模型候选评估：DeepRhythm（实测对 `Without you` 输出 123 BPM，官方留出集 Acc1 仅 61–71%）、S-KEY（权重仅限非商业研究，不可公开分发）、drone-v2（MIT 代码与权重，干净三和弦 24/24 全对，`Without you` 以 74.5% 给出 F# 大调）。选 drone-v2，不接 S-KEY。
3. 设置抽屉过渡动画中「02 音质档位」「03 界面字体」文字突然变大：根因是预览用 D2D（`MiSans` weight 800）而原生 ComboBox 闭合面用 GDI（`MiSans Heavy` lfWeight 400）两套管线墨迹不同；同时用户要求全界面统一 MiSans Bold、移除字体下拉、字体随项目打包。

## 决策

### drone-v2 调性模型

- 资产：`drone-v2.onnx`，URL `https://huggingface.co/lvndry/drone/resolve/214d1c7fdefb2510f3828047fc1da51391e00089/drone-v2.onnx`，sha256 `d0f0f1dff52150b8c3fe1b7d70958a6fe17cdb862ba921421fecefeb4d302d0f`；许可 `drone-v2-LICENSE.txt`（仓库 pin `2c2481ca37fae2bbded615d2cf881e3774ce95e5`，sha256 `4dcf65c9…62aa4`）。旧 `keynet.onnx` 与 4 个 musical-key-cnn 许可在 `.toolchain/`、`dist/`、`build/` 自动清理。
- 前端（`src/plugin/net/keymodel.cpp`，已与参考算法逐值一致：mean 0.11746817 / l2 19.40650568 差 0.000000，与 librosa 最大差 0.0294）：
  - 22050 Hz 单声道；`n_fft=32768`、`hop=4096`、`center=True`、`pad_mode='constant'`、`window='ones'`；`T = 1 + floor(N/4096)`。
  - 208 个小波：`FMIN = 16.351597933828117 * 2^(8/12)`，`alpha=(2^(2/24)-1)/(2^(2/24)+1)`，`ilen = 22050/(alpha*f)`，`a=floor(-ilen/2)`、`b=floor(ilen/2)`、`N=round(b-a)`，`sig=exp(i*(a+n)*2πf/22050)*(0.5-0.5cos(2πn/N))`，L1 归一，`lpad=floor((32768-N)/2)`，乘 `ilen/32768`，复数 32768 FFT，稀疏化 `quantile=0.01`，再乘 `1/sqrt(ilen)`；只计算行 8..199（192 行）。
  - 特征 `log1p(hypot)` 行主序 `[192, T]`；模型输入 `features` `{1,192,T}`，输出 `logits` `{1,24}`（检查有限值），`tonic = best/2`、`minor = best % 2 == 1`。
  - 44100 Hz 输入先经既有 127-tap Blackman-Harris 2:1 抽取到 22050 Hz；`kMinSeconds=3.0`、`kMinFrames=8` 门限保留。
- 缓存与指纹：`kCacheVersion = 7`（6 保留给 nettest 负例 `version=6-future`），`kModelFingerprint = "beat-this-small0+drone-v2"`（`scripts/bundle-assets.mjs` 同步）。
- 测试：`nettest keyparity` 用 Python 参考算法模拟值断言探针（容差 0.035，对应算法 vs librosa 的 0.0294 包络）、全局 mean/L2（1e-3 / 0.02）与 logits（容差 0.1，argmax=1）；`nettest analyzetest` 的假 key 模型改用 `features` 3D 输入 / `logits` 24 输出与 `drone-v2.onnx` 文件名；TestWav 调性断言不变（C 大调 / D 大调 / F 小调实测通过）。

### BPM 取整

- `analysis.cpp`：`result.bpm = std::round(bpm)`（整数作为 double），`result.bpmInt = max(1, lround(rounded))`；侧车写同一取整值，`LoadCache` 的 `|bpmInt - llround(bpm)| <= 1` 校验继续成立。
- UI `BpmText()` 输出整数（`%.0f`），节拍页 46 px 读数与「复制 BPM」剪贴板内容一致（`Without you` → `93`，合成 120 → `120`）。
- `editortest` 剪贴板断言由 `120.0` 改为 `120`。

### 内嵌 MiSans Bold 与统一字体

- 字体：官方 `MiSans.zip`（227,880,072 字节，sha256 `b6aa1fc8…81d9`）内 `MiSans/ttf/MiSans-Bold.ttf`（8,009,316 字节，sha256 `d0c1d327…fe1e`），原版未改名；`bootstrap-toolchain.mjs` 新增 `fonts` 组件按成员精确解出并校验。许可原件 `MiSans-LICENSE.pdf`（79,535 字节，sha256 `4a93a27c…cb86`）随包，另加仓库内 `licenses/MiSans-NOTICE.txt` 署名与来源声明（满足小米许可第 1 条注明使用 MiSans、第 2 节第 4 条保留版权声明与协议）。
- 资源：`scripts/version-resource.mjs` 扩展 `multiResourceDirectory()` / `buildResourceObject()` / `buildVersionObject(parsed, vendor, { resources })`，把 RT_RCDATA(type 10) id 101 与 RT_VERSION 放进同一个 COFF `.rsrc$01`/`.rsrc$02`（无额外资源时输出逐字节不变）。`build.mjs` 校验字体 sha256/size 后链接进 `Netmusic.vst3`；不裸放 `.ttf`。
- 运行时：`GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|UNCHANGED_REFCOUNT)` 取模块句柄 → `FindResourceW(h, 101, 10)` → `LoadResource`/`LockResource`（永久有效）；`AddFontMemResourceEx` 注册 GDI 字体；`IDWriteFactory5` + `IDWriteInMemoryFontFileLoader` + `IDWriteFontSetBuilder1` + `CreateFontCollectionFromFontSet` 建自定义 `IDWriteFontCollection`，所有 `CreateTextFormat` 统一 `L"MiSans"` + `DWRITE_FONT_WEIGHT_BOLD`（实测解析到 weight 630 的 MiSans-Bold 唯一字重），含原 `| 32` 等宽格式。GDI `MakeFont` 统一 `L"MiSans"` + FW_BOLD。`src/plugin/ui/fonts.h/.cpp`（字体枚举）删除。
- 设置抽屉：移除「03 界面字体」与 `comboFont`；行号为 `01 登录态 Cookie`、`02 音质档位`、`03 运行时目录`；底部固定注明 `字体：MiSans Bold · 小米字体`；`config.font` JSON 字段保留兼容但界面不再读写。
- ComboBox 闭合面：抽出共享的 D2D 绘制函数，`drawComboPreview`（WIC 渲染目标）与 `PaintComboField`（`ID2D1DCRenderTarget` + 缓存 32bpp DIB + `BitBlt`）使用同一套 `gfx.Format`/`DrawUiText`/像素对齐的本地 DIP 坐标；实测 DC RT 与 WIC RT 在 96/120/144 DPI 输出逐像素一致（diffPx=0）。下拉列表项仍用 GDI `fontUi`（MiSans Bold）绘制。
- 许可清单：移除 musical-key-cnn 4 项；新增 `drone-v2-LICENSE.txt`、`MiSans-LICENSE.pdf`、`MiSans-NOTICE.txt`；保留 onnxruntime(2) + vst3sdk + beat-this，共 7 个文件。`bootstrap-toolchain.mjs` 下载描述符 15 → 14（新增 MiSans.zip、去掉 4 个 keynet 许可、加 drone/MiSans 许可）。

## 后果

- `dist/Netmusic.vst3` 体积增加约 8 MB（内嵌字体），但界面不再依赖用户机器安装的 MiSans；字体缺失/加载失败时回退系统字体并记录日志。
- 旁挂缓存版本升级使旧缓存失效并重算一次。
- 后续若再换模型/字体，需同步 `bundle-assets.mjs`、`bootstrap-toolchain.mjs`、`analysis.cpp`、`keymodel.cpp` 与 `nettest`/`editortest` 契约。
