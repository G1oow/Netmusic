# 本地模型分析（BPM / 调性）：Beat This! + S-KEY + ONNX Runtime

<!-- status: accepted -->

ADR 0007 的纯 DSP 估计（自相关 + Krumhansl-Kessler）在半速/倍速与调性准确率上有上限。按用户决定改为**本机模型推理**，DSP 管线保留为模型不可用时的回退。

## 决策

- **BPM：Beat This!**（CPJKU Linz，ISMIR 2024；代码与官方权重 **MIT**）的 ONNX 导出 `beat_this_small0.onnx`（10.5 MB，来自 HuggingFace `nilsbc/beat-this-onnx`，MIT；sha256 `53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a`）。
  - 输入：`[1, T, 128]` log-mel（22050 Hz，n_fft 1024，hop 441，n_mels 128，f_min 30，f_max 11000，Slaney mel，torchaudio 默认 `norm=None`，`power=1`，`normalized="frame_length"`，`log1p(1000·x)`）。
  - 分块：1500 帧 / 6 帧 border / `keep_first` 聚合（与官方 `inference.py` 一致）。
  - 后处理：±3 帧局部极大且 logit > 0 → 相邻峰合并（`width=1`）→ **最小二乘拟合 beat 序号→帧**得每拍帧数（消除 50 fps 帧量化）→ BPM 折叠进 `85–185`。
  - 只取前 **240 秒**音频（代表性足够，控制耗时）。
- **调性：S-KEY**（Deezer，**代码 MIT，但模型权重仅限非商业研究用途**；`musetric/skey-onnx` 的 `skey.onnx`，0.34 MB，sha256 `5113c1378c1007c8559fcb767593366ba9794397b060535eb80a113db50530fc`）。
  - 自包含图：输入 `audio [1, samples]`（22050 Hz 单声道、峰值归一化）→ 内部 harmonic VQT + ChromaNet → `probs [24]`；类别顺序为 `A Major…G# Major, B minor…Bb minor`，取 argmax 映射到 tonic（0 = C … 11 = B）+ 大小调。
  - 只取前 **240 秒**。
- **推理运行时：ONNX Runtime 1.22.0**（MIT，NuGet `Microsoft.ML.OnnxRuntime` 的 `win-x64` `onnxruntime.dll`，12.4 MB）。运行时用 `LoadLibraryExW` + `OrtGetApiBase` 从**插件目录**动态加载，不链接 import lib、不安装系统组件。
- **前端实现**：仓库内自研 log-mel（`beatmodel.cpp`），已与官方 `logmel.onnx` 逐值对齐（误差 ~1e-4，来源于解码重采样差异），不打包 `logmel.onnx`。
- **回退**：`onnxruntime.dll` / 模型缺失、音频过短（< 1–2 秒）、过静、输出尺寸异常或取消时，BPM 与调性**各自**回退到 ADR 0007 的 DSP 估计。
- **资源位置**：bundle 内 `Contents/Resources/{beat_this_small0.onnx,skey.onnx}` 与 `Contents/x86_64-win/onnxruntime.dll`（与插件 DLL 同目录）；`scripts/build.mjs` 从 `.toolchain/` 复制，并把 DLL/模型复制到 `build/`（供 `nettest.exe`）。可用环境变量 `NETMUSIC_ONNXRUNTIME_DLL` / `NETMUSIC_MODELS_DIR` 覆盖路径（把 `NETMUSIC_MODELS_DIR` 设为空目录可强制走 DSP，便于测试回退）。
- **缓存**：`<音频文件名>.analysis.txt` 版本升到 `version=2`；`version=1`（纯 DSP 结果）自动失效重算。
- **下载**：`scripts/bootstrap-toolchain.mjs` 幂等下载 ONNX Runtime（NuGet）与两个模型（HuggingFace，含 sha256 校验；Windows 系统代理会被 curl 自动带上）。
- **界面**：节拍页完成状态文案改为「分析完成 · 本地模型估计，半速/倍速可能有两种解读，请与曲目核对」；其余布局/交互不变。

## 许可与体积

- ONNX Runtime：MIT（附带 `ThirdPartyNotices.txt`）；Beat This! 权重：MIT（作者注明训练数据含版权/CC 限制素材，权重作为研究成果分发）；**S-KEY：代码 MIT，但 `skey.pt` / `skey.onnx` 权重仅限非商业研究用途**（Deezer `deezer/skey` README 明确：MIT 不适用于模型权重，仅可用于 non-commercial research）。因此本插件随包分发的 `skey.onnx` 只能用于个人/非商业研究，**不得用于商业分发**；商业使用需移除该模型（调性自动回退 DSP）或取得 Deezer 授权。
- bundle 增加约 **23 MB**（DLL 12.4 MB + 模型 10.9 MB）；此前 bundle 约 0.85 MB，且「不打包任何第三方 DLL」的旧约束（ADR 0002 / 0006 的前提）**就此取消**，用 `bootstrap-toolchain.mjs` 重新构建可复现。

## 后果与已知局限

- 首次分析变慢：30 秒音频约 1.8–2.1 秒，240 秒约 5.5 秒（后台线程，不阻塞界面）；缓存命中仍瞬时。
- 纯合成测试音频（三正弦和弦 + 噪声鼓，`tools/testwav`）属于模型的分布外样本：120 BPM C 大调、100 BPM A 小调、87 BPM D# 小调结果正确；140 BPM、175 BPM、128 BPM 的 BPM 误差 ≤ 3%，调性在只有三和弦的合成音频上可能偏离（与官方 `logmel.onnx` + Python 参考结果一致，非实现错误）。真实音乐预期按论文基准提升。
- 半速/倍速歧义仍需界面提示核对（折叠与先验无法彻底消除）。
- **商业分发前必须移除 `skey.onnx`**（调性自动回退 DSP），或取得 Deezer 对模型权重的商业授权；`beat_this_small0.onnx`（MIT）与 `onnxruntime.dll`（MIT）不受影响，可继续随包分发。
