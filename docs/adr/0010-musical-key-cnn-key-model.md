# 调性模型换为 MusicalKeyCNN（keynet.onnx）与模型指纹缓存

<!-- status: accepted (supersedes the S-KEY part of 0008) -->

> 状态：**已被 ADR 0015 取代**（调性模型由 MusicalKeyCNN `keynet.onnx` 换为 drone-v2 `drone-v2.onnx`，旁挂缓存 `version=7`，随包许可 7 个文件；以下内容为历史记录）。
>
> 原状态：已接受。部分取代 ADR 0008：BPM 继续用 Beat This! small0（MIT），调性从 S-KEY（权重仅限非商业研究）换成 MusicalKeyCNN 的 ONNX 导出 `keynet.onnx`（MIT 声明，随包与商业再分发均允许）；随之解码采样率改为 44100 Hz（Beat This! 与 DSP 回退取偶样本 2:1 下采样到 22050 Hz）、旁挂缓存升级为 `version=4` 并新增 `models=<模型指纹>` 强制校验、随包许可文件增至 8 个、旧 S-KEY 资产在构建与引导时自动清理。后续 #25 修复 BPM 周期估计（正激活自相关 + 内点相位最小二乘）并把 Beat This! 与 DSP 回退共用的 22050 Hz 输入改为 65-tap Blackman-sinc 抗混叠 2:1 抽取（约 10.36 kHz 截止、10–11 kHz 过渡带滚降以抑制混叠），旁挂缓存随之升级为 `version=5`。

ADR 0008 的调性模型 S-KEY 权重仅限非商业研究，导致默认构建无法公开/商业分发。本 ADR 记录 issue #21 的选型过程、MusicalKeyCNN 的落地方式、实测评估与残余风险。

## 选型过程

候选要求：本地推理（不联网）、有可公开再分发的模型权重、可从 C++ 通过 ONNX Runtime 加载、体积可接受。调研与许可原文快照保存在 `.toolchain/licenses/evidence/`（`PROVENANCE.txt` 记录仓库、文件、commit pin 与保存名，随 `.toolchain/` 不入库）。

| 候选 | 许可结论 | 结果 |
|---|---|---|
| **MusicalKeyCNN**（`a1ex90/MusicalKeyCNN`；`padenot/musical-key-cnn-rs` 导出 `keynet.onnx`） | 上游仓库与导出仓库均为 MIT，作者以 MIT 发布模型权重，未对权重附加额外限制（训练数据 caveat 见下） | **选用** |
| S-KEY（Deezer；原 ADR 0008 方案） | 上游 README 明确 MIT 不适用于模型权重，权重仅限非商业研究（`deezer-skey-README.md`） | 淘汰，退出随包分发 |
| keysh（`dmckean44/keysh`） | 权重 CC BY-NC-SA 4.0（`keysh-MODEL_CARD.md`、`keysh-LICENSE.txt`） | 淘汰 |
| madmom 调性模型（CPJKU） | 代码 BSD 风格、模型权重 CC BY-NC-SA 4.0（`madmom-LICENSE.txt`、`madmom-models-LICENSE.txt`） | 淘汰 |
| libkeyfinder（mixxxdj） | GPL-3.0（`libkeyfinder-LICENSE.txt`） | 淘汰 |
| Essentia（MTG） | AGPL-3.0 | 淘汰 |
| Beat This! final0（BPM，MIT） | MIT，但模型 83 MB | 体积排除；BPM 继续用 small0（10.5 MB，MIT） |

**训练数据说明**：MusicalKeyCNN 用 GiantSteps MTG Key Dataset 与 Beatport EDM Key Dataset（Zenodo `1101082`；数据集标注 CC BY-SA 4.0，音频为 Beatport 试听片段）训练。上游模型仓库以 MIT 发布 checkpoints 且未对权重附加限制，但训练数据标注的许可可能被主张对派生权重附加条件——这与 Beat This! 的残余不确定性同类（ADR 0008 已记录其训练数据含版权/CC 素材）。本仓库按模型作者的 MIT 声明归类为「允许公开与商业再分发」（`redistribution: 'allowed'`、`commercialUse: true`），并在本文与 README 显式披露该 caveat；需要绝对法律确定性的分发方可联系模型作者确认或自行移除该模型（见「后果」）。

## 决策

- **BPM：Beat This! small0**（不变；`beat_this_small0.onnx`，10,555,642 B，sha256 `53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a`，HuggingFace `nilsbc/beat-this-onnx` rev `0d66b58ee1b3b42ec5e82334949626295f3ed82b`）。
- **调性：MusicalKeyCNN**：`keynet.onnx`，1,852,765 B，sha256 `68a2688c211486e3ec71f353bc5d6d8185a4e3450b2823326fc55233497ac3f7`，来自 `padenot/musical-key-cnn-rs` rev `013a12ef729cf824a8ba553015257b8181a0685f`；许可文本固定为 `a1ex90/MusicalKeyCNN` rev `61d8fc170f262410f66a12057adffc5aceea0b2c` 的 LICENSE（MIT）、`musical-key-cnn-rs` 的 LICENSE（MIT）与底层 rosa CQT 的 LICENSE（MIT）。
  - 模型契约：输入 `spectrogram` `[1, 1, 105, T]`（105-bin log-magnitude CQT），输出 `logits` `[1, 24]`；取 argmax。
  - 类别映射（Camelot 轮盘，来自上游训练代码的 `CAMELOT_MAPPING`）：类 0–11 为小调（1A..12A：G#/Ab、D#/Eb、A#/Bb、F、C、G、D、A、E、B、F#、C# 小调），类 12–23 为大调（1B..12B：B、F#、Db、Ab、Eb、Bb、F、C、G、D、A、E 大调）；映射表 `kKeyTonic` / `kKeyMinor` 在 `src/plugin/net/keymodel.cpp`。
  - 输入要求：44100 Hz 单声道、≥ 3.0 s、≤ 240 s、峰值不能过静、输出必须全为有限值，否则返回错误并由分析层回退 DSP；取消每 8 帧检查一次，推理失败/取消会终止。
- **CQT 前端（自研，无 Python 运行时）**：按 `musical-key-cnn-rs` / rosa / librosa 参考实现移植的 105-bin 对数幅度 CQT：44100 Hz、hop 8820（5 帧/秒）、24 bins/oct、fmin 65 Hz、多速率抽取（127-tap Blackman-Harris 2:1）、`log1p` 刻度（与上游 `CQTTransform` 一致）。测试缝 `KeyModel::ComputeLogCqt` 暴露矩阵；`nettest keycqt <wav> [dump.bin]` 可导出 `CQT1` 网格供离线比对。
- **数值对齐**：CQT 探针最大误差 3.7e-5、logits 最大差 1e-6、argmax 一致（固定进 `nettest selftest` 的 `CmdKeyParityTest`，参考 fixture 含帧数 11、探针值、均值/L2、24 维 logits 与 argmax）；与 librosa 参考在 3 个合成 WAV 全网格对照 `max_abs ≈ 1.04e-4`、cosine ≈ 1.0、logits 差 `~1e-5`（差异来自解码/重采样与浮点舍入）。
- **解码与采样率**：`analysis.cpp` 固定解码到 44100 Hz（`kSampleRate = 44100`）；Key 模型直接用 44.1k 原样；Beat This! 与 DSP 回退用 65-tap Blackman-sinc 抗混叠低通（截止 0.235 ≈ 10.36 kHz）后 2:1 抽取到 `kBeatRate = 22050`（v4 原为偶样本直抽，高频混叠会造出假拍点，见 #25）。
- **模型指纹与缓存**：`kModelFingerprint = "beat-this-small0+musical-key-cnn-keynet"`（必须与 `scripts/bundle-assets.mjs` 的 `MODEL_FINGERPRINT` 一致，`build --self-test` 核对）；旁挂缓存 `<音频文件名>.analysis.txt` 现为 `kCacheVersion = 5`（v4 起加入模型指纹；v5 为改进 BPM 周期估计与抗混叠抽取后的缓存版本，强制旧 v4 缓存失效重算），格式固定 `version=5 / source=model / models=<指纹> / size=<字节>` + `bpm/bpmInt/tonic/minor`。`LoadCache` 对字段做严格校验：缺失、重复、NUL 后缀、版本不符、`models` 不相等、尺寸不符、非有限/越界数值一律视为未命中并重算；只有 BPM 与调性都来自模型时才写入缓存，DSP 回退结果不写。
- **回退**：`onnxruntime.dll` / 任一模型缺失、音频过短（< 3 s 或 < 8 CQT 帧）、过静、输出尺寸异常/非有限或取消时，BPM 与调性**各自独立**回退到 ADR 0007 的 DSP 估计（Beat 失败不影响 Key，反之亦然）。
- **资产与许可**：`scripts/bundle-assets.mjs` 单一声明 8 个随包文件（2 模型 + ONNX Runtime DLL + ORT LICENSE/ThirdPartyNotices、VST3 SDK LICENSE、Beat This! LICENSE、MusicalKeyCNN 三个许可/来源文件），开发 bundle 内位置为 `Contents/Resources/{beat_this_small0.onnx,keynet.onnx}`、`Contents/x86_64-win/onnxruntime.dll`、`Contents/Resources/licenses/`（**安装版经 ADR 0013 的 Inno Setup 安装器安装后**：模型、`onnxruntime.dll` 与许可目录仍同在 bundle 内的 `Contents\Resources` / `Contents\x86_64-win` 位置，整个 `Netmusic.vst3` 自包含；插件按 `FindModel` 顺序命中 `<module>\..\Resources` 自动加载，ADR 0012 的并列 `<安装目录>\model\` 已退役）。清单声明 `OBSOLETE_BUNDLE_FILES`（旧 `Contents/Resources/skey.onnx` 与 `licenses/skey-weights-NOTICE.txt`）与 `OBSOLETE_TEST_FILES`（`build/models/skey.onnx`），每次构建从 dist/build 清除残留；`scripts/notices/skey-weights-NOTICE.txt` 已从仓库删除。`--commercial`（或 `NETMUSIC_COMMERCIAL_BUILD=1`）保留为通用过滤机制（按 `redistribution`/`nonCommercialOnly` 过滤与清理），当前清单下所有资产均允许商业使用，因此默认构建与 `--commercial` 构建内容一致。
- **引导脚本**：`scripts/bootstrap-toolchain.mjs` 固定 URL + sha256 下载两个模型与 5 个许可快照（含 `musical-key-cnn-rs-SOURCE.md`）；`LEGACY_MODEL_FILES = ['skey.onnx']` 在安装时删除旧模型；`--self-test` 扩展至模型/许可 manifest 断言（159 项）。
- **界面与日志**：布局、交互、日志字段与 ADR 0008 一致（`event=analysis ok=1 bpm=.. bpmInt=.. tonic=.. minor=.. cached=.. key=..`），节拍页文案不变。

## 本机评测

方法：合成集 48 个 12 s 片段 = 24 调 × 2 风格/速度（每调一个大调 + 一个小调；风格 0 为和弦垫 + 鼓，风格 1 为更柔和的 pop 走向；速度 78–128 BPM），用 `build\nettest.exe analyze <wav> --force` 在真实模型目录与空模型目录（强制 DSP）各跑一次；S-KEY 基线仅用留存于 scratch 的 `skey.onnx`（sha256 `5113c137…530fc`）以 Python ORT 运行，不随包。评测脚本与结果仅留在会话 scratch，不入库。

| 指标（48 曲） | Beat This!+fold | DSP |
|---|---|---|
| BPM ±0.5 / ±1.0 | 41/48 / 42/48 | 48/48 / 48/48 |
| 半/倍速错误 | 0 | 0 |
| BPM MAE | 3.15 BPM | 0.11 BPM |

| 调性（48 曲） | MusicalKeyCNN | S-KEY（基线） | DSP |
|---|---|---|---|
| 全对（tonic+大小调） | 47/48（97.9%） | 48/48 | 48/48 |
| 五度关系错 / 其它错 | 1 / 0 | 0 / 0 | 0 / 0 |
| 大调 / 小调 | 24/24 / 23/24 | 24/24 / 24/24 | 24/24 / 24/24 |

特殊样本（模型路径）：+35c 与 −30c 调音均判对；70 BPM → 139.99（fold 后 140，对）、190 BPM → 95.05（fold 后 95，对）；0.55 噪声叠加的弱调性仍判对；纯噪声无真值，模型与 DSP 都会给出任意结果（无置信度拒识门限，见局限）。两首真实缓存曲（复制到 scratch 评测，未改动 `.runtime/cache`）：blue-sky 模型 A 小调 / 96.62 BPM，DSP G 大调 / 95.17 BPM，S-KEY A 大调；omohide 模型 G 小调 / 156.49 BPM，DSP D 小调 / 156.14 BPM，S-KEY G 大调（无真值，仅记录模型间差异）。

耗时与内存（本机）：Key 前端 `keycqt` 30 s 156 ms、240 s 1078 ms；`analyze` 模型路径 30 s ≈1.7–1.8 s、240 s ≈5.6–5.7 s、真实曲 ≈6.2 s，DSP 0.31 s / 2.0 s / 2.4 s。峰值工作集：`keycqt` 21.6 MB@30 s、83.8 MB@240 s；`analyze` 模型路径 ≈1.38–1.45 GB（由 Beat This! 推理/arena 主导，beat-only 30 s 也 1376 MB，属既有行为，调性前端仅小增量）；DSP 24.5 / 104.4 / 117 MB。取消：`t08-cancel-key-ms=469`（ORT RunOptions watcher 终止推理）、`t08-cancel-key-cqt-ms=0`（< 15 ms 计时分辨率），阈值 <2000 ms。12 线程并发首用/重复分析结果一致且 ORT 环境只建一次。

## 许可与体积

| 随包文件 | 大小 | 许可 | 商业再分发 |
|---|---|---|---|
| `onnxruntime.dll` | 12.4 MB（11.84 MiB） | MIT（附 LICENSE + ThirdPartyNotices） | 允许 |
| `beat_this_small0.onnx` | 10.5 MB（10.07 MiB） | MIT | 允许 |
| `keynet.onnx` | 1.77 MiB | MIT（作者声明；见训练数据 caveat） | 允许 |
| `Contents/Resources/licenses/*`（8 个文件） | 小 | ORT / VST3 SDK / Beat This! / MusicalKeyCNN / cnn-rs / rosa / SOURCE.md | 随附 |

bundle 约 24.2 MiB（旧方案约 23 MB，`skey.onnx` 0.34 MB 被 `keynet.onnx` 1.77 MiB 取代）。`.toolchain/licenses/evidence/` 的快照仅作选型留证，不进入 manifest、不随包分发。

## 后果与已知局限

- 调性模型没有置信度拒识门限（输出恒为 argmax）：纯噪声/无调性音频会得到任意调性；未加低置信度回退，以免误伤弱调性正常曲目。
- 合成评测集偏易（周期性和弦 + 鼓，DSP 也 48/48），不能代表真实音乐准确率；真实分布下的表现以论文基准与后续真实曲目抽查为准。MusicalKeyCNN 的训练集以 EDM/pop 为主，对其它风格可能偏差更大。
- Beat This! 的推理峰值内存（~1.4 GB）与 240 s 约 5.6 s 耗时是既有特性，本次未改动；调性前端新增耗时 ≤1.1 s（240 s 音频）与 ≤84 MB。
- 训练数据许可的残余不确定性（见「选型过程」）需在公开发布说明中保留；若未来要求零不确定性，可移除 `keynet.onnx`（调性自动回退 DSP）或取得作者书面确认。
- 旧缓存（`version=2/3` 或 `models` 缺失/不匹配）会自动重算，无需手动清理；DSP 回退结果仍不写缓存。

## 对 #20（Release 打包）的输入

- 资产清单与哈希集中在 `scripts/bundle-assets.mjs`（`id/modelId/role/name/source/sourceUrl/sourceRevision/sha256/size/bundleTarget/testTarget/redistribution/commercialUse/licenseLabel/licenseFiles`）与 `scripts/bootstrap-toolchain.mjs`（下载 URL + sha256），可直接用于发布页/第三方声明与打包校验。
- 随包许可文件 8 个：`onnxruntime-LICENSE.txt`、`onnxruntime-ThirdPartyNotices.txt`、`vst3sdk-LICENSE.txt`、`beat-this-LICENSE.txt`、`musical-key-cnn-LICENSE.txt`、`musical-key-cnn-rs-LICENSE.txt`、`musical-key-cnn-rs-LICENSE-ROSA.txt`、`musical-key-cnn-rs-SOURCE.md`。
- 模型哈希：`beat_this_small0.onnx` `53fda6e9…8a0d9a`（10,555,642 B）、`keynet.onnx` `68a2688c…7ac3f7`（1,852,765 B）、`onnxruntime.dll` `579b6364…11559`。
- 发布说明需提及：调性模型已换为 MusicalKeyCNN（MIT 声明），旧 S-KEY 不再分发；旧分析缓存自动失效重算；资产体积约 24.2 MiB。
