# Netmusic {{VERSION}} — Windows x64 安装包

{{MODE_NOTICE}}
## 下载与校验
- 安装程序：`{{SETUP_NAME}}`（单一 NSIS 3 品牌安装向导，无需解压）
- 校验文件：`{{SETUP_NAME}}.sha256`（格式 `<sha256>  <文件名>`），PowerShell 校验：
  ```powershell
  Get-FileHash .\{{SETUP_NAME}} -Algorithm SHA256
  Get-Content .\{{SETUP_NAME}}.sha256
  ```

## 安装（NSIS 3 品牌安装向导）
1. 双击运行 `{{SETUP_NAME}}`：四步暗色品牌向导——「01 安装方式」选择「为所有用户安装（需 UAC）」（默认目录 `C:\Program Files\Common Files\VST3\Netmusic`）或「仅当前用户安装（免管理员，推荐）」（默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`）；「02 目录与扫描」可浏览或输入自定义目录（该目录直接包含 `Netmusic.vst3` 文件夹，`/DIR=` 给出的目录原样使用、不再追加子目录），并可勾选「自动登记 FL VST3 搜索路径」（默认勾选）与「自动覆盖升级旧版本」（默认勾选）；「03 正在写入」显示进度；「04 安装完成」。模型与许可都在插件 bundle 内（`Netmusic.vst3\Contents\Resources\`），**不再有外置的模型目录步骤**，整个 `Netmusic.vst3` bundle 自包含。
2. 命令行静默安装：推荐脚本同时带原生 `/S`（保证安装包 CRC 自检阶段也不弹框）——`.\{{SETUP_NAME}} /S /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER`（当前用户默认目录）、`.\{{SETUP_NAME}} /S /ALLUSERS /VERYSILENT /SUPPRESSMSGBOXES /NORESTART`（管理员默认目录，未提权会请求 UAC）或 `.\{{SETUP_NAME}} /S /CURRENTUSER /DIR="D:\VST3 自定义"`；也可只用 NSIS 原生 `.\\{{SETUP_NAME}} /S /CURRENTUSER`，或只用脚本级 `/VERYSILENT`/`/SILENT`（由脚本 `SetSilent` 进入静默）。NSIS 原生 `/D=<目录>` 不带引号且必须是最后一个参数。`/NOFLPATH=1` 关闭 FL 搜索路径自动登记，`/LOG=<文件>` 记录安装日志。
3. FL Studio：装到默认管理员目录 `C:\Program Files\Common Files\VST3\Netmusic`（位于 FL Studio 默认扫描的标准 VST3 目录 `C:\Program Files\Common Files\VST3` 之下）时，在 Plugin Manager 重新扫描（Find more plugins）通常即可找到 `Netmusic`。安装器默认会自动登记 FL VST3 搜索路径（把 `<安装目录>\` 写入 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List` 的空闲自定义槽，`plugclass=7`、`selected=1`，绝不改 `custom=0` 内建路径、不删数字子键，卸载时精确还原该槽位；`/NOFLPATH=1` 或向导中取消勾选可关闭）；若安装时 FL 正在运行，请自行重启 FL 并重新扫描。仍可手动在 Plugin Manager 添加**直接包含 `Netmusic.vst3` 文件夹的那个目录**；若该自定义路径被 FL 默认当作 VST2（只扫 `.dll`），把注册表 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7` 并设 `selected=1` 后重新扫描。
4. 卸载：三种方式任选其一 ——（1）Windows「设置 → 应用 → 安装的应用」（或控制面板「应用和功能」）里找到 `Netmusic VST3 插件` 卸载（为所有用户安装会弹 UAC，UAC 取消退出码 1223）；（2）开始菜单「卸载 Netmusic VST3」快捷方式（安装器默认在开始菜单 `Netmusic` 文件夹创建，`/NOSHORTCUTS=1` 可关闭）或直接运行 `<安装目录>\Uninstall.exe`；（3）命令行静默卸载：当前用户 `& "<安装目录>\Uninstall.exe" /S /CURRENTUSER`，为所有用户 `& "<安装目录>\Uninstall.exe" /S /ALLUSERS`（管理员终端或自动弹 UAC；退出码 0 成功、5 有文件未移除、1223 取消、87 参数非法；NSIS 卸载器自拷贝，脚本请轮询确认载荷与卸载键消失）。图形卸载第 1 页在 FL Studio 占用插件时会给出中文提示并阻止卸载（绝不强杀 FL），「同时删除个人设置、登录状态与本地缓存」默认不勾选。默认卸载只移除安装写入的程序文件并回滚本安装登记的 FL 搜索路径，**不碰**你额外放进安装目录的自有文件，也不删除 `%LOCALAPPDATA%\NetmusicVST` 中的配置、缓存与 `updates\` 下载缓存；如需彻底清理可手动执行 `Remove-Item "$env:LOCALAPPDATA\NetmusicVST" -Recurse -Force`（会丢失登录态与缓存，请自行确认）。
5. 覆盖升级：直接运行新版 `{{SETUP_NAME}}` 会自动识别已装旧版（含旧版 Inno 安装与前版 NSIS 安装），沿用上次目录与模式，先卸载清理旧版再装新版；也可在「02 目录与扫描」页取消自动覆盖升级。设置抽屉「04  版本与更新」可在插件内检查 GitHub Releases、自动下载并校验 SHA-256，再拉起安装器（`/WAIT_PID`）等你保存工程并退出 FL Studio 后自动覆盖安装（绝不强杀 FL）。
6. 安装程序与插件 `Netmusic.vst3` 均**未做代码签名**，Windows SmartScreen 可能提示未知发布者；请核对 `.sha256` 并只从官方发布页下载。NSIS 安装器内嵌构建时间戳等，非字节确定性；安装包自带 NSIS 完整性 CRC 校验（`CRCCheck on`）防传输/存储损坏，与 `.sha256` 核对互补。更新校验依赖 GitHub Release 同源 `.sha256`，可防传输损坏与单一下载体篡改，但若仓库/Release 整体失陷需代码签名才能防御。详细说明见安装后目录内的 `INSTALL.md`。

## 本版本要点
- 安装器改为 **NSIS 3 品牌安装向导**（纯 `nsDialogs` 暗色四步界面：01 安装方式 / 02 目录与扫描 / 03 正在写入 / 04 安装完成），自动登记 Windows 应用和功能卸载列表；默认安装到标准 VST3 目录下的 `Netmusic` 子目录（`C:\Program Files\Common Files\VST3\Netmusic` 或 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，支持为所有用户/仅当前用户与自定义目录）；模型放回 bundle 的 `Contents\Resources` 使插件包自包含。
- 卸载增强：为所有用户安装的卸载器自动请求管理员权限（UAC 取消返回 1223；静默提权父进程等待提权子进程真实退出码，GUI 移交后父进程退出码 0）；开始菜单新增「卸载 Netmusic VST3」入口（`/NOSHORTCUTS=1` 可关闭，卸载自动清理）；确认卸载页在 FL Studio 占用插件时给出中文提示并阻止卸载（绝不强杀 FL）；新增默认不勾选的「同时删除个人设置、登录状态与本地缓存」；卸载完成页按是否清理给出对应说明，卸载失败（如文件被占用）以退出码 5 报告。
- 安装器新增：自动识别并覆盖升级旧版（含旧版 Inno 安装）、默认自动登记 FL Studio VST3 搜索路径（可关闭、卸载精确回滚）、品牌向导与 CRC 完整性校验；插件设置抽屉新增「04  版本与更新」检查更新、自动下载并 CNG SHA-256 校验，再由安装器等待 FL 退出后覆盖安装（下载缓存位于 `<数据目录>\updates\`）。
- 原生 Direct2D/DirectWrite 界面（不依赖 WebView2 Runtime），顶栏「解析 / 节拍」双页签与设置抽屉。
- 分享链接解析 → 下载原始格式音频（FLAC / 320k MP3 / 128k MP3）→ 拖拽或单击复制到宿主；节拍页复制 1 位小数 BPM。
- 本地分析模型：BPM 用 Beat This! small0（MIT，结果四舍五入为整数显示与复制）；调性用 drone-v2 `drone-v2.onnx`（MIT，代码与权重）。旧 S-KEY 与 MusicalKeyCNN `keynet.onnx` 均已移除，不再随包分发。界面统一内嵌 MiSans Bold（小米字体，附官方许可原件与声明），设置抽屉不再提供字体选择。
- 分析旁挂缓存升级 `version=7` + 模型指纹（`models=beat-this-small0+drone-v2`），旧缓存自动失效重算。
- 设置抽屉扫码登录（含 8821 风控中文引导）与粘贴 Cookie；登录态以明文保存在 `%LOCALAPPDATA%\NetmusicVST\config.json`（`MUSIC_U` / `__csrf`，请勿分享）。
- 已知限制：半速/倍速存在两种解读，需与曲目核对；调性模型无置信度拒识门限；扫码登录可能触发网易云 8821 风控，可改用粘贴 Cookie；二进制与安装程序未做代码签名（SmartScreen 可能提示）。

## 随包许可
{{LICENSE_TABLE}}
- 项目自身未声明开源许可证（无 LICENSE 文件），默认保留所有权利；第三方组件与模型遵循各自许可（安装目录 `Netmusic.vst3\Contents\Resources\licenses\`）。
{{MODE_EXTRA}}

## 数据与版权
- 安装版数据目录固定为 `%LOCALAPPDATA%\NetmusicVST`（`config.json` 明文保存 `MUSIC_U`、`cache\`、`logs\`、`updates\`）；安装目录本身不写入运行时数据，卸载保留该数据目录。
- 音频下载与使用需遵守网易云音乐服务条款与版权规定，仅限个人合法范围使用。
