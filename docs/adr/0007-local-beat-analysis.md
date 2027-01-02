# 本地节拍分析（BPM / 调性）与剪贴板写入 BPM

<!-- status: accepted -->
<!-- 模型优先方案（Beat This! 估计 BPM、MusicalKeyCNN 估计调性）见 [0008-local-model-analysis.md](0008-local-model-analysis.md) 与 [0010-musical-key-cnn-key-model.md](0010-musical-key-cnn-key-model.md)；本文的 DSP 管线保留为模型不可用时的回退。 -->

> 状态：部分取代（ADR 0008 / 0010）。BPM 与调性的默认来源已是本地 ONNX 模型（Beat This! small0 + MusicalKeyCNN）；本文的 DSP 管线降级为模型/运行库缺失、输入异常或取消时的回退。旁挂缓存现为 `version=5`、`source=model`、`models=<模型指纹>`，只缓存两个维度都来自模型的结果（DSP 回退结果不入缓存）；「复制 BPM」写入 1 位小数文本（如 `120.0`）等界面与交互决策仍有效。

新增「节拍页」：显示当前缓存音频的 BPM 与调性，并提供「复制 BPM」按钮。BPM / 调性在**本机**由 DSP 估计，不引入第三方服务；按钮只把 BPM 写入剪贴板，不做宿主窗口自动化。

## 决策

- **解码用系统 Media Foundation**（`IMFSourceReader` + `mfplat.lib` / `mfreadwrite.lib` / `mfuuid.lib` / `propsys.lib`）：Win10+ 自带 FLAC / MP3 解码器，不下载、不打包任何第三方 DLL（延续 ADR 0002 / 0006 的零外部依赖前提）。解码后下混单声道并重采样到 22050 Hz，只取前 12 分钟。
- **BPM**：1024 点 Hann 窗 FFT（hop 256）→ 对数幅度谱正半波通量（onset envelope）→ 局部均值去除（±0.5s）→ 自相关（50–200 BPM 对应滞后）→ 乘对数正态先验（中心 120 BPM、σ = 1 个八度）取峰值滞后 → 抛物线插值细分 → 折叠进 `85–185` BPM。展示与复制保留 1 位小数（`%.1f`，如 `120.1`），取整值 `bpmInt` 仍写日志与缓存。
- **调性**：4096 点 Hann 窗 FFT（hop 512，长窗保证低音区一个半音内不串类）→ 仅取局部峰值（80–2500 Hz、幅度 > 帧峰值 5%）→ 抛物线插值频率 → 半音内线性分配到 12 维 chroma → 与 12 个旋转的 Krumhansl-Kessler 大调/小调轮廓做 Pearson 相关，取最大者。
- **缓存**：结果写入音频同目录 `<音频文件名>.analysis.txt`（`version/size/bpm/bpmInt/tonic/minor`）；`size` 与当前音频文件不一致即失效重算；`Runtime::ClearCache` 会连同缓存目录一起清掉。「重新分析」强制跳过缓存。
- **异步**：解析成功后自动在后台线程分析；UI 用 `beatToken` 丢弃过期结果，`Destroy` 时置取消标志并 join 线程。分析期间不阻塞界面，也不影响解析/拖拽流程。
- **写 BPM**：VST3 没有写入宿主 tempo 的接口（`ProcessContext::tempo` 只读），因此「复制 BPM」把 1 位小数的 BPM 文本以 `CF_UNICODETEXT` 写入剪贴板，界面提示用户在 FL Studio 速度显示处双击后 Ctrl+V 粘贴。**不模拟宿主窗口/键鼠**，与 ADR 0004 及既有「不模拟宿主窗口操作」原则一致。
- **界面**：顶栏页签（解析 / 节拍）切换页面；节拍页布局与交互规范见 `docs/frontend-design.md` 4.8 / 7.5。

## 后果

- 半速/倍速歧义无法从音频本身彻底消除（先验 + 折叠只保证结果落在 85–185），界面明确提示「本地 DSP 估计，半速/倍速可能有两种解读，请与曲目核对」。
- 需要 Windows Media Foundation 组件（Windows N 版需安装 Media Feature Pack）；缺失时解码失败会以中文横幅/状态行提示，不影响其它功能。
- 一首 4 分钟曲目首次分析约 0.5–2 秒（缓存命中时瞬时），CPU 峰值发生在后台线程。
- 若日后要支持「一键改宿主 BPM」，只能依赖宿主专有自动化，需另行决策。
