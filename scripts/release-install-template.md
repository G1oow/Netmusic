# Netmusic {{VERSION}} 安装与使用说明

{{MODE_NOTICE}}
本发行包是单一安装程序 `{{SETUP_NAME}}`（**Inno Setup 6 简体中文安装向导**）：运行向导即可把插件装进你选择的目录，**无需解压、也无需手动复制文件**。

## 包内容与安装后布局
- `{{SETUP_NAME}}`：唯一的发行文件（安装向导，内含插件、运行库、模型与许可；安装完成后可删除）。
- `{{SETUP_NAME}}.sha256`：校验文件（格式 `<sha256>  <文件名>`）。

安装向导把文件装进「**直接包含 `Netmusic.vst3` 文件夹的那个目录**」（下称 `<安装目录>`，即 Inno Setup 的 `{app}`）。图形界面启动时可选两种安装模式，默认目录是标准 VST3 目录下的 `Netmusic` 子目录（末级目录名即 `Netmusic`）：

| 安装模式 | 默认安装目录 |
|---|---|
| 为所有用户安装（管理员，默认） | `C:\Program Files\Common Files\VST3\Netmusic` |
| 仅当前用户安装（无需管理员权限） | `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` |

上述默认目录针对全新安装（或此前未记住安装目录的情况）：升级已装过本插件的用户时，Inno Setup 会沿用上次的安装目录（`UsePreviousAppDir=yes`），不会强制搬到新默认目录。

随后的向导页可点「浏览…」或直接输入自定义目录。安装完成后的目录结构：

{{BUNDLE_FILES}}

- `Netmusic.vst3\`：VST3 插件 bundle（Windows x64），**完全自包含**——插件二进制、`onnxruntime.dll`、模型与许可全在里面，请保持 `Contents\` 的完整结构。
- `Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3`：插件二进制；同目录的 `onnxruntime.dll` 为 ONNX Runtime 运行库（插件运行时从同目录加载）。
- `Netmusic.vst3\Contents\Resources\`：本地分析模型（`beat_this_small0.onnx`、`keynet.onnx` 等）。安装器会自动放好，**没有单独的模型目录选项或额外确认步骤**；插件启动后自动从 bundle 内的 `Contents\Resources\` 加载模型（不再有外置的 `model` 目录）。
- `Netmusic.vst3\Contents\Resources\licenses\`：第三方许可与来源原文。
- `INSTALL.md`：本说明。
- `unins000.exe`（配套 `unins000.dat`）：**Inno Setup 生成的卸载程序**；安装时还会在 Windows「设置 → 应用 → 安装的应用」（控制面板「程序和功能」）登记卸载项 `Netmusic VST3 插件`。

## 系统要求
- Windows 10 及以上 x64（FL Studio 25/26 等 VST3 宿主）。
- 无需 WebView2 Runtime；FLAC/MP3 解码使用系统自带 Media Foundation（Windows N 版需安装 Media Feature Pack）。
- 模型推理使用 bundle 内自带的 `onnxruntime.dll` 与 `Netmusic.vst3\Contents\Resources\` 里的模型文件，无需联网、无需安装 Python 或其它运行库。

## 安装（Inno Setup 中文向导）
### 图形界面
1. 双击 `{{SETUP_NAME}}`。
2. 在「安装模式」对话框选择「**为所有用户安装（管理员）**」（默认目录 `C:\Program Files\Common Files\VST3\Netmusic`）或「**仅当前用户安装**」（默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，无需管理员权限）。
3. 在「选择目标位置」页确认安装目录，或点「浏览…」/直接输入自定义目录（该目录将直接包含 `Netmusic.vst3` 文件夹）。
4. 「安装前说明」页可查看安装布局、运行数据目录、未签名提示；点「安装」开始。
5. 安装完成后按下方「FL Studio 加载设置」加载插件。

### 命令行静默安装
```powershell
# 管理员默认目录（在管理员终端运行）：装到 C:\Program Files\Common Files\VST3\Netmusic
.\{{SETUP_NAME}} /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS

# 当前用户免管理员默认目录：装到 %LOCALAPPDATA%\Programs\Common\VST3\Netmusic
.\{{SETUP_NAME}} /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER

# 自定义目录（示例：当前用户安装到 D:\VST3）
# 安装后为 D:\VST3\Netmusic.vst3\... 与 D:\VST3\INSTALL.md
.\{{SETUP_NAME}} /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /DIR="D:\VST3"
```
- `/DIR=` 指定的是**直接包含 `Netmusic.vst3` 文件夹的那个目录**（Inno 的 `{app}`，不要把 `\Netmusic.vst3` 写进 `/DIR=`）；`/DIR=` 给出的目录原样作为安装目录使用，不会再追加 `Netmusic` 子目录。
- 建议安装前先关闭 FL Studio：安装器会尝试自动关闭占用文件的程序（`CloseApplications=yes`），安装完成后**不会**自动重启宿主（`RestartApplications=no`）。
- 安装包完整性由 Inno Setup 自身校验：安装程序被修改或损坏时会报错退出，不会写入半截文件。
- 运行数据始终写入 `%LOCALAPPDATA%\NetmusicVST`，安装目录保持纯净，不会产生 `config.json`、`cache\` 或 `logs\`。

## FL Studio 加载设置
1. **装在默认管理员目录 `C:\Program Files\Common Files\VST3\Netmusic`**：它在 FL Studio 默认扫描的标准 VST3 目录 `C:\Program Files\Common Files\VST3` 之下，通常只需 `Options → Manage plugins → Plugin Manager` 点「Find more plugins」（重新扫描），即可在列表中找到 `Netmusic`（Audio Module Class / Fx）；若重扫后仍未出现，按第 2 步把 `C:\Program Files\Common Files\VST3\Netmusic` 加为自定义搜索路径。
2. **装在默认免管理员目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` 或自定义目录（例如 `D:\VST3`）**：在 Plugin Manager 用 `Add path` 添加**直接包含 `Netmusic.vst3` 文件夹的那个目录**（不要加内层 `Contents\...`）。
3. 新添加的搜索路径在 FL 里默认被当作 VST2（注册表 `plugclass=0`，只扫描 `.dll`）；若该自定义路径扫描不到 VST3，请把注册表 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7` 并设 `selected=1`，然后再点「Find more plugins」重新扫描。
4. 重新扫描后在插件列表中找到 `Netmusic`（Audio Module Class / Fx）加载。
5. **不要只把 `Contents\x86_64-win\Netmusic.vst3` 单文件拷走**：整个 `Netmusic.vst3` bundle 是自包含的（插件 + `onnxruntime.dll` + 模型 + 许可），只拷单文件会同时缺运行库与模型，插件会退化成内置 DSP 估计。
6. 高级用法：设置环境变量 `NETMUSIC_MODELS_DIR` 可显式指定模型目录，设置后**独占**生效，不再回退 bundle 内的模型。插件同时仍兼容旧版嵌套在 `<安装目录>\model` 下的模型目录作为后备（新的 Inno Setup 安装不会创建它，也不再往那里写文件）。

## 卸载
- 优先在 Windows「应用和功能」卸载列表（设置 → 应用 → 安装的应用，或控制面板「程序和功能」）里找到 `Netmusic VST3 插件`，点卸载。
- 也可运行 `<安装目录>\unins000.exe`，或静默卸载：
  `"<InstallDir>\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART`
- 卸载由 Inno Setup 完成：只移除安装时写入的文件，并删除因此变空的目录；**不会删除你后来放进安装目录的自有文件**（包括你自己放进 `Contents\Resources` 的模型），也**不会删除 `%LOCALAPPDATA%\NetmusicVST`** 中的配置（含明文登录态）与缓存。如需清理登录态与缓存，可手动删除该数据目录，或在插件设置抽屉中点「清理缓存」。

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
- **安装版（由 `{{SETUP_NAME}}` 安装的插件）**：数据固定保存在 `%LOCALAPPDATA%\NetmusicVST`：
  - `config.json`：登录态（明文）、音质、字体、缩放；
  - `cache\<songId>\...`：下载的音频、`.meta.txt` 元数据与 `.analysis.txt` 分析旁挂缓存；
  - `logs\plugin.log`：编辑器诊断日志。
  即使 `<安装目录>` 或其上级目录碰巧存在 `AGENTS.md` 等文件，也不会写入安装目录；插件安装目录保持纯净（不会在包内生成配置或缓存）。
- **仅在源码仓库的开发构建**（模块位于仓库 `dist\Netmusic.vst3\` 内）才使用仓库 `.runtime\` 目录。
- 环境变量 `NETMUSIC_DATA_DIR` 可覆盖数据目录（测试/高级用法；一般用户无需设置）。

## 音质档位、VIP 与试听限制
- 三个档位：无损 FLAC（优先，需黑胶 VIP）、320k MP3、128k MP3；始终保留网易云原格式，不转 WAV。
- 没有登录态或无黑胶 VIP 时会自动降级（如请求无损下发 320k MP3），界面会明确标注「降级音质」。
- VIP 曲目拿不到播放地址（`-110`）时请使用含黑胶 VIP 权益的登录态；服务端返回试听片段（`freeTrialInfo`）时插件直接拦截，不下载、不缓存、不冒充完整曲目。
- 扫码登录使用网易云旧版明文 `/api/login/qrcode/*` 通道；真机扫码若返回 `8821` / `-462` 风控提示，按界面中文说明处理。

## 模型与第三方许可
- 模型文件与许可都在插件 bundle 内：模型在 `Netmusic.vst3\Contents\Resources\`，许可与来源原文在 `Netmusic.vst3\Contents\Resources\licenses\`：
{{LICENSE_TABLE}}
- 模型说明：BPM 由 Beat This! small0（MIT，代码与权重）估计；调性由 MusicalKeyCNN 的 ONNX 导出 `keynet.onnx`（模型作者以 MIT 声明发布权重；训练数据含 GiantSteps MTG 与 Beatport EDM Key Dataset，数据集标注 CC BY-SA 4.0，存在残余许可不确定性）估计。两个模型均随包分发；模型缺失/损坏或输入异常（过短/过静/形状不符/输出非有限）时，BPM 与调性各自回退内置 DSP 估计；DSP 回退结果不写入旁挂缓存。
- 分析结果旁挂缓存带模型指纹与版本（`version=4`、`models=beat-this-small0+musical-key-cnn-keynet`），模型或插件更新后旧缓存自动失效重算。

## 使用边界与版权
- 本插件仅用于个人学习与合法范围内的音乐分析/制作辅助；请遵守网易云音乐服务条款与音频版权规定，不要用于批量下载、传播或商业再分发受版权保护的音频。
- 本项目仓库**未声明开源许可证**（无 LICENSE 文件），项目自身代码默认保留所有权利（All rights reserved）；第三方组件、模型与 SDK 分别遵循 `Netmusic.vst3\Contents\Resources\licenses\` 中的各自许可。{{MODE_EXTRA}}

## 未签名与安全软件
- 当前发布的**安装程序 `{{SETUP_NAME}}` 与插件 `Netmusic.vst3` 均未做代码签名**，Windows SmartScreen 或杀毒软件可能提示「未知发布者」；请核对同名 `.sha256` 校验值，并仅从官方发布页下载。

## 校验下载包
发布页提供同名 `.sha256` 文件（格式 `<sha256>  <文件名>`）。在 PowerShell 中校验：
```powershell
Get-FileHash .\{{SETUP_NAME}} -Algorithm SHA256
Get-Content .\{{SETUP_NAME}}.sha256
```
两者哈希应完全一致（不区分大小写）。

- 版本：{{VERSION}}
- 发布页：https://github.com/G1oow/Netmusic/releases
