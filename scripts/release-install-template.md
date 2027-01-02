# Netmusic {{VERSION}} 安装与使用说明

{{MODE_NOTICE}}
本发行包是单一安装程序 `{{SETUP_NAME}}`（**NSIS 3 品牌安装向导**，简体中文暗色四步界面）：运行向导即可把插件装进你选择的目录，**无需解压、也无需手动复制文件**。

## 包内容与安装后布局
- `{{SETUP_NAME}}`：唯一的发行文件（安装向导，内含插件、运行库、模型与许可；安装完成后可删除）。
- `{{SETUP_NAME}}.sha256`：校验文件（格式 `<sha256>  <文件名>`）。

安装向导把文件装进「**直接包含 `Netmusic.vst3` 文件夹的那个目录**」（下称 `<安装目录>`，即安装器的 `$INSTDIR`）。图形界面启动时可选两种安装模式，默认目录是标准 VST3 目录下的 `Netmusic` 子目录（末级目录名即 `Netmusic`）：

| 安装模式 | 默认安装目录 |
|---|---|
| 为所有用户安装（需 UAC） | `C:\Program Files\Common Files\VST3\Netmusic` |
| 仅当前用户安装（免管理员，推荐） | `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` |

上述默认目录针对全新安装（或此前未记住安装目录的情况）：升级已装过本插件的用户时，安装器会沿用上次的安装目录与权限模式，不会强制搬到新默认目录；显式 `/DIR=` 优先于记忆目录。

图形界面是四步品牌向导：**01 安装方式**（上下两条模式条选择为所有用户或仅当前用户；公开版不显示安装前说明框，仅非商业研究包在本页底部显示可滚动的安装前说明）→ **02 目录与扫描**（确认/浏览安装目录，FL Studio 搜索路径自动登记与自动覆盖升级选项）→ **03 正在写入**（安装进度）→ **04 安装完成**（展示安装摘要，可勾选「完成后启动 FL Studio」或点顶栏 × 关闭不启动 FL）。

安装完成后的目录结构：

{{BUNDLE_FILES}}

- `Netmusic.vst3\`：VST3 插件 bundle（Windows x64），**完全自包含**——插件二进制、`onnxruntime.dll`、模型与许可全在里面，请保持 `Contents\` 的完整结构。
- `Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3`：插件二进制；同目录的 `onnxruntime.dll` 为 ONNX Runtime 运行库（插件运行时从同目录加载）。
- `Netmusic.vst3\Contents\Resources\`：本地分析模型（`beat_this_small0.onnx`、`drone-v2.onnx` 等）。安装器会自动放好，**没有单独的模型目录选项或额外确认步骤**；插件启动后自动从 bundle 内的 `Contents\Resources\` 加载模型（不再有外置的 `model` 目录）。
- `Netmusic.vst3\Contents\Resources\licenses\`：第三方许可与来源原文。
- `INSTALL.md`：本说明。
- `Uninstall.exe`：**NSIS 生成的卸载程序**；安装时还会在 Windows「设置 → 应用 → 安装的应用」（控制面板「程序和功能」/「应用和功能」）登记卸载项 `Netmusic VST3 插件`，并在开始菜单创建 `Netmusic\卸载 Netmusic VST3.lnk` 卸载快捷方式（可用 `/NOSHORTCUTS=1` 关闭）。

## 系统要求
- Windows 10 及以上 x64（FL Studio 25/26 等 VST3 宿主）。
- 无需 WebView2 Runtime；FLAC/MP3 解码使用系统自带 Media Foundation（Windows N 版需安装 Media Feature Pack）。
- 模型推理使用 bundle 内自带的 `onnxruntime.dll` 与 `Netmusic.vst3\Contents\Resources\` 里的模型文件，无需联网、无需安装 Python 或其它运行库。

## 安装（NSIS 3 品牌向导）
### 图形界面
1. 双击 `{{SETUP_NAME}}`。
2. 在「01 安装方式」页选择「**为所有用户安装**」（默认目录 `C:\Program Files\Common Files\VST3\Netmusic`，会请求 UAC 管理员权限）或「**仅当前用户安装（推荐）**」（默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，无需管理员权限）；安装前说明框仅在非商业研究包中显示（本页底部可滚动查看），公开版不显示。
3. 在「02 目录与扫描」页确认安装目录，或点「浏览…」/直接输入自定义目录（该目录将直接包含 `Netmusic.vst3` 文件夹）；可在此页勾选「自动登记 FL VST3 搜索路径（推荐）」（默认勾选）与「自动覆盖升级旧版本」（默认勾选）。
4. 点「立即安装」进入「03 正在写入」，完成后在「04 安装完成」页按下方「FL Studio 加载设置」加载插件。

### 命令行静默安装
```powershell
# 管理员默认目录（在管理员终端运行；在未提权终端加 /ALLUSERS 会请求 UAC）：
# 建议脚本调用同时带原生 /S 与 /VERYSILENT：/S 让 NSIS 在安装包 CRC 自检阶段（先于脚本）也不弹框
.\{{SETUP_NAME}} /S /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS

# 当前用户免管理员默认目录：装到 %LOCALAPPDATA%\Programs\Common\VST3\Netmusic
.\{{SETUP_NAME}} /S /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER

# 只用 NSIS 原生静默参数（/S 与 /DIR="..."）同样可用：
.\{{SETUP_NAME}} /S /CURRENTUSER /DIR="D:\VST3 自定义"

# 自定义目录（示例：当前用户安装到 D:\VST3）
# 安装后为 D:\VST3\Netmusic.vst3\... 与 D:\VST3\INSTALL.md
.\{{SETUP_NAME}} /S /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /DIR="D:\VST3"
```
- 兼容 Inno 风格参数 `/VERYSILENT`、`/SILENT`、`/SUPPRESSMSGBOXES`、`/SP-`、`/NORESTART`、`/CURRENTUSER`、`/ALLUSERS`、`/DIR=<目录>`（`/VERYSILENT` 与 `/SILENT` 由脚本在初始化时调 `SetSilent` 进入静默），同时支持 NSIS 原生 `/S` 静默开关（在脚本执行前生效，损坏/篡改安装包触发 CRC 失败时也不会弹窗）；无人值守脚本建议带上 `/S`。`/ALLUSERS` 在未提权时会请求 UAC（静默下用 `/ALLUSERS` 请在已提权终端运行）。
- `/DIR=` 指定的是**直接包含 `Netmusic.vst3` 文件夹的那个目录**（不要把 `\Netmusic.vst3` 写进 `/DIR=`）；`/DIR=` 给出的目录原样作为安装目录使用，不会再追加 `Netmusic` 子目录；路径含空格时写成 `/DIR="D:\中文 空格目录"`。
- NSIS 原生 `/D=<目录>` 也受支持：`/D=` 的值**不能带引号**且必须是**最后一个参数**（例如 `.\{{SETUP_NAME}} /S /CURRENTUSER /D=D:\VST3`）。
- `/NOFLPATH=1` 关闭 FL Studio 搜索路径自动登记（默认开启）；`/LOG=<文件>` 记录安装日志（UTF-16LE 文本）；`/WAIT_PID=<PID>` 等待指定宿主进程退出后再安装（供插件内自动更新使用）。
- 建议安装前先关闭 FL Studio：安装器**不会结束** FL 进程；文件被占用时请退出 FL 后重试。
- 安装包完整性由 NSIS 自身 CRC 校验（`CRCCheck on`）保护：安装程序被修改或损坏时会报错退出，不会写入半截文件；请同时核对同名 `.sha256`。
- 运行数据始终写入 `%LOCALAPPDATA%\NetmusicVST`，安装目录保持纯净，不会产生 `config.json`、`cache\` 或 `logs\`。

## 覆盖升级与迁移
- 直接运行新版 `{{SETUP_NAME}}` 即可覆盖升级：安装器会自动识别已安装的旧版（包括旧版 Inno 安装的 `Netmusic.VST3.G1oow_is1` 卸载项与前版 NSIS 安装的 `Netmusic.VST3.G1oow`），沿用上次的安装目录与权限模式（显式 `/DIR=` 优先），先同步卸载清理旧版载荷，再安装新版，无需先去控制面板手动卸载。
- 在「02 目录与扫描」页可取消「自动覆盖升级旧版本」；若检测到同目录已装旧版且取消迁移，安装器会提示先卸载或改用新目录。

## FL Studio 搜索路径自动登记
- 安装器默认勾选「自动登记 FL VST3 搜索路径」（`/NOFLPATH=1` 或在「02 目录与扫描」页取消勾选可关闭）：它会检测 FL Studio 安装位置与现有 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List`，把 `<安装目录>\` 写入一个空闲自定义槽位（`custom=1`、`path=""`），同时写入 `plugclass=7`（VST3）与 `selected=1`。
- 安全约束：**绝不修改 `custom=0` 的内建搜索路径任何值**，**绝不删除任何数字子键**；卸载时仅当该槽位的 `path` 仍等于安装时写入的路径，才把它精确恢复为原来的空闲槽形态（`path=""`、`custom=1`、`plugclass=0`、`selected=0`）；若你之后在 FL 里把该槽位改成别的目录，卸载不会动它。
- 若安装时 FL Studio 正在运行，安装器不会结束它：请自行重启 FL Studio 并在 `Options → Manage plugins → Plugin Manager` 点「Find more plugins」重新扫描。
- 仍可手动管理：在 Plugin Manager 用 `Add path` 添加**直接包含 `Netmusic.vst3` 文件夹的那个目录**（不要加内层 `Contents\...`）。FL 界面新增的自定义路径默认被当作 VST2（注册表 `plugclass=0`，只扫描 `.dll`）；若该自定义路径扫描不到 VST3，请把注册表 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7` 并设 `selected=1`，然后再点「Find more plugins」重新扫描。

## FL Studio 加载设置
1. **装在默认管理员目录 `C:\Program Files\Common Files\VST3\Netmusic`**：它在 FL Studio 默认扫描的标准 VST3 目录 `C:\Program Files\Common Files\VST3` 之下，通常只需 `Options → Manage plugins → Plugin Manager` 点「Find more plugins」（重新扫描），即可在列表中找到 `Netmusic`（Audio Module Class / Fx）。
2. **装在默认免管理员目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` 或自定义目录（例如 `D:\VST3`）**：安装器默认已自动登记搜索路径；若你关闭了自动登记，按上一节手动添加。
3. 重新扫描后在插件列表中找到 `Netmusic`（Audio Module Class / Fx）加载。
4. **不要只把 `Contents\x86_64-win\Netmusic.vst3` 单文件拷走**：整个 `Netmusic.vst3` bundle 是自包含的（插件 + `onnxruntime.dll` + 模型 + 许可），只拷单文件会同时缺运行库与模型，插件会退化成内置 DSP 估计。
5. 高级用法：设置环境变量 `NETMUSIC_MODELS_DIR` 可显式指定模型目录，设置后**独占**生效，不再回退 bundle 内的模型。插件同时仍兼容旧版嵌套在 `<安装目录>\model` 下的模型目录作为后备（新的 NSIS 安装不会创建它，也不再往那里写文件）。

## 插件内自动更新（设置抽屉「04  版本与更新」）
- 打开插件设置抽屉的「04  版本与更新」，点「检查更新」查询 GitHub Releases（`G1oow/Netmusic`）最新正式版；发现新版本会自动把公开版安装包下载到 `<数据目录>\updates\`（同名 `.sha256` 在内存中读取校验、不落盘；下载中可点「取消下载」）。
- 下载完成后用 Windows CNG SHA-256 严格校验文件名与哈希一致，校验通过才提示可以安装；点「安装更新」前还会现场重算哈希复核，然后拉起安装器（传 `/WAIT_PID=<FL 进程 PID>`，不加静默参数）。
- 安装器显示等待窗口，等你在 FL Studio 里保存工程并退出 FL 后自动完成覆盖安装（**绝不强杀 FL 进程**；等待 30 分钟超时或取消会非零退出）。
- 插件内自动更新面向公开 `public` 安装包；仅限非商业研究的受限包请手动下载并核对 `.sha256`。
- 卸载不会删除 `<数据目录>\updates\` 下载缓存，可手动清理。

## 卸载（三种方式任选其一）
卸载程序是安装目录下的 `Uninstall.exe`（NSIS 卸载器，暗色三页界面：确认卸载 → 正在移除 → 卸载完成）。系统卸载项显示名固定为 `Netmusic VST3 插件`（卸载子键 `Netmusic.VST3.G1oow`，当前用户安装写 HKCU、为所有用户安装写 HKLM）。

### 方式 1：Windows 系统卸载项（推荐）
- 打开 Windows「设置 → 应用 → 安装的应用」（或控制面板「程序和功能」/「应用和功能」），找到 `Netmusic VST3 插件` → 点卸载。
- 为所有用户安装的版本会自动请求管理员权限（UAC）；在 UAC 提示里点取消会以非零退出码（`1223`）结束，不删除任何文件。
- 该卸载项同时提供 `UninstallString`（`"<安装目录>\Uninstall.exe" /CURRENTUSER` 或 `/ALLUSERS`）与 `QuietUninstallString`（同值加 `/S`），均不含任何测试用沙箱参数。

### 方式 2：开始菜单「卸载 Netmusic VST3」快捷方式
- 安装器默认在开始菜单程序目录下创建 `Netmusic\卸载 Netmusic VST3.lnk`（当前用户安装在用户开始菜单、为所有用户安装在公共开始菜单），指向 `<安装目录>\Uninstall.exe` 并带上正确的 `/CURRENTUSER` 或 `/ALLUSERS` 参数。
- 不需要该快捷方式时，可在安装时加 `/NOSHORTCUTS=1` 关闭创建；卸载器只删除自己创建的快捷方式，并只在 `Netmusic` 子目录已空时移除该子目录，绝不触碰开始菜单里的其它程序。
- 也可直接双击 `<安装目录>\Uninstall.exe` 打开图形三页卸载向导：`01 确认卸载` → `02 正在移除` → `03 卸载完成`。第 1 页点「取消」（或顶栏 `×`）以退出码 `1223` 结束且不删除任何文件；为所有用户安装的版本会自动请求管理员权限（UAC）。

### 方式 3：命令行卸载
```powershell
# 仅当前用户安装（默认免管理员目录可直接执行；退出码 0 成功、非零失败；/S 区分大小写）
& "<安装目录>\Uninstall.exe" /S /CURRENTUSER

# 为所有用户安装（在管理员终端执行；未提权时卸载器会自行请求 UAC）
& "<安装目录>\Uninstall.exe" /S /ALLUSERS

# 推荐给脚本 / CI 的写法：等待并读取退出码
$p = Start-Process -FilePath "<安装目录>\Uninstall.exe" -ArgumentList '/S','/CURRENTUSER' -Wait -PassThru
$p.ExitCode
```
- NSIS 卸载器启动时会先把自身复制到临时目录再运行，因此**外层启动进程可能先于实际卸载结束返回**；脚本调用方请在有界时间内轮询确认安装目录载荷与卸载注册项消失（或按注册表 `QuietUninstallString` 原样执行），不要固定 sleep 一秒就断言清理完成。
- 静默卸载同样兼容 `/VERYSILENT`、`/SILENT`、`/SUPPRESSMSGBOXES`、`/NORESTART`。
- 退出码：`0` 卸载完成；`5` 有文件未能移除（例如 FL Studio 仍占用插件）；`1223` 用户取消或 UAC 取消；`87` 命令行参数非法。

### 卸载前提示与勾选项
- 若 FL Studio 正在运行并占用 `Netmusic.vst3`，第 1 页会显示中文占用提示并阻止进入卸载（**卸载器绝不强杀 FL Studio**）：请先保存工程并关闭 FL Studio，再点「重新检测」或「确认卸载」。
- 第 1 页提供可选项「同时删除个人设置、登录状态与本地缓存」，**默认不勾选**。勾选后卸载会删除数据目录中的 `config.json`（含明文登录 Cookie）、`config.json.corrupt-*`、`cache`、`logs` 与 `updates`；不勾选则完整保留（默认行为）。

### 卸载后保留项与手动彻底清理
- 默认卸载只移除安装时写入的程序文件（`Netmusic.vst3\`、`INSTALL.md`、`Uninstall.exe`）、回滚本安装登记的 FL Studio 搜索路径、删除本安装创建的卸载项与开始菜单快捷方式；**不会删除 `%LOCALAPPDATA%\NetmusicVST`** 中的配置（含明文登录态 `MUSIC_U`）、缓存、日志与 `updates\` 下载缓存，也**不会删除你后来放进安装目录的自有文件**（只对已知目录做非递归清理）。
- 如需在卸载后彻底清除数据目录（会丢失登录态与本地缓存，请确认不再需要后再执行）：
```powershell
Remove-Item "$env:LOCALAPPDATA\NetmusicVST" -Recurse -Force
```

## 使用
- 顶栏两个页签：**解析** 与 **节拍**；右上角「设置」打开设置抽屉。
- **解析**：粘贴网易云音乐分享链接（`music.163.com/song?id=`、`/m/song?id=`、短链、纯数字编号等），按 Enter 或点「解析」。解析后自动在后台下载音频（FLAC / 320k MP3 / 128k MP3，保留原格式）并开始本地节拍分析。
- **拖入宿主 / 单击复制**：在「拖拽区」按住拖拽可把缓存音频直接拖进 FL Studio（`CF_HDROP`）；单击则复制该音频文件到剪贴板，可在 FL 轨道 `Ctrl+V` 粘贴。两条路径只允许使用数据目录 `cache\` 下的文件。
- **节拍页**：显示本地模型估计的 BPM（四舍五入整数）与调性（如 `C 大调`、`F# 小调`）。「复制 BPM」把整数 BPM 文本写入剪贴板，再到 FL Studio 速度显示处双击 → `Ctrl+V` → 回车；VST3 没有写入宿主 tempo 的接口，插件不做宿主窗口自动化。「重新分析」跳过旁挂缓存强制重算。
- **设置抽屉**：音质档位（无损 FLAC（优先，需黑胶 VIP）/ 320k MP3 / 128k MP3）、窗口缩放（80%–150%，步进 10%）、显示当前运行时数据目录、「04  版本与更新」、保存设置与「清理缓存」（只删除 `cache/`，保留 `config.json`）。

## 登录态：扫码登录与粘贴 Cookie
- **扫码登录**：设置抽屉「01 登录态 Cookie」右侧点击「扫码登录」，用网易云音乐 App 扫描二维码并在手机上确认；803 成功后自动写入登录态并刷新界面。若触发网易云风控（提示 `8821` 或 `-462`），按界面中文指引点击「改用粘贴 Cookie」或「刷新二维码」重试。
- **粘贴 Cookie**：可直接粘贴完整 Cookie、`MUSIC_U=...` 或裸 token，保存后生效。
- **安全提示：`config.json` 以明文保存 `MUSIC_U` / `__csrf`**，本机任何能读取该文件的进程或备份都能看到登录态；请不要分享数据目录或配置文件，也不要在公共电脑上保存登录态。插件日志不记录 Cookie 值。

## 运行时数据目录与日志
- **安装版（由 `{{SETUP_NAME}}` 安装的插件）**：数据固定保存在 `%LOCALAPPDATA%\NetmusicVST`：
  - `config.json`：登录态（明文）、音质、缩放（`font` 字段仅保留兼容，界面固定内嵌 MiSans Bold）；
  - `cache\<songId>\...`：下载的音频、`.meta.txt` 元数据与 `.analysis.txt` 分析旁挂缓存；
  - `logs\plugin.log`：编辑器诊断日志；
  - `updates\`：插件内自动更新下载的安装包缓存（下载中写 `.part` 临时文件；`.sha256` 校验文件仅在内存读取校验、不落盘；可手动清理，卸载不会删除）。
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
- 模型说明：BPM 由 Beat This! small0（MIT，代码与权重）估计；调性由 drone-v2 `drone-v2.onnx`（MIT，代码与权重）估计；界面统一使用内嵌的 MiSans Bold（小米字体，随包附官方许可原件与声明）。两个模型均随包分发；模型缺失/损坏或输入异常（过短/过静/形状不符/输出非有限）时，BPM 与调性各自回退内置 DSP 估计；DSP 回退结果不写入旁挂缓存。
- 分析结果旁挂缓存带模型指纹与版本（`version=7`、`models=beat-this-small0+drone-v2`），模型或插件更新后旧缓存自动失效重算。

## 使用边界与版权
- 本插件仅用于个人学习与合法范围内的音乐分析/制作辅助；请遵守网易云音乐服务条款与音频版权规定，不要用于批量下载、传播或商业再分发受版权保护的音频。
- 本项目仓库**未声明开源许可证**（无 LICENSE 文件），项目自身代码默认保留所有权利（All rights reserved）；第三方组件、模型与 SDK 分别遵循 `Netmusic.vst3\Contents\Resources\licenses\` 中的各自许可。{{MODE_EXTRA}}

## 未签名与安全软件
- 当前发布的**安装程序 `{{SETUP_NAME}}` 与插件 `Netmusic.vst3` 均未做代码签名**，Windows SmartScreen 或杀毒软件可能提示「未知发布者」；请核对同名 `.sha256` 校验值，并仅从官方发布页下载。
- NSIS 安装器内嵌构建时间戳等，**非字节确定性**；安装包自带 NSIS 完整性 CRC 校验（`CRCCheck on`）防传输/存储损坏，与 `.sha256` 核对互补。
- 更新威胁模型：HTTPS + GitHub Release 同源 `.sha256` 校验能防传输损坏、下载截断与单一下载体被篡改；**若 GitHub 仓库或 Release 页面被完全控制，攻击者可同时替换安装包与 `.sha256`**，这需要 Authenticode 代码签名才能防御。

## 校验下载包
发布页提供同名 `.sha256` 文件（格式 `<sha256>  <文件名>`）。在 PowerShell 中校验：
```powershell
Get-FileHash .\{{SETUP_NAME}} -Algorithm SHA256
Get-Content .\{{SETUP_NAME}}.sha256
```
两者哈希应完全一致（不区分大小写）。

- 版本：{{VERSION}}
- 发布页：https://github.com/G1oow/Netmusic/releases
