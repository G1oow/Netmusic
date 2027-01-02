# Netmusic VST 术语表

一个 VST3 插件：接收网易云音乐分享链接，解析并下载音频，展示曲目信息，并把音频拖入宿主（FL Studio）轨道。

## 语言

**分享链接 (Share Link)**：
用户粘贴进插件的一段文本或 URL，指向网易云音乐的一首歌。
_Avoid_: 链接、URL、输入源

**曲目 (Track)**：
分享链接所指向的一首歌的元数据整体：标题、歌手、专辑、封面、时长、音质档位。
_Avoid_: 歌曲、song、item

**解析 (Resolve)**：
把分享链接 → 曲目 → 可下载的音频地址的过程。
_Avoid_: 搜索、查询、fetch

**缓存音频 (Cached Audio)**：
解析后已下载到本机的音频文件，是拖入宿主的唯一实体。
_Avoid_: 下载文件、临时文件、音频 blob

**拖拽区 (Drop Zone)**：
插件界面中承载"已完成解析的缓存音频"并可从该处向宿主拖出文件的那块区域。
_Avoid_: Dropbox、拖拽框、drop area

**宿主 (Host)**：
加载本插件的 DAW，本项目的首要目标是 FL Studio。
_Avoid_: 软件、DAW 客户端

**登录态 (Session)**：
用户为获取无损音质而提供的网易云 Cookie（核心是 `MUSIC_U`），随解析请求发送；缺失时只能拿到 320k MP3。
_Avoid_: 账号、token、登录密码

**扫码登录 (QR Login)**：
在设置抽屉内向网易云申请 `unikey`、本地渲染二维码并用手机 App 扫码确认，从响应 `Set-Cookie` 取得 `MUSIC_U` / `__csrf` 保存为登录态的流程。
_Avoid_: 二维码解析、自动登录、账号密码登录

**音质档位 (Quality Tier)**：
请求音质与实际下发音频的档位（无损 FLAC 或 MP3）；以服务端实际下发结果为准，不保证请求即所得。
_Avoid_: 比特率、br、码率

**节拍页 (Beat Page)**：
插件界面中与「解析」页并列的页面（顶栏页签切换），显示曲目 BPM 与调性，并把 BPM 复制到剪贴板供宿主粘贴。
_Avoid_: BPM 页、调性页、分析页

**节拍分析 (Beat Analysis)**：
对缓存音频做本地 BPM 与调性估计：优先用随插件分发的本地模型（Beat This! 估计 BPM、MusicalKeyCNN 估计调性，ONNX Runtime 在本机推理），模型或运行库缺失、输入异常、音频过短/过静时，BPM 与调性各自回退到内置 DSP 估计；双模型结果连同模型指纹写入旁挂缓存（版本或模型指纹不符、损坏的缓存自动失效重算）；不联网、不改动音频文件。
_Avoid_: 检测、识别、扫描

**运行时数据目录 (Runtime Data Dir)**：
插件写入 `config.json`（含明文登录态）、缓存音频与分析旁挂缓存、诊断日志的目录。开发构建时位于仓库内的开发数据目录，安装/分发版固定为当前 Windows 用户的本地应用数据目录；插件自身的 bundle 与安装目录永不写入运行时文件，界面设置抽屉显示当前目录及其模式与可写性提示。
_Avoid_: 缓存目录、临时目录、用户文件夹

**安装目录 (Install Dir)**：
插件 bundle `Netmusic.vst3` 的直接父目录（直接包含该 bundle 文件夹）。默认是标准 VST3 目录下的 `Netmusic` 子目录（管理员模式为系统级标准 VST3 目录下的 `Netmusic`，当前用户免管理员模式为用户级标准 VST3 目录下的 `Netmusic`；末级目录名即 `Netmusic`），也可由用户在向导中或经 `/DIR=` 指定为自定义目录（`/DIR=` 给出的目录原样使用，不再追加子目录）。bundle 自包含模型、运行库与许可；运行时数据永不写入该目录；卸载只移除安装写入的文件与可清空目录，保留用户后来放入的自有文件。
_Avoid_: 插件目录、bundle 目录、数据目录

**模型目录 (Model Dir)**：
本地分析模型所在的目录。开发构建与新安装版的模型默认都位于插件 bundle 内 `Contents/Resources`（随整个 `Netmusic.vst3` 一起分发和移动，不单独外置在 `model/` 子目录）；环境变量 `NETMUSIC_MODELS_DIR` 非空时可独占覆盖为外部模型目录，插件也保留对旧版并列 `model/` 目录的兼容回退查找。
_Avoid_: 外部模型目录、模型缓存

**发行包 (Release Package)**：
供分发的标准单文件 NSIS 3 安装程序（`Netmusic-<版本>-win-x64-setup.exe`，非商业研究包带对应后缀）及其同名 `.sha256` 校验文件；提供深炭黑胶品牌安装向导（管理员或当前用户免管理员模式、默认标准 VST3 目录下的 `Netmusic` 子目录或自定义目录）与系统「应用和功能」卸载项，安装后附带 `INSTALL.md` 与 `Uninstall.exe` 卸载器。安装包完整性以 NSIS 启动 CRC 自检与 `.sha256` 核对；版本取自唯一版本源，打包按资产许可清单做门禁（公开包不含仅限非商业研究的资产）。
_Avoid_: 压缩包、打包目录、发布副本

**覆盖升级 (In-place Upgrade)**：
不先由用户手动卸载旧版即可用新发行包替换已安装版本：安装器自动识别旧版（含旧 Inno Setup 卸载项与新 NSIS 卸载项），沿用上次安装目录与权限模式，先同步调用旧卸载器清理旧载荷与旧卸载项再写入新版本，失败时中止而不混入新旧文件。
_Avoid_: 覆盖安装（仅指同目录重装）、强制重装

**FL 搜索路径登记 (FL Search Path Registration)**：
安装器经用户勾选授权（默认开启、可关闭）在 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List` 中把安装目录登记为 FL 的 VST3 搜索路径（`plugclass=7`、`selected=1`）：优先复用空闲自定义槽，绝不修改 `custom=0` 内建项；卸载只在槽位未被用户后续改动时按原样回滚。
_Avoid_: 改 FL 配置、自动扫描插件

**更新检查 (Update Check)**：
用户在设置抽屉「版本与更新」发起的手动触发检查：插件后台查询 GitHub Releases 最新正式版，发现更新后自动下载安装包与 `.sha256` 并校验 SHA-256；经用户点击安装后拉起带 `/WAIT_PID` 的外部安装器，由安装器等 FL Studio 退出后完成覆盖升级（不强制结束宿主进程）。
_Avoid_: 热更新、静默强杀更新
