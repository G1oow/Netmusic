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
对缓存音频做本地 BPM 与调性估计：优先用随插件分发的本地模型（Beat This! 估计 BPM、S-KEY 估计调性，ONNX Runtime 在本机推理），模型或运行库缺失、输入异常、音频过短/过静时，BPM 与调性各自回退到内置 DSP 估计；不联网、不改动音频文件。
_Avoid_: 检测、识别、扫描
