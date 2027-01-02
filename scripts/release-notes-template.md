# Netmusic {{VERSION}} — Windows x64 安装包

{{MODE_NOTICE}}
## 下载与校验
- 安装程序：`{{SETUP_NAME}}`（单一 Inno Setup 安装向导，无需解压）
- 校验文件：`{{SETUP_NAME}}.sha256`（格式 `<sha256>  <文件名>`），PowerShell 校验：
  ```powershell
  Get-FileHash .\{{SETUP_NAME}} -Algorithm SHA256
  Get-Content .\{{SETUP_NAME}}.sha256
  ```

## 安装（Inno Setup 简体中文向导）
1. 双击运行 `{{SETUP_NAME}}`：先选择安装模式——「为所有用户安装（管理员）」（默认目录 `C:\Program Files\Common Files\VST3\Netmusic`）或「仅当前用户安装」（默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，无需管理员权限）；随后可浏览或输入自定义目录（该目录直接包含 `Netmusic.vst3` 文件夹，`/DIR=` 给出的目录原样使用、不再追加子目录）。模型与许可都在插件 bundle 内（`Netmusic.vst3\Contents\Resources\`），**不再有外置的模型目录步骤**，整个 `Netmusic.vst3` bundle 自包含。
2. 命令行静默安装：`.\{{SETUP_NAME}} /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER`（当前用户默认目录）、`/ALLUSERS`（管理员默认目录）或 `.\{{SETUP_NAME}} /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /DIR="D:\VST3"`（自定义目录，装成 `D:\VST3\Netmusic.vst3\...`）。
3. FL Studio：装到默认管理员目录 `C:\Program Files\Common Files\VST3\Netmusic`（位于 FL Studio 默认扫描的标准 VST3 目录 `C:\Program Files\Common Files\VST3` 之下）时，在 Plugin Manager 重新扫描（Find more plugins）通常即可找到 `Netmusic`；装到免管理员默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` 或自定义目录时，在 Plugin Manager 添加**直接包含 `Netmusic.vst3` 文件夹的那个目录**，若该自定义路径被 FL 默认当作 VST2（只扫 `.dll`），把注册表 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7` 并设 `selected=1` 后重新扫描。
4. 卸载：在 Windows「设置 → 应用 → 安装的应用」（或控制面板「程序和功能」）里找到 `Netmusic VST3 插件` 卸载，或运行 `<安装目录>\unins000.exe`（静默：`"<InstallDir>\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART`）。卸载只移除安装时写入的文件，**不碰**你额外放进安装目录的自有文件，也不删除 `%LOCALAPPDATA%\NetmusicVST` 中的配置与缓存。
5. 安装程序与插件 `Netmusic.vst3` 均**未做代码签名**，Windows SmartScreen 可能提示未知发布者；请核对 SHA256 并只从官方发布页下载。详细说明见安装后目录内的 `INSTALL.md`。

## 本版本要点
- 安装器改为标准 Inno Setup 中文向导（自动进入 Windows 应用和功能卸载列表），默认安装到标准 VST3 目录下的 `Netmusic` 子目录（`C:\Program Files\Common Files\VST3\Netmusic` 或 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，支持管理员/免管理员模式与自定义目录），模型放回 bundle 的 `Contents\Resources` 使插件包自包含。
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
- 安装版数据目录固定为 `%LOCALAPPDATA%\NetmusicVST`（`config.json` 明文保存 `MUSIC_U`、`cache\`、`logs\`）；安装目录本身不写入运行时数据。
- 音频下载与使用需遵守网易云音乐服务条款与版权规定，仅限个人合法范围使用。
