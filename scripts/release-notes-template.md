# Netmusic {{VERSION}} — Windows x64

{{MODE_NOTICE}}
## 下载与校验
- 包文件：`{{ZIP_NAME}}`
- 校验文件：`{{ZIP_NAME}}.sha256`（格式 `<sha256>  <文件名>`），PowerShell 校验：
  ```powershell
  Get-FileHash .\{{ZIP_NAME}} -Algorithm SHA256
  Get-Content .\{{ZIP_NAME}}.sha256
  ```

## 安装
1. 解压 zip，**必须整体复制外层 `Netmusic.vst3` 文件夹**（不能只拷 `Contents\x86_64-win\Netmusic.vst3`）到 `C:\Program Files\Common Files\VST3` 或 FL 自定义 VST3 搜索路径。
2. FL Studio 添加自定义搜索路径后，需把该条目的注册表 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 `7`（VST3 类型）并 `selected=1`，再重新扫描。
3. 详细说明见包内 `INSTALL.md`。

## 本版本要点
- 原生 Direct2D/DirectWrite 界面（不依赖 WebView2 Runtime），顶栏「解析 / 节拍」双页签与设置抽屉。
- 分享链接解析 → 下载原始格式音频（FLAC / 320k MP3 / 128k MP3）→ 拖拽或单击复制到宿主；节拍页复制 1 位小数 BPM。
- 本地分析模型：BPM 用 Beat This! small0（MIT）；调性用 MusicalKeyCNN `keynet.onnx`（MIT 声明）。旧 S-KEY 非商业权重模型已移除，不再随包分发。
- 分析旁挂缓存升级 `version=4` + 模型指纹，旧缓存自动失效重算。
- 设置抽屉扫码登录（含 8821 风控中文引导）与粘贴 Cookie；登录态以明文保存在 `%LOCALAPPDATA%\NetmusicVST\config.json`（请勿分享）。
- 已知限制：半速/倍速存在两种解读，需与曲目核对；调性模型无置信度拒识门限；扫码登录可能触发网易云 8821 风控，可改用粘贴 Cookie；二进制未做代码签名（SmartScreen 可能提示）。

## 随包许可
{{LICENSE_TABLE}}
- 项目自身未声明开源许可证（无 LICENSE 文件），默认保留所有权利；第三方组件与模型遵循各自许可（包内 `Contents\Resources\licenses\`）。
{{MODE_EXTRA}}

## 数据与版权
- 安装版数据目录固定为 `%LOCALAPPDATA%\NetmusicVST`（`config.json` 明文保存 `MUSIC_U`、`cache\`、`logs\`）；安装目录本身不写入运行时数据。
- 音频下载与使用需遵守网易云音乐服务条款与版权规定，仅限个人合法范围使用。
