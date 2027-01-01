# Netmusic {{VERSION}} 安装与使用说明

{{MODE_NOTICE}}
本发行包是单一安装程序 `{{SETUP_NAME}}`：内部自带压缩负载，运行后解包安装到你选择的目录，**无需解压 zip**、也无需手动复制文件。

## 包内容与安装后布局
- `{{SETUP_NAME}}`：唯一的发行文件（安装程序，内含插件、运行库、模型与许可；安装完成后可删除）。
- `{{SETUP_NAME}}.sha256`：校验文件（格式 `<sha256>  <文件名>`）。

安装程序会把文件安装到 `<安装目录>`（图形界面默认 `%LOCALAPPDATA%\Programs\Netmusic`，可在界面中浏览或输入自定义目录）。安装完成后的目录结构：

{{BUNDLE_FILES}}

- `Netmusic.vst3\`：VST3 插件 bundle（Windows x64），保持 `Contents\` 完整结构。
- `Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3`：插件二进制；同目录的 `onnxruntime.dll` 为 ONNX Runtime 运行库（插件运行时从同目录加载）。
- `Netmusic.vst3\Contents\Resources\licenses\`：第三方许可与来源原文。
- `model\`：本地分析模型目录（`beat_this_small0.onnx`、`keynet.onnx` 等），由安装程序**自动静默安装**到 `<安装目录>\model\`，没有单独的模型目录选项或额外确认步骤；插件启动后自动从 `<安装目录>\model\` 加载模型。
- `INSTALL.md`：本说明。
- `uninstall.exe`：卸载程序（安装时写入的 `setup.exe` 完整副本）。
- `.netmusic-install.json`：安装清单，记录已安装文件；卸载只删除清单内的文件。

## 系统要求
- Windows 10 及以上 x64（FL Studio 25/26 等 VST3 宿主）。
- 无需 WebView2 Runtime；FLAC/MP3 解码使用系统自带 Media Foundation（Windows N 版需安装 Media Feature Pack）。
- 模型推理使用随包自带的 `onnxruntime.dll` 与 `model\` 中的模型文件，无需联网、无需安装 Python 或其它运行库。

## 安装（setup.exe）
### 图形界面
1. 双击 `{{SETUP_NAME}}`。
2. 在界面中选择安装位置：默认 `%LOCALAPPDATA%\Programs\Netmusic`（当前用户目录，**无需管理员权限**），也可以点「浏览…」或直接输入其它目录。
3. 点「安装」。安装器把插件、`onnxruntime.dll`、许可文件解包到 `<安装目录>`，并**自动静默地把模型安装到 `<安装目录>\model\`**——没有单独的模型目录选项，无需额外确认或手动干预。
4. 安装完成后按下方「FL Studio 加载设置」把 `<安装目录>` 加入 FL 的 VST3 搜索路径。

### 命令行静默安装 / 卸载（脚本、批量部署）
```powershell
# 静默安装到自定义目录（也兼容 /VERYSILENT）
.\{{SETUP_NAME}} /SILENT /DIR="D:\VST3\Netmusic"

# 静默卸载（等价于运行 <安装目录>\uninstall.exe /SILENT）
.\{{SETUP_NAME}} /UNINSTALL /SILENT /DIR="D:\VST3\Netmusic"
```
- 如需安装到 `C:\Program Files\Common Files\VST3\...` 等系统保护目录，请**以管理员身份运行安装器**并确保目标目录可写；运行数据仍写入 `%LOCALAPPDATA%\NetmusicVST`，安装器绝不往安装目录写配置或缓存。
- 安装前请关闭已加载本插件的 FL Studio：插件文件被占用时安装器会提示关闭 FL 后重试，并自动回滚本次安装事务，不留半截文件。
- 安装过程带完整性校验（每个条目的大小与 SHA256）；安装包被修改或损坏时会报错退出，不会写入半截文件。

## FL Studio 加载设置
1. `Options → Manage plugins → Plugin Manager → Add path` 添加 `<安装目录>`（即包含 `Netmusic.vst3` 文件夹的那个目录）。
2. **必须把该路径登记为 VST3 类型**：FL 新添加的搜索路径默认被当作 VST2（注册表 `plugclass=0`，只扫描 `.dll`），请把注册表
   `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7` 并设 `selected=1`，然后重新扫描（Find more plugins）。
3. 重新扫描后在插件列表中找到 `Netmusic`（Audio Module Class / Fx）加载。
4. **模型与插件的相对位置**：模型安装在 `<安装目录>\model\`，与 `<安装目录>\Netmusic.vst3\` 同级，插件会自动从 `<安装目录>\model\` 加载。因此**推荐直接在 FL 添加 `<安装目录>` 作为搜索路径，不要只把内层 `Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3` 单文件拷走**——那样既缺少同目录的 `onnxruntime.dll`，又脱离 `model\`，会退化回内置 DSP 估计。
5. 高级用户可用环境变量 `NETMUSIC_MODELS_DIR` 显式指定模型目录：设置后**独占**生效，不再回退到安装目录 `model\` 或其它目录。手动免安装用户若自行复制开发 bundle（模型在 `Netmusic.vst3\Contents\Resources\`），插件也兼容查找 `Contents\Resources\`，但安装版模型统一在 `model\`。

## 卸载
- 直接运行 `<安装目录>\uninstall.exe`，或命令行 `".\{{SETUP_NAME}}" /UNINSTALL /SILENT /DIR="D:\VST3\Netmusic"`（`<安装目录>\uninstall.exe /SILENT` 等效）。
- 卸载只删除安装清单 `.netmusic-install.json` 记录的文件，再用非递归方式清理空目录：**不会删除你后来放进安装目录的其它文件**（含 `model\` 下你自备的模型），也**不会删除 `%LOCALAPPDATA%\NetmusicVST`** 中的配置与缓存。如需清理登录态与缓存，可手动删除该数据目录，或在插件设置抽屉中点「清理缓存」。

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
- **安装版（由 setup.exe 安装的插件）**：数据固定保存在 `%LOCALAPPDATA%\NetmusicVST`：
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
- 模型文件安装在 `<安装目录>\model\`；许可与来源原文位于 `Netmusic.vst3\Contents\Resources\licenses\`：
{{LICENSE_TABLE}}
- 模型说明：BPM 由 Beat This! small0（MIT，代码与权重）估计；调性由 MusicalKeyCNN 的 ONNX 导出 `keynet.onnx`（模型作者以 MIT 声明发布权重；训练数据含 GiantSteps MTG 与 Beatport EDM Key Dataset，数据集标注 CC BY-SA 4.0，存在残余许可不确定性）估计。两个模型均随包分发；模型缺失/损坏或输入异常（过短/过静/形状不符/输出非有限）时，BPM 与调性各自回退内置 DSP 估计；DSP 回退结果不写入旁挂缓存。
- 分析结果旁挂缓存带模型指纹与版本（`version=4`、`models=beat-this-small0+musical-key-cnn-keynet`），模型或插件更新后旧缓存自动失效重算。

## 使用边界与版权
- 本插件仅用于个人学习与合法范围内的音乐分析/制作辅助；请遵守网易云音乐服务条款与音频版权规定，不要用于批量下载、传播或商业再分发受版权保护的音频。
- 本项目仓库**未声明开源许可证**（无 LICENSE 文件），项目自身代码默认保留所有权利（All rights reserved）；第三方组件、模型与 SDK 分别遵循 `Netmusic.vst3\Contents\Resources\licenses\` 中的各自许可。{{MODE_EXTRA}}

## 未签名与安全软件
- 当前发布的**安装程序 `setup.exe` 与插件 `Netmusic.vst3` 均未做代码签名**，Windows SmartScreen 或杀毒软件可能提示「未知发布者」；请核对下载包的 SHA256 校验值，并仅从官方发布页下载。

## 校验下载包
发布页提供同名 `.sha256` 文件（格式 `<sha256>  <文件名>`）。在 PowerShell 中校验：
```powershell
Get-FileHash .\{{SETUP_NAME}} -Algorithm SHA256
Get-Content .\{{SETUP_NAME}}.sha256
```
两者哈希应完全一致（不区分大小写）。

- 版本：{{VERSION}}
- 发布页：https://github.com/G1oow/Netmusic/releases
