# Netmusic {{VERSION}} 安装与使用说明

{{MODE_NOTICE}}
## 包内容
- `Netmusic.vst3/`：VST3 插件 bundle（Windows x64）
{{BUNDLE_FILES}}
- `INSTALL.md`：本说明

## 系统要求
- Windows 10 及以上 x64（FL Studio 25/26 等 VST3 宿主）。
- 无需 WebView2 Runtime；FLAC/MP3 解码使用系统自带 Media Foundation（Windows N 版需安装 Media Feature Pack）。
- 模型推理使用包内自带的 `onnxruntime.dll` 与模型文件，无需联网、无需安装 Python 或其它运行库。

## 安装到宿主
1. **必须整体复制外层 `Netmusic.vst3` 文件夹**（保留 `Contents/` 完整目录结构）到以下任一位置：
   - `C:\Program Files\Common Files\VST3\Netmusic.vst3`（需管理员权限）；或
   - FL Studio 自定义 VST3 搜索路径（例如把解压出的 `Netmusic.vst3` 文件夹放到你的 VST3 目录）。
   **不要只复制内层 `Contents\x86_64-win\Netmusic.vst3` 单个文件**——同目录的 `onnxruntime.dll` 与 `Contents\Resources\` 中的模型/许可文件必须随包存在，否则会退化为内置 DSP 估计或缺少许可文件。
2. FL Studio：`Options → Manage plugins → Plugin Manager → Add path` 添加搜索路径后，**必须把该路径登记为 VST3 类型**：新添加的条目默认被当作 VST2（注册表 `plugclass=0`，只扫描 `.dll`），请将注册表
   `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7` 并设 `selected=1`，然后重新扫描（Find more plugins）。
3. 重新扫描后在插件列表中找到 `Netmusic`（Audio Module Class / Fx）加载。

## 使用
- 顶栏两个页签：**解析** 与 **节拍**；右上角「设置」打开设置抽屉。
- **解析**：粘贴网易云音乐分享链接（`music.163.com/song?id=`、`/m/song?id=`、短链、纯数字编号等），按 Enter 或点「解析」。解析后自动在后台下载音频（FLAC / 320k MP3 / 128k MP3，保留原格式）并开始本地节拍分析。
- **拖入宿主 / 单击复制**：在「拖拽区」按住拖拽可把缓存音频直接拖进 FL Studio（`CF_HDROP`）；单击则复制该音频文件到剪贴板，可在 FL 轨道 `Ctrl+V` 粘贴。两条路径只允许使用数据目录 `cache\` 下的文件。
- **节拍页**：显示本地模型估计的 BPM（1 位小数）与调性（如 `C 大调`、`F# 小调`）。「复制 BPM」把 1 位小数 BPM 文本写入剪贴板，再到 FL Studio 速度显示处双击 → `Ctrl+V` → 回车；VST3 没有写入宿主 tempo 的接口，插件不做宿主窗口自动化。「重新分析」跳过旁挂缓存强制重算。
- **设置抽屉**：音质档位（无损 FLAC（优先，需黑胶 VIP）/ 320k MP3 / 128k MP3）、界面字体、窗口缩放（80%–150%，步进 10%）、显示当前运行时数据目录、保存设置与「清理缓存」（只删除 `cache/`，保留 `config.json`）。

## 登录态：扫码登录与粘贴 Cookie
- **扫码登录**：设置抽屉「01 登录态 Cookie」右侧点击「扫码登录」，用网易云音乐 App 扫描二维码并在手机上确认；803 成功后自动写入登录态并刷新界面。若触发网易云风控（提示 `8821` 或 `-462`），按界面中文指引点击「改用粘贴 Cookie」或「刷新二维码」重试。
- **粘贴 Cookie**：可直接粘贴完整 Cookie、`MUSIC_U=...` 或裸 token，保存后生效。
- **安全提示：`config.json` 以明文保存 `MUSIC_U` / `__csrf`**，本机任何能读取该文件的进程或备份都能看到登录态；请不要分享数据目录或配置文件，也不要在公共电脑上保存登录态。插件日志不记录 Cookie 值。

## 运行时数据目录与日志
- **安装/分发版本（本 zip 解压后的插件）**：数据固定保存在 `%LOCALAPPDATA%\NetmusicVST`：
  - `config.json`：登录态（明文）、音质、字体、缩放；
  - `cache\<songId>\...`：下载的音频、`.meta.txt` 元数据与 `.analysis.txt` 分析旁挂缓存；
  - `logs\plugin.log`：编辑器诊断日志。
  即使解压目录的上级目录碰巧存在 `AGENTS.md` 等文件，也不会写入该目录；插件 bundle 安装目录保持纯净（不会在包内生成配置或缓存）。
- **仅在源码仓库的开发构建**（模块位于仓库 `dist\Netmusic.vst3\` 内）才使用仓库 `.runtime\` 目录。
- 环境变量 `NETMUSIC_DATA_DIR` 可覆盖数据目录（测试/高级用法；一般用户无需设置）。

## 音质档位、VIP 与试听限制
- 三个档位：无损 FLAC（优先，需黑胶 VIP）、320k MP3、128k MP3；始终保留网易云原格式，不转 WAV。
- 没有登录态或无黑胶 VIP 时会自动降级（如请求无损下发 320k MP3），界面会明确标注「降级音质」。
- VIP 曲目拿不到播放地址（`-110`）时请使用含黑胶 VIP 权益的登录态；服务端返回试听片段（`freeTrialInfo`）时插件直接拦截，不下载、不缓存、不冒充完整曲目。
- 扫码登录使用网易云旧版明文 `/api/login/qrcode/*` 通道；真机扫码若返回 `8821` / `-462` 风控提示，按界面中文说明处理。

## 模型与第三方许可
本包随附的运行时与模型（许可/来源原文位于 `Contents\Resources\licenses\`）：
{{LICENSE_TABLE}}
- 模型说明：BPM 由 Beat This! small0（MIT，代码与权重）估计；调性由 MusicalKeyCNN 的 ONNX 导出 `keynet.onnx`（模型作者以 MIT 声明发布权重；训练数据含 GiantSteps MTG 与 Beatport EDM Key Dataset，数据集标注 CC BY-SA 4.0，存在残余许可不确定性）估计。两个模型均随包分发；模型缺失/损坏或输入异常（过短/过静/形状不符/输出非有限）时，BPM 与调性各自回退内置 DSP 估计。
- 分析结果旁挂缓存带模型指纹与版本（`version=4`、`models=beat-this-small0+musical-key-cnn-keynet`），模型或插件更新后旧缓存自动失效重算。

## 使用边界与版权
- 本插件仅用于个人学习与合法范围内的音乐分析/制作辅助；请遵守网易云音乐服务条款与音频版权规定，不要用于批量下载、传播或商业再分发受版权保护的音频。
- 本项目仓库未声明开源许可证（无 LICENSE 文件），项目自身代码默认保留所有权利（All rights reserved）；第三方组件、模型与 SDK 分别遵循 `Contents\Resources\licenses\` 中的各自许可。{{MODE_EXTRA}}

## 未签名与安全软件
- 当前发布的 `Netmusic.vst3` 二进制**未做代码签名**，Windows SmartScreen 或杀毒软件可能提示未知发布者；请核对下载包的 SHA256 校验值，并仅从官方发布页下载。

## 校验下载包
发布页提供同名 `.sha256` 文件（格式 `<sha256>  <文件名>`）。在 PowerShell 中校验：
```powershell
Get-FileHash .\{{ZIP_NAME}} -Algorithm SHA256
Get-Content .\{{ZIP_NAME}}.sha256
```
两者哈希应完全一致（不区分大小写）。

- 版本：{{VERSION}}
- 发布页：https://github.com/G1oow/Netmusic/releases
