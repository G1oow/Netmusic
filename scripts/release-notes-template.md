### # 新增
- 安装器更换为 NSIS 3 暗色品牌向导：安装与卸载界面统一为深炭黑胶风格并带黑胶转动动画，支持「为所有用户安装」或「仅当前用户安装（免管理员）」、自定义安装目录、自动识别并覆盖升级旧版 Inno / 前版 NSIS 安装，安装目录内附带 `INSTALL.md` 与 `Uninstall.exe`。
- 新增插件内「04 版本与更新」：在设置抽屉手动检查 GitHub 最新正式版，发现新版本后自动下载安装包并通过 SHA-256 校验，点击「安装更新」后由安装器等待你保存工程并退出 FL Studio 再完成覆盖升级（不强杀 FL）。
- 安装器新增「自动登记 FL VST3 搜索路径」（默认勾选）：复用空闲自定义槽并设为 `plugclass=7`，不改动 FL 内建路径，卸载时按原样回滚（可用 `/NOFLPATH=1` 关闭）；「02 目录与扫描」提供「自动覆盖升级旧版本」开关（默认开启）。
- 卸载体验增强：开始菜单新增「卸载 Netmusic VST3」入口（`/NOSHORTCUTS=1` 可关闭）；「为所有用户」卸载自动请求管理员提权（UAC 取消返回退出码 1223）；FL Studio 占用插件时在页面内给出中文提示与「重新检测」并阻止卸载（不强杀 FL）；新增默认不勾选的「同时删除个人设置、登录状态与本地缓存」选项，默认保留全部个人配置与缓存。

### # 变更
- 默认安装目录末级改为 `Netmusic`（如 `...\VST3\Netmusic`），模型、ONNX 运行库与许可统一放进 `Netmusic.vst3` bundle 内部，整个 `Netmusic.vst3` 自包含，不再使用并列外置 `model\` 目录。
- 调性模型换为 drone-v2，BPM 估计改为四舍五入整数显示与复制（折叠在 85–185 BPM 区间），界面统一使用内嵌 MiSans Bold 字体并移除字体选择器；「复制 BPM」直接复制整数文本。
- 发行包统一为 NSIS 3 单文件安装器 `{{SETUP_NAME}}` 与同名 `.sha256`，替代旧自研 `setup.exe`；本机已有的 `config.json` 登录态、缓存音频与 `updates\` 下载缓存默认继续保留在 `%LOCALAPPDATA%\NetmusicVST`。

### # 修复
- 改进 BPM 周期估计并修正周期估计边界情况，提升节拍估计准确度；旧版本或不匹配模型指纹的分析缓存会自动失效重算。
- 降低拖拽区斜纹与不确定进度条的常驻整窗重绘、封面大图解码开销，统一抽屉下拉框与预览的暗色绘制并减少滚动冗余重绘，缓解 FL Studio 宿主掉帧与界面闪烁。
- 修复自绘安装页面点击「取消」不立即关窗，以及安装器文字基线错位的问题。

### # 移除
- 移除 MusicalKeyCNN 调性模型（`keynet.onnx`），调性估计改由 drone-v2 模型与内置 DSP 回退承担。

### # 升级说明
- 从 `v0.2.0` 自研 `setup.exe` 安装版升级：该版本未写入系统卸载注册项，新安装器无法自动识别接管。请先退出 FL Studio，运行旧安装目录内的 `uninstall.exe` 卸载旧版（个人配置与缓存默认保留），再运行新版安装器并勾选「自动登记 FL VST3 搜索路径」。若此前装的是旧版 Inno 安装包，则由新安装器自动覆盖升级。
- 安装程序与插件均未做代码签名，Windows SmartScreen 可能提示未知发布者，请按下方步骤核对 `.sha256`；插件内「检查更新」只面向 GitHub 正式公开版（`public`）。

{{MODE_NOTICE}}
## 下载与校验
- 安装程序：`{{SETUP_NAME}}`（NSIS 3 品牌安装向导，单文件直接运行，无需解压）
- 校验文件：`{{SETUP_NAME}}.sha256`（格式 `<sha256>  <文件名>`），PowerShell 校验：
  ```powershell
  Get-FileHash .\{{SETUP_NAME}} -Algorithm SHA256
  Get-Content .\{{SETUP_NAME}}.sha256
  ```

## 安装、卸载与覆盖升级
1. 图形安装：双击 `{{SETUP_NAME}}` 打开四步暗色品牌向导——「01 安装方式」选择「为所有用户安装（需 UAC）」（默认目录 `C:\Program Files\Common Files\VST3\Netmusic`）或「仅当前用户安装（免管理员，推荐）」（默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`）；「02 目录与扫描」可浏览或输入自定义目录（该目录直接包含 `Netmusic.vst3` 文件夹，`/DIR=` 给出的目录原样使用、不再追加子目录），并可勾选「自动登记 FL VST3 搜索路径」（默认勾选）与「自动覆盖升级旧版本」（默认勾选）；「03 正在写入」显示进度；「04 安装完成」。模型与许可都在插件 bundle 内（`Netmusic.vst3\Contents\Resources\`），整个 `Netmusic.vst3` bundle 自包含。
2. 命令行静默安装：推荐同时带原生 `/S`（保证安装包 CRC 自检阶段也不弹框）——`.\{{SETUP_NAME}} /S /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER`（当前用户默认目录）、`.\{{SETUP_NAME}} /S /ALLUSERS /VERYSILENT /SUPPRESSMSGBOXES /NORESTART`（管理员默认目录，未提权会请求 UAC）或 `.\{{SETUP_NAME}} /S /CURRENTUSER /DIR="D:\VST3 自定义"`；NSIS 原生 `/D=<目录>` 不带引号且必须是最后一个参数。`/NOFLPATH=1` 关闭 FL 搜索路径自动登记，`/NOSHORTCUTS=1` 关闭开始菜单快捷方式，`/LOG=<文件>` 记录安装日志。
3. FL Studio：默认目录位于 FL Studio 标准 VST3 扫描目录之下，且安装器默认把 `<安装目录>\` 以 `plugclass=7`、`selected=1` 登记到 FL 的自定义搜索路径（复用空闲槽，不改 `custom=0` 内建项），因此在 Plugin Manager 点「Find more plugins」重新扫描通常即可找到 `Netmusic`；若安装时 FL 正在运行需先重启 FL，或取消勾选/传了 `/NOFLPATH=1` 时，手动添加「直接包含 `Netmusic.vst3` 文件夹的目录」并确认其 `plugclass` 为 `7`（VST3，而非只扫 `.dll` 的 `0`）。
4. 卸载：三种方式任选——（1）Windows「设置 → 应用 → 安装的应用」（或控制面板「应用和功能」）里找到 `Netmusic VST3 插件` 卸载（为所有用户安装会请求 UAC，取消退出码 1223）；（2）开始菜单「卸载 Netmusic VST3」快捷方式或直接运行 `<安装目录>\Uninstall.exe`；（3）命令行静默卸载：当前用户 `& "<安装目录>\Uninstall.exe" /S /CURRENTUSER`，为所有用户 `& "<安装目录>\Uninstall.exe" /S /ALLUSERS`（退出码 0 成功、5 有文件未移除、1223 取消、87 参数非法）。默认卸载只移除安装写入的程序文件并回滚本安装登记的 FL 搜索路径，**不碰**你额外放进安装目录的自有文件，也不删除 `%LOCALAPPDATA%\NetmusicVST` 中的配置、缓存与 `updates\`；勾选个人数据清理后也只删固定的配置/缓存/日志/更新缓存项，保留你自己的额外文件。如需手动彻底清理数据目录（会丢失登录态与本地缓存，请确认不再需要后执行）：`Remove-Item "$env:LOCALAPPDATA\NetmusicVST" -Recurse -Force`。
5. 覆盖升级与插件内更新：直接运行新版 `{{SETUP_NAME}}` 会自动识别旧版 Inno 或前版 NSIS 安装并先卸载旧载荷再写入新版（v0.2.0 自研安装请先按其 `uninstall.exe` 卸载，见上方升级说明）。已安装 NSIS 版也可在设置抽屉「04 版本与更新」手动检查更新，下载校验通过并点击「安装更新」后，安装器会带 `/WAIT_PID` 等待你保存工程并退出 FL Studio 后完成覆盖安装（绝不强杀 FL）。
6. 完整性与未签名说明：安装程序与插件 `Netmusic.vst3` 均**未做代码签名**；NSIS 安装包自带 `CRCCheck on` 启动完整性自检，并与同名 `.sha256` 互补核对。NSIS 安装器内嵌构建时间戳，非字节确定性，请以每次发布附带的 `.sha256` 为准。安装后目录内另有详细说明 `INSTALL.md`。

## 随包许可
{{LICENSE_TABLE}}
- 第三方组件与模型许可证随包放在 `Netmusic.vst3\Contents\Resources\licenses\`（含 MiSans 官方许可与声明）；项目自身未声明开源许可证（无 LICENSE 文件），默认保留所有权利，第三方组件与模型遵循各自许可。
{{MODE_EXTRA}}

## 数据与版权
- 安装版数据目录固定为 `%LOCALAPPDATA%\NetmusicVST`（`config.json` 明文保存 `MUSIC_U` 登录态，另有 `cache\`、`logs\`、`updates\`）；安装目录本身不写入运行时数据，默认卸载保留该数据目录。请勿公开分享包含 Cookie 的 `config.json`。
- 音频下载与使用需遵守网易云音乐服务条款与版权规定，仅限个人合法范围使用。
