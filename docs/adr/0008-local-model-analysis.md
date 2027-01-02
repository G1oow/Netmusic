# 本地模型分析（BPM / 调性）：Beat This! + S-KEY + ONNX Runtime

<!-- status: accepted (resource/licensing details refined by the build asset manifest; key model superseded by 0010; installed model path per 0013: models live inside the bundle Contents/Resources, 0012's sibling ./model is retired) -->

> 状态：部分取代（ADR 0010，其后调性模型又被 ADR 0015 换为 drone-v2）。BPM 仍为 Beat This! small0（MIT，结果四舍五入为整数显示与复制）；**调性模型已从 S-KEY 换为 drone-v2（`drone-v2.onnx`，MIT，见 ADR 0015；ADR 0010 的 MusicalKeyCNN `keynet.onnx` 已废止）**，解码采样率、CQT 前端、`version=5`（v4 起带模型指纹，v5 为改进 BPM 周期估计后的缓存版本）+ `models=<模型指纹>` 缓存、7 个随包许可文件与旧 S-KEY 资产清理见 ADR 0010。本文其余部分（ONNX Runtime 动态加载、log-mel 前端、DSP 回退、体积/耗时基线）仍有效。

ADR 0007 的纯 DSP 估计（自相关 + Krumhansl-Kessler）在半速/倍速与调性准确率上有上限。按用户决定改为**本机模型推理**，DSP 管线保留为模型不可用时的回退。

## 决策

- **BPM：Beat This!**（CPJKU Linz，ISMIR 2024；代码与官方权重 **MIT**）的 ONNX 导出 `beat_this_small0.onnx`（10.5 MB，来自 HuggingFace `nilsbc/beat-this-onnx`，MIT；sha256 `53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a`）。
  - 输入：`[1, T, 128]` log-mel（22050 Hz，n_fft 1024，hop 441，n_mels 128，f_min 30，f_max 11000，Slaney mel，torchaudio 默认 `norm=None`，`power=1`，`normalized="frame_length"`，`log1p(1000·x)`）。
  - 分块：1500 帧 / 6 帧 border / `keep_first` 聚合（与官方 `inference.py` 一致）。
  - 后处理：±3 帧局部极大且 logit > 0 → 相邻峰合并（`width=1`）→ **正激活（`max(logit-0.3, 0)`）归一化自相关**粗搜（14–46 帧、步长 0.25，含 2×lag 项）+ 细搜（±0.3 帧、步长 0.01）得初始周期 → 峰相位投票（2.2 帧容差内点数最多、并列取残差和最小）→ **4 轮 2.2 帧容差内点最小二乘拟合 beat 序号→帧**（排除半拍多检峰；无法收敛时回退全局 OLS）→ BPM 折叠进 `85–185`。
  - 只取前 **240 秒**音频（代表性足够，控制耗时）。
- **调性：MusicalKeyCNN**（原方案 S-KEY 已淘汰，见 ADR 0010）：`keynet.onnx`（1.85 MB，MIT 声明，sha256 `68a2688c211486e3ec71f353bc5d6d8185a4e3450b2823326fc55233497ac3f7`）；输入 `spectrogram [1, 1, 105, T]`（自研 105-bin log-magnitude CQT，44100 Hz / hop 8820 / 24 bins/oct / fmin 65）→ `logits [1, 24]` argmax 映射到 tonic + 大小调。只取前 **240 秒**，要求 ≥ 3.0 s。
- **推理运行时：ONNX Runtime 1.22.0**（MIT，NuGet `Microsoft.ML.OnnxRuntime` 的 `win-x64` `onnxruntime.dll`，12.4 MB）。运行时用 `LoadLibraryExW` + `OrtGetApiBase` 从**插件目录**动态加载，不链接 import lib、不安装系统组件。
- **前端实现**：仓库内自研 log-mel（`beatmodel.cpp`），已与官方 `logmel.onnx` 逐值对齐（误差 ~1e-4，来源于解码重采样差异），不打包 `logmel.onnx`。
- **回退**：`onnxruntime.dll` / 模型缺失、音频过短（Beat This! < 1 秒、MusicalKeyCNN < 3 秒）、过静、输出尺寸异常或取消时，BPM 与调性**各自**回退到 ADR 0007 的 DSP 估计。
- **资源位置**：开发构建 bundle 内 `Contents/Resources/{beat_this_small0.onnx,keynet.onnx}`、`Contents/x86_64-win/onnxruntime.dll`（与插件 DLL 同目录）与 `Contents/Resources/licenses/`（8 个文件：ONNX Runtime LICENSE + ThirdPartyNotices、VST3 SDK LICENSE、Beat This! LICENSE、MusicalKeyCNN 三个许可/来源文件，见 ADR 0010）。**安装版（ADR 0013 Inno Setup 安装器）**：安装到标准 VST3 目录或自定义目录后，整个 `Netmusic.vst3` bundle 自包含，两个模型与运行库、许可都仍在上述 `Contents\Resources` / `Contents\x86_64-win` 位置（ADR 0012 的并列 `<安装目录>\model\` 已退役）。`scripts/build.mjs` 按 `scripts/bundle-assets.mjs` 单一声明从 `.toolchain/` 复制开发 bundle 资产（内容相同则跳过复制、缺失许可文件报错退出），并把 DLL/模型复制到 `build/`（供 `nettest.exe`）；旧方案遗留的 `skey.onnx` 与 `skey-weights-NOTICE.txt` 在构建时从 dist/build 清除。`FindModel` 查找顺序（未设覆盖时）与 `NETMUSIC_MODELS_DIR` 独占覆盖语义：`NETMUSIC_MODELS_DIR` 非空时只查该目录（设为指向空目录可强制走 DSP 回退）；否则依次查 `<module>\..\..\..\model`、`<module>\model`、`<module>\..\Resources`、`<module>\models`（安装版命中第 3 项 `<module>\..\Resources`，前两项旧 `model` 回退仅为兼容旧安装保留）。`NETMUSIC_ONNXRUNTIME_DLL` 可覆盖运行库 DLL 路径。
- **缓存**：`<音频文件名>.analysis.txt` 为 `version=5`、`source=model`、`models=<模型指纹>`（`beat-this-small0+musical-key-cnn-keynet`），只在 BPM 与调性都来自模型时写入；旧版本或伪造/损坏/指纹不符的旁挂文件一律视为未命中并重算，DSP 回退结果不写入模型缓存。
- **下载**：`scripts/bootstrap-toolchain.mjs` 幂等下载 ONNX Runtime（NuGet）、两个模型与许可快照（固定 URL/commit + sha256 校验），并清理已淘汰的旧 S-KEY 模型文件；Windows 系统代理会被 curl 自动带上。
- **界面**：节拍页完成状态文案改为「分析完成 · 本地模型估计，半速/倍速可能有两种解读，请与曲目核对」；其余布局/交互不变。

## 许可与体积

- ONNX Runtime：MIT（附带 `ThirdPartyNotices.txt`）；Beat This! 权重：MIT（作者注明训练数据含版权/CC 限制素材，权重作为研究成果分发）；MusicalKeyCNN 权重：按模型作者 MIT 声明随包与商业再分发均允许（训练数据含 GiantSteps MTG 与 Beatport EDM Key Dataset，标注 CC BY-SA 4.0 的残余不确定性见 ADR 0010）。原 S-KEY 模型（权重仅限非商业研究）已淘汰，不再随包分发。
- bundle 增加约 **24.2 MiB**（DLL 12.4 MB + 模型 10.5 MB + 1.85 MB）；此前 bundle 约 0.85 MB，且「不打包任何第三方 DLL」的旧约束（ADR 0002 / 0006 的前提）**就此取消**，用 `bootstrap-toolchain.mjs` 重新构建可复现。

## 后果与已知局限

- 首次分析变慢：30 秒音频约 1.8–2.1 秒，240 秒约 5.5 秒（后台线程，不阻塞界面）；缓存命中仍瞬时。
- 纯合成测试音频（三正弦和弦 + 噪声鼓，`tools/testwav`）属于模型的分布外样本：120 BPM C 大调、100 BPM A 小调、87 BPM D# 小调结果正确；140 BPM、175 BPM、128 BPM 的 BPM 误差 ≤ 3%，调性在只有三和弦的合成音频上可能偏离（与官方 `logmel.onnx` + Python 参考结果一致，非实现错误）。真实音乐预期按论文基准提升。
- 半速/倍速歧义仍需界面提示核对（折叠与先验无法彻底消除）。
- 商业分发不再需要移除任何模型：`beat_this_small0.onnx`、`keynet.onnx` 与 `onnxruntime.dll` 均为允许公开/商业再分发的资产；`node scripts/build.mjs --commercial` 保留为通用许可过滤机制（当前清单下无被排除项）。MusicalKeyCNN 训练数据的许可 caveat 见 ADR 0010。
