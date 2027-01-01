# Netmusic {{VERSION}} — Windows x64 安装包

{{MODE_NOTICE}}
## 下载与校验
- 安装程序：`{{SETUP_NAME}}`（单一 `setup.exe`，内部解包安装，无需解压 zip）
- 校验文件：`{{SETUP_NAME}}.sha256`（格式 `<sha256>  <文件名>`），PowerShell 校验：
  ```powershell
  Get-FileHash .\{{SETUP_NAME}} -Algorithm SHA256
  Get-Content .\{{SETUP_NAME}}.sha256
  ```

## 安装（setup.exe 解包安装）
1. 双击运行 `{{SETUP_NAME}}`，在界面里选择安装位置（默认 `%LOCALAPPDATA%\Programs\Netmusic`，无需管理员权限，可浏览或输入自定义目录）；模型会**自动静默安装到安装目录下的 `model\` 子目录**，没有单独的模型目录选项或额外确认步骤。
2. 命令行静默安装：`.\{{SETUP_NAME}} /SILENT /DIR="D:\VST3\Netmusic"`（也兼容 `/VERYSILENT`）；静默卸载：`.\{{SETUP_NAME}} /UNINSTALL /SILENT /DIR="D:\VST3\Netmusic"` 或 `<安装目录>\uninstall.exe /SILENT`。卸载只删除安装清单内的文件，**不碰**你额外放入安装目录的文件，也不删除 `%LOCALAPPDATA%\NetmusicVST` 中的配置与缓存。
3. FL Studio：把 `<安装目录>`（即包含 `Netmusic.vst3` 文件夹的目录，模型在其下 `model\`）添加为插件搜索路径，并把该条目的注册表 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7`（VST3 类型）并设 `selected=1`，再重新扫描（Find more plugins）。
4. 安装程序 `setup.exe` 与插件 `Netmusic.vst3` 均**未做代码签名**，Windows SmartScreen 可能提示未知发布者；请核对 SHA256 并只从官方发布页下载。详细说明见安装后目录内的 `INSTALL.md`。

## 本版本要点
- 新增原生 `setup.exe` 安装器：支持图形界面自定义安装目录与 `/SILENT /DIR=` 静默安装/卸载，模型统一安装到安装目录 `model\` 子目录并由插件自动加载；**移除手动解压复制步骤**。
- 原生 Direct2D/DirectWrite 界面（不依赖 WebView2 Runtime），顶栏「解析 / 节拍」双页签与设置抽屉。
- 分享链接解析 → 下载原始格式音频（FLAC / 320k MP3 / 128k MP3）→ 拖拽或单击复制到宿主；节拍页复制 1 位小数 BPM。
- 本地分析模型：BPM 用 Beat This! small0（MIT）；调性用 MusicalKeyCNN `keynet.onnx`（MIT 声明）。旧 S-KEY 非商业权重模型已移除，不再随包分发。
- 分析旁挂缓存升级 `version=4` + 模型指纹（`models=beat-this-small0+musical-key-cnn-keynet`），旧缓存自动失效重算。
- 设置抽屉扫码登录（含 8821 风控中文引导）与粘贴 Cookie；登录态以明文保存在 `%LOCALAPPDATA%\NetmusicVST\config.json`（`MUSIC_U` / `__csrf`，请勿分享）。
- 已知限制：半速/倍速存在两种解读，需与曲目核对；调性模型无置信度拒识门限；扫码登录可能触发网易云 8821 风控，可改用粘贴 Cookie；二进制与安装程序未做代码签名（SmartScreen 可能提示）。

## 随包许可
{{LICENSE_TABLE}}
- 项目自身未声明开源许可证（无 LICENSE 文件），默认保留所有权利；第三方组件与模型遵循各自许可（安装目录 `Netmusic.vst3\Contents\Resources\licenses\`）。
{{MODE_EXTRA}}

## 数据与版权
- 安装版（由 `setup.exe` 安装）数据目录固定为 `%LOCALAPPDATA%\NetmusicVST`（`config.json` 明文保存 `MUSIC_U`、`cache\`、`logs\`）；安装目录本身不写入运行时数据。
- 音频下载与使用需遵守网易云音乐服务条款与版权规定，仅限个人合法范围使用。
