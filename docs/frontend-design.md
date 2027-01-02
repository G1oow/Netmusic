# Netmusic VST 前端设计规范

本文档定义 Netmusic VST 插件原生前端（Direct2D / DirectWrite / WIC）的设计语言、设计令牌、布局尺寸、组件样式、动效与交互规范，修改 UI 时以此为准。

- 架构背景见 [ADR 0006](adr/0006-native-d2d-ui.md)。
- 领域术语见 [CONTEXT.md](../CONTEXT.md)。
- 代码实现集中在 `src/plugin/ui/nativeui.cpp`（`Pal::*` 令牌、`ComputeLayout`、`Render*`、`SubclassProc`）。

---

## 1. 设计定位与风格原则

界面定位为**高反差工业黑胶 / 工作室硬件面板**，与宿主（FL Studio）深色工作流协调，同时避免「通用 AI 深色 SaaS」模板感：

- **哑光炭黑 + 石墨灰 + 暖纸白 + 极克制信号朱红**：主操作/强调只用一种高饱和强调色（信号朱红 `#E63B2E`，呼应网易云与硬件采样键），其余大面积保持无彩深灰与高对比纸白排版。
- **硬朗边角与结构线**：统一使用 `0–2px` 圆角、像素对齐 `1px` 结构描边、工业角标（`DrawCornerTicks`）与等宽技术标注（`CONSOLAS`）。
- **排版与结构承担视觉层次**：依靠字号/字重/颜色/留白和分区线建立层级，不靠发光、玻璃拟态或柔和阴影。
- **禁止事项（AI 模板味红线）**：
  - 禁止黑紫/蓝青 SaaS 配色、彩色渐变、发光光晕与毛玻璃背景；
  - 禁止 `8–32px` 大圆角卡片与胶囊式满屏 pill；禁止 `24–60px` 柔和投影（仅允许 `5px` 硬偏移实心阴影）；
  - 禁止装饰性 ICON 框（圆形 `♪` 图标框、方形 `↓` 图标框、圆形提示图标等）；
  - 禁止在 `Render*` 中硬编码新的基础颜色，必须引用 `Pal::*` 或从中派生；
  - 禁止每帧通过 `SetWindowPos`/`ShowWindow` 反复挪动 Win32 原生子窗口来做动画。

---

## 2. 颜色令牌（`Pal::*`）

定义位置：`src/plugin/ui/nativeui.cpp` 中 `namespace Pal`。

### 2.1 基础色阶

| 令牌 | 色值 | 用途 |
|---|---|---|
| `Pal::Bg` | `#0C0C0D` | 主窗口背景、窗口底色 |
| `Pal::Surface` | `#141416` | 卡片、状态条、横幅、输入区容器、次级按钮底 |
| `Pal::Elevated` | `#1B1B1F` | 悬停/按下/次级高亮底 |
| `Pal::InputWell` | `#09090A` | 凹槽输入框、芯片、数据框底色 |
| `Pal::Border` | `#2A2A2E` | 1px 分隔线与常规边框 |
| `Pal::BorderStrong` | `#4A4A52` | 强描边、次级按钮/悬停边框、滑块/刻度 |

### 2.2 文本色阶

| 令牌 | 色值 | 用途 |
|---|---|---|
| `Pal::TextPrimary` | `#F3F3EF` | 标题、品牌字标、主数值、关键标签 |
| `Pal::TextSecondary` | `#A4A4A0` | 正文、歌手名、说明、未激活标签 |
| `Pal::TextTertiary` | `#6B6B68` | 提示文本、等宽技术标注、占位符 |

### 2.3 强调与语义色

| 令牌 | 色值 | 用途 |
|---|---|---|
| `Pal::Accent` | `#E63B2E` | 主按钮（解析）、焦点边框、进度填充、激活斜纹悬停边框、顶栏红标 |
| `Pal::AccentStrong` | `#FF4F42` | 主按钮/保存按钮悬停态 |
| `Pal::AccentMuted` | `#E63B2E` @ 14% | 强调淡底（兼容保留，默认优先用实心块与 1px 线） |
| `Pal::OnAccent` | `#FFFFFF` | 强调色上的文字（主按钮、激活徽章） |
| `Pal::Success` | `#34D399` | 已登录方块、已缓存标签、保存成功、LED 就绪 |
| `Pal::Warning` | `#F5A623` | VIP/降级提示、WARN 横幅标签 |
| `Pal::Danger` | `#EF4444` | 错误横幅、清理缓存警告、保存失败 |

### 2.4 拖拽区斜纹专用色

| 令牌 | 色值 | 用途 |
|---|---|---|
| `Pal::StripeDark` | `#0B0B0C` | 斜纹深底、激活铭牌底 |
| `Pal::StripeLight` | `#ECECE7` | 斜纹浅条基础色（通过 `WithAlpha` 控透明度） |

### 2.5 结构派生色（局部面板）

| 场景 | 色值 | 说明 |
|---|---|---|
| 顶栏底 / 抽屉头 / 抽屉面板 | `#101012` / `#121214` | 与主背景形成 1 级阶梯 |
| URL 前缀区底 | `#121215` | 与 `InputWell` 区分 |
| 进度条轨道 | `#242428` | 3px 轨道底 |
| 拖拽区激活斜纹底 | `#0D0D0F` | 仅比待机 `#0E0E10`/`#131316` 略深 |
| 解析按钮禁用态 | 底 `#2D1B1A` / 字 `#8F6865` / 框 `#4A2826` | 降饱和朱红 |
| 清理缓存悬停 | 底 `#2A1416` / 框 `#4A2628` | 暗红底 |

---

## 3. 排版体系

`UiGraphics::Format(sizeDip, weight, flags)` 负责创建并缓存 `IDWriteTextFormat`。

### 3.1 字体族

- 界面字体：跟随 `config.font`，为空回退 `Segoe UI`；`zh-CN` 区域，CJK 由系统字体回退负责。
- **GDI 单字重家族名解析**：字体列表来自 `EnumFontFamiliesExW`，其中部分字重/字形是独立的 GDI 家族名（`MiSans Heavy`、`Segoe UI Semibold`、`Microsoft YaHei Light`、`MiSans-Regular` 等），而 DirectWrite 只识别排版家族（`MiSans` / `Segoe UI` / `Microsoft YaHei`）。`CreateTextFormat` 对未知家族名不报错，而是**静默回退默认字体**，导致 D2D 文本（抽屉预览、URL 框隐藏后的自绘文本等）与原生 `EDIT`/`COMBOBOX`（GDI `lfFaceName` 能选中该字面）字体不一致，切换时出现字体跳变。`UiGraphics::ResolveFamily()` 在 `Init()`/`SetFamily()` 时把选定名字解析为 `(DirectWrite 家族, 字重)`：先 `FindFamilyName` 直接命中；否则按 DWrite 家族名前缀 + 样式词（`Thin/ExtraLight/Light/SemiLight/Normal|Regular|Book/Medium/DemiBold|SemiBold/Bold/ExtraBold/Heavy|Black`，分隔符空格/`-`/`_`，兼容 GDI 31 字符截断的 `Semib`/`Semil` 前缀）匹配，命中后 `Format()` 对非 mono 文本统一使用该字重，从而与原生控件字面一致；日志记录 `event=font-family resolved=<家族> weight=<n> requested=<设定值>`。`Consolas`（`flags&32`）不受影响。
- 等宽字体：`flags` 含 `32`（mono）时强制使用 `Consolas`，用于版本号、`URL` 前缀、数字标签、技术标注与路径。
- 原生控件（`EDIT` / `COMBOBOX`）：`fontUi` 与 DirectWrite 排版一致使用 `config.font`（空则 `Segoe UI`），`lfWeight=FW_SEMIBOLD/NORMAL`，`CLEARTYPE_QUALITY`；单行链接框字号 `13px`，Cookie 多行框 `13px`，下拉项行高 `26px`（`OnMeasureItem`）、闭合项高与布局高 `34 DIP`（`CB_SETITEMHEIGHT(-1)`，窗口含边框物理高 `40px` @96 DPI）；抽屉内 Combo/Cookie/URL 的 D2D 占位预览统一使用 `kNativeStandInTextDip`（`13 DIP`）。

### 3.2 `flags` 位掩码

| 位 | 含义 |
|---|---|
| `1` | 自动换行（wrap） |
| `2` | 单行省略号裁剪（ellipsis） |
| `4` | 水平居中 |
| `8` | 垂直居中 |
| `16` | 右对齐 |
| `32` | 等宽 `Consolas` |

### 3.3 字号与字重层级

| 角色 | 字号 (DIP) | 字重 | 等宽 |
|---|---|---|---|
| 品牌字标 `NETMUSIC` | 14.5 | 800 | 否 |
| 曲目标题 | 18 | 700 | 否 |
| 空态主标题 | 16 | 700 | 否 |
| 拖拽区激活标题 | 13.5 | 700 | 否 |
| 抽屉面板标题 | 13 | 700 | 是 |
| 歌手 / 主正文 | 13 | 400 | 否 |
| 解析按钮 | 12.5 | 700 | 否 |
| 状态条阶段 / 空态标签 / Banner 正文 | 12 | 700 / 400 | 可选 |
| 设置按钮 / 粘贴按钮 / 抽屉分组标签 / 保存与清理按钮 | 11.5–12 | 600–700 | 否 |
| 提示说明 / 曲目备注 / 文件名 | 10.5–11.5 | 400 | 可选 |
| 版本标注 / 徽章 / 标签 / URL 前缀 | 9.5–10.5 | 600–700 | 是 |

---

## 4. 布局与网格规范

所有布局坐标为 **DIP（96 DPI 基准）**，运行时按 `scale = dpi / 96` 转换为像素。布局由 `ComputeLayout()` 统一计算所有 `r*` 矩形，命中检测（`HitTest`）与绘制读取同一组矩形。

### 4.1 窗口与边距

- 默认尺寸：`760 × 560`；最小约束：`560 × 460`（`EditorView::kMinWidth/kMinHeight`）。
- 主水平外边距：`pad = 16`。
- 主要间距阶梯：`4 / 6 / 8 / 10 / 12 / 14 / 16` DIP；列表项/区块垂直间隔 `12–16`。

### 4.2 主界面自上而下分区

| 区块 | 位置/高度 | 关键尺寸 |
|---|---|---|
| 顶栏 `Topbar` | `y=0..48` | 品牌 X=16；竖分隔线 X=brandRight+12；**页签 `解析` / `节拍`** 紧随分隔线（每个宽 ≥58、高 28、间距 6，激活页签 `Surface` 底 + `BorderStrong` 1px 边框 + 底部 2px 朱红条，悬停 `Elevated`）；版本标注（文案取自构建生成的 `NETMUSIC_VERSION_STRING` 宏，不在源码硬编码版本）：放得下时 `VST3 // <版本>`（当前 `VST3 // 0.1.0`），放不下退化为纯版本号，再放不下则隐藏（不参与命中测试）；左边缘为最后一个页签右 `+12`（紧凑页签时 `+8`），右边缘与缩放步进器左留 `8` 余量；字号 `10px / 400`、等宽 `Consolas`、垂直居中（flags `8 | 32`），颜色 `Pal::TextTertiary`；`设置` 按钮高 28、宽 ≥58；登录状态块距设置 8；缩放步进器位于登录状态块左侧 10，`−`/`+` 按钮 24×24，数值框（等宽 `100%`）宽 ≥42、高 28。**窄窗/高缩放降级**：顶栏按可用 DIP 宽度在方案表中自动选第一套放得下的方案（隐藏品牌与版本 → 紧凑页签/设置/缩放按钮 → 登录块缩短或隐藏 → 紧凑间距），保证页签、缩放步进器、设置与登录块矩形两两不相交；有效宽度过小（如 `560×460 @150%`、320px、240px）时退化为按权重分配的结构性不相交应急布局（`topbarEmergency`），可见控件永不被遮挡，点击命中与实际可见矩形一致 |
| 搜索行 `Search` | `top=62`，高 `38` | 输入框最小宽 `110`、高 `38`；`URL` 前缀宽 `40`；`×` 清除热区 `24×24`；`粘贴` 宽 ≥62；`解析` 宽 ≥78；三块水平间距各 `6`；原生 `EDIT` 覆盖框内绝大部分（左=前缀+2、右=框右−30、上下各缩 4，高 30 DIP）；该 EDIT 以 `ES_MULTILINE | ES_AUTOHSCROLL`（无 `ES_WANTRETURN`）模拟单行并用 `EM_SETRECTNP` 垂直居中文本（左右内边距 8/6 DIP、上内边距 `(h − tmHeight)/2`），空态占位文案由 EDIT 子类 `WM_PAINT` 用同一字体与格式矩形自绘（仅未聚焦且为空时显示），不再使用原生 cue banner；**悬停整框（含原生 EDIT 区域）时边框切换为 `Pal::Accent` 1.5px 并叠加 3 层外扩 1px 橙红光晕**（偏移 1/2/3 DIP，`WithAlpha(Pal::Accent, 0.34/0.17/0.07)`） |
| 状态条 `Status`（仅 `busy`） | 紧接搜索行下 `+12`，高 `52` | 左侧 `3px` 朱红竖条；进度轨位于 `top+35..38`（高 `3px`）；取消按钮高 `26` |
| 横幅 `Banner`（可选） | 状态条/搜索行下 | 最小高 `36`，上限 `150`；左侧 `3px` 语义色条 + 58px 标签列；右侧关闭热区 `22×20` |
| 主内容区 | 剩余可用高度 `avail`（最小 `120`） | 见下述待机/已解析面板 |
| 底部栏 `Footer` | 贴底高 `26` | 左：5×5 状态方块 + 状态文本（56% 宽）；右：运行时目录等宽右对齐 |

### 4.3 待机面板（无曲目）

- 面板高 `clamp(126, (avail-12)*0.47, 188)`，内边距 `20`，四角 `7px` 角标。
- 内部自上而下：`01 // STANDBY`（左）与 `NETEASE AUDIO DECK`（右）→ 主标题 → 2 行内说明 → 底部规格分隔线（`FORMAT: ORIGINAL · DRAG: CF_HDROP · PASS-THROUGH: 2 IN / 2 OUT`）。

### 4.4 已解析曲目卡（`hasTrack`）

- 卡片高度 `max(cover 112 + 28, 信息列高 + 26, 124)`，上限 `avail - 110`。
- 左侧 `2px` 朱红竖条 + 四角角标；封面 `112×112`（距左/上 `14`，垂直居中），封面右下角叠放品质徽章。
- 信息列 `infoX = pad + 14 + 112 + 16`：标签（`01 // TRACK LOADED`）→ 标题（最多 2 行，高 22–46）→ 歌手 → 专辑（`ALBUM //`）→ 元信息芯片行（时长、大小、已缓存、降级）→ 可选备注。
- 芯片：底 `InputWell`、`1px` 边框、高 `19`、水平内边距 `7`、间距 `6`。

### 4.5 拖拽区（`Drop Zone`）

- 紧接曲目卡/待机面板下方 `+12`，延伸至内容区底部，最小高 `72`。
- 激活态中央铭牌：宽 `clamp(200, max(360, zoneW*0.58), zoneW-28)`；高 `clamp(48, idealH, zoneH-16)`（`zoneH < 118` 时 `idealH=64`，否则 `96`）。
- 铭牌硬偏移阴影 `(+5, +5)` 纯黑 72%；内部文件条高 `28`（紧凑态 `24`），底 `Pal::Surface` + 顶 `1px` 分隔线。
- 铭牌内排布：标签栏（`拖拽区` 左，`DRAG READY`/`CLICK / DRAG`/`COPIED`/`DRAGGING` 标签右）→ 说明行（≥118 高时显示）→ 文件条（左文件名，右大小）。

### 4.6 设置抽屉（`Drawer`）

- 宽度 `min(346, W * 0.88)`，头部高 `48`，主体水平内边距 `18`。
- 自顶向下：`01 登录态 Cookie`（标签行右侧 `扫码按钮`；编辑框高 84 + 提示；扫码激活时提示下方追加二维码块）→ `02 音质档位`（Combo 高 34 + 提示）→ `03 界面字体`（Combo 高 34 + 提示）→ `04  运行时目录`（标签 + 只读等宽路径框 + 下方数据目录提示行，见下）→ `05  版本与更新`（标签行右侧当前版本号 + 状态文案行 + 版本更新动作按钮，见下）→ 按钮行（`保存设置` 56% / `清理缓存` 44%，间距 10，高 34，始终位于抽屉内容底部）→ 保存状态文本。
- 运行时数据目录块（`04  运行时目录`）：标签左对齐 `11.5px / 700` `Pal::TextPrimary`；其下只读等宽框 `rDataBox`（圆角 `2`、底 `Pal::InputWell`、`1px` `Pal::Border`，高 `max(30, 文本高 + 14)`，文本 `10.5px / 400` 等宽 `Consolas` `Pal::TextSecondary`，左右内边距 `9`、上下 `7`，不可编辑也不参与命中测试）；框下提示行 `rDataNote`（提示为空时不占位，高 `max(14, 文本高)`，`10.5px / 400` 单行省略 + 垂直居中，默认 `Pal::TextTertiary`，**不可写时改 `Pal::Danger`**）。提示与模式在插件创建时计算一次并写日志 `event=data-dir mode=<override|installed|repo> writable=<0|1> warn=<0|1> pathHex=<hex> noteHex=<hex>`（UTF-8 hex，不落明文路径）。四种提示文案：不可写 `目录不可写：登录态、缓存与日志可能无法保存`（`warn=1`）；`override`（`NETMUSIC_DATA_DIR` 生效）`由 NETMUSIC_DATA_DIR 指定（测试/自定义）`；`installed`（安装/分发版，数据目录 `%LOCALAPPDATA%\NetmusicVST`）`安装版默认数据目录（含明文登录态，请勿分享）`；`repo`（开发构建，仓库 `.runtime`）`开发构建：仓库 .runtime 目录`。
- 版本与更新块（`05  版本与更新`）：标签 `05  版本与更新` 左对齐 `11.5px / 700` `Pal::TextPrimary`，同行右侧 `rUpdateVersion` 显示 `当前版本 v<NETMUSIC_VERSION_UTF8>`（`10.5px / 400` 右对齐 `Pal::TextTertiary`）；下方 `rUpdateStatus` 状态文案行（`10.5px / 400` `Pal::TextSecondary`，最大高 34 DIP、超长自动截断加省略号 `…` 防溢出；普通态 `Pal::TextSecondary`、检查中/下载中 `Pal::Accent`、已最新或已就绪校验通过 `Pal::Success`、错误 `Pal::Danger`）；其下动作按钮 `rUpdateBtn`（宽 `min(bw, max(120, (bw-10)*0.56))`、高 34，样式与 `保存设置` 主按钮一致：底 `Pal::Accent`、悬停 `Pal::AccentStrong`、字 `Pal::OnAccent`、禁用底 `Hex(0x2D1B1A)` 字 `Hex(0x8F6865)`——与文件内既有主按钮禁用色保持一致）。状态机 `UpdateState`：`Idle`（按钮「检查更新」，初始状态文案「尚未检查更新」）→ `Checking`（「正在检查…」禁用）→ `UpToDate`「已是最新版本」/`Ahead`「当前版本高于最新发布版」（按钮「检查更新」）或发现新版自动进入 `Downloading`（「取消下载」，状态行 `发现新版本 vX.Y.Z，正在下载 NN%（已下载 / 总量）`，尺寸格式化走现有 `FormatBytes`）→ `Cancelling`（「正在取消…」禁用）或 `ReadyToInstall`（「安装更新」，提示已通过 SHA-256 校验）或 `Error`（「重试更新」，红色中文错误摘要）。点击「安装更新」先在 UI 线程 `VerifyDownloadedPackage` 现场重算磁盘文件 CNG SHA-256 比对，再只读注册表安装记录调 `LaunchInstaller`（`ShellExecuteW` 带 `/WAIT_PID=<FL PID>`、不加静默参数）；拉起成功进入 `Launched`（按钮「安装器运行中」禁用，状态提示保存工程后退出 FL Studio）。后台 `UpdateContext` 持有互斥量保护的 `pending` 队列 + `Http::CancelToken` + 代际 `token`（初始 0，每次启动/停止自增），worker 通过 `PostMessageW(hwnd, kMsgUpdate, 0, 0)`（`WM_APP + 0x80`，lParam=0 纯唤醒）通知 UI 线程 `DrainUpdatePending()` 取批处理并在 `OnUpdateMessage` 校验 `token == updateToken` 后更新状态；伪造外部 `kMsgUpdate` 消息只能排空 worker 队列更新文字，绝不触发下载或拉起安装器（拉起只在鼠标点击命中 `WUpdateAction` 的分支）。日志记 `event=update-check` / `update-download` / `update-launch` / `update-cancel`（不记 Cookie）。关闭抽屉不取消检查/下载；`ShutdownCore` 调 `StopUpdateThread(true)` 先 `cancel.Cancel()` 再有界等待（最长 3s）worker 结束并 join，超时则 detach（worker 只持有 `shared_ptr<UpdateContext>` 与原始 HWND 发 `PostMessageW`、不访问 `Impl`，剩余 `pending` 消息由 `~UpdateContext` 释放，旧窗口销毁时系统清理其 `WM_APP` 队列消息）。
- 扫码登录按钮（`WQrLogin`）：位于 `01 登录态 Cookie` 标签行右侧，高 22、宽 ≥72；次级按钮态（`Bg` 底 + `BorderStrong` 1px 框，悬停 `Elevated` + `Accent` 框 + `TextPrimary` 字，按下 `+1px`）。文案：`Idle` 为 `扫码登录`，`Loading` 为 `获取中…`（禁用态 `TextTertiary`，不响应点击），其它激活状态为 `刷新二维码`。点击触发 `StartQrLogin()`（后台线程取 `unikey` 并每 2s 轮询），日志 `event=qr-start`。
- 扫码登录块（仅 `qrState != Idle` 时占位）：`Waiting` / `Scanned` 且二维码可用时显示 `144×144` 白底方框（`#FFFFFF` 底 + `BorderStrong` 1px 框 + 4 模块静区 + `#0C0C0D` 深色模块，与右侧 12px 间距文案列并排）；`Loading` / `Expired` / `Confirmed` / `Error` 或编码失败时不显示方框，只占一块状态文案（`rQrStatus`：状态标题 + 说明）。状态标题语义色：等待 `TextPrimary`、已扫码 `Accent`、成功 `Success`、过期 `Warning`、失败 `Danger`、加载中 `TextSecondary`；说明统一 `10.5px / 400` `TextSecondary`，块高度随文案撑开抽屉滚动高度。
  - 状态文案：`Loading`「正在获取登录二维码…」；`Waiting`「请扫码登录」+ 用 App 扫一扫并在手机确认的说明；`Scanned`「已扫码，请在手机上确认」；`Confirmed`「扫码登录成功」+ 已保存到 `config.json`；`Expired`「二维码已过期」；`Error`「获取二维码失败」+ 服务端/风控原因（如 8821 行为验证、-462 环境风险）。
  - 确认成功：写入 `config.cookie` → 保存到运行时数据目录的 `config.json`（开发构建为仓库 `.runtime`，安装版为 `%LOCALAPPDATA%\NetmusicVST`）→ Cookie 编辑框与顶栏「已设置登录态」同步更新；保存状态行显示 `扫码登录成功 · 已保存登录态`（`Success`），日志 `event=qr-login ok=1`。
- 抽屉布局与滚动：QR 状态变化与抽屉开关先 `layoutDirty = true` → `EnsureLayout()` → `UpdateChildren()`（避免 D2D 色块与原生子窗口错位），关闭抽屉重置 QR 状态并重算布局；原生子控件（Cookie `EDIT`、关闭态 `ComboBox`）上的 `WM_MOUSEWHEEL` 在抽屉打开时转发给抽屉滚动（展开的 ComboBox 仍优先滚列表），滚动变化记录 `event=drawer-scroll y=<n> max=<n>`。`drawerScroll` 与 `drawerScrollMax` 统一按 `DrawerScrollSnapped` 量化到**整设备像素**（QR 自动滚动与「改用粘贴 Cookie」定位同样量化），被裁剪/贴边或吸附到同一像素时不触发 `UpdateChildren`/重绘，避免文字亚像素相位逐次变化而反复灰度重栅格化。
- 子控件完整可见才显示：抽屉打开且滑入动画结束后，原生子控件（Cookie EDIT、关闭态 ComboBox）仅当其完整矩形（扣除 `drawerScroll` 后）位于抽屉主体 `[rDrawerHeader.bottom, H]` 内时才以原生窗口显示；部分露出时隐藏原生控件、改由 D2D 在 `bodyClip` 内绘制预览，因此任何滚动位置下抽屉头部与「关闭」按钮都不会被遮挡、始终可点。抽屉内动作按钮（含 `保存设置`、`清理缓存`、扫码按钮、「改用粘贴 Cookie」引导按钮与 `05` 版本更新按钮 `WUpdateAction`）的命中测试同样要求完整位于该区间（部分被裁或落在窗口外不可点）。隐藏/收起当前持焦的抽屉子控件时把焦点交还插件内：解析页聚焦链接 EDIT，否则聚焦宿主子窗口（`ReturnDrawerFocusToPlugin`），关闭抽屉后 `GetFocus()` 仍在插件子窗口内。部分隐藏时的 Cookie D2D 预览在每次 `Render` 实时读取控件文本，并按 `EM_SETMARGINS` 相同的 `8 DIP` 左右内边距、`kNativeStandInTextDip`（13 DIP）字号与 `Pal::TextPrimary` 绘制，与原生可见状态切换时不跳变。
- **原生窗口零冗余移动/重设格式**：`MoveDip` 先读 `GetWindowRect` 并与目标屏幕像素矩形（经宿主 `ClientToScreen` 原点换算）比较，完全一致则跳过 `SetWindowPos`（不触发多余 `WM_WINDOWPOSCHANGED`/`WM_PAINT`）；`ApplyLinkEditFormatting` 仅在计算出的 `linkFmtRectPx` 变化时才发 `EM_SETRECTNP` 与擦除 `InvalidateRect`（`ApplyFonts` 换字体重置该缓存）。
- Cookie 编辑框与滑块：Cookie `EDIT` 不带 `WS_VSCROLL`（消除暗框内常驻的系统浅色原生滚动条与 D2D 预览无滚动条导致的宽度跳变），保留 `ES_AUTOVSCROLL`（键盘/光标移动自动滚入可见区）与 `ES_WANTRETURN` 多行输入；抽屉打开时滚轮继续滚抽屉（展开态 ComboBox 滚列表）。内容超出窗口高度时右侧显示 `3px` 滑块，滑块左右边界与上下边界均按 `snapPx` 对齐整设备像素且至少 1 像素宽/高（颜色 `Pal::BorderStrong`）。关闭抽屉会取消并重置扫码流程（日志 `event=qr-cancel`），但**不取消**「版本与更新」的检查或下载任务（重开抽屉可看到最新进度/就绪态）。

### 4.7 界面缩放（`config.zoom`）

- 范围 `80–150`（整数百分比，步进 `10`，默认 `100`），保存在运行时数据目录的 `config.json` 的 `"zoom"` 字段；非法值回退 `100`。
- 有效缩放系数 `scale = (dpi / 96) × (zoom / 100)`，统一作用于：布局 `W/H = px / scale`、鼠标坐标换算 `px / scale`、`MoveDip` 原生控件定位与尺寸、`HFONT` 字号（`MulDiv(sizeDip, EffDpi, 96)`）、D2D 渲染目标 `SetDpi(EffDpi)`、Combo 行高与 EDIT 内边距。
- 顶栏控件（`rZoomOut` / `rZoomValue` / `rZoomIn`）：悬停/按下沿用次级按钮态（`Elevated` / `Surface` + 按下 `+1px`）；到达边界（`80%`/`150%`）时对应按钮文字降为 `TextTertiary` 且不响应点击。
- 点击即时生效（`ApplyZoom`：重算 `SyncScale` → `ApplyControlMetrics` → `ApplyFonts` → `EnsureLayout` → `UpdateChildren` → 重绘），footer 提示 `界面缩放 N%`，日志 `event=zoom value=<N> layout=<W>x<H> px=<pxW>x<pxH>`；保存失败回退并显示错误横幅。
- 宽度方向防重叠：顶栏按 §4.2 方案降级、节拍页按 §4.8 切换堆叠布局，`560×460 @150%` 等最小窗口 + 高缩放组合下页签/缩放步进器/设置/登录块与 BPM/调性/状态/提示/按钮矩形两两不相交；窗口高度不足时主内容区按可用高度收缩/裁剪（不重叠摆放），调大宿主窗口即可完整显示；抽屉内容超出高度时用滚轮滚动查看。

### 4.8 节拍页（`page == 1`，顶栏「节拍」页签）

- 进入方式：顶栏页签切换（`SwitchPage(1)`，日志 `event=page value=1`）。节拍页**不显示**搜索行、状态条、曲目卡与拖拽区；URL 原生 `EDIT` 隐藏（`UpdateChildren` 仅在 `page == 0` 显示链接框），`焦点` 回到宿主窗口。横幅（Banner）与页脚在节拍页照常显示。
- 面板 `rBeatPanel`：`{pad, contentTop, W-pad, contentBottom}`，最小高 `232`；`Surface` 底 + `Border` 1px 边框 + 左侧 2px 朱红竖条 + 7px 角标。
- 面板内自上而下：`02 // BEAT & KEY`（左）/ `LOCAL ANALYSIS`（右）→ 曲目标题行（`标题 — 歌手`，单行省略）→ 1px 分隔线 → 大号等宽 BPM 数值（`46px / 800`，1 位小数如 `120.1`，无结果时 `--`）+ `BPM` 单位标注 → 右侧 `KEY // 调性` 标签与调性值（`20px / 700`，如 `C 大调`、`F# 小调`）→ 状态行（未解析 / 本地分析中… / 分析完成 · 本地模型估计，半速/倍速可能有两种解读，请与曲目核对 / 分析失败：<原因>，颜色分别 `TextTertiary` / `TextSecondary` / `Success` / `Danger`）→ 提示行（`按钮把 BPM（1 位小数）写入剪贴板：FL Studio 速度显示处双击 → Ctrl+V → 回车。`）。
- 窄窗堆叠（`beatLayoutStacked`）：当 BPM 数值行三项测量宽度之和超过面板内宽（`560px @150%` 等窄有效宽度）时，调性块移到 BPM 行下方单独成行；此时 BPM/单位/调性/状态/提示/按钮矩形仍两两不相交、位于面板内且不越过页脚。按钮行在超窄面板内按比例收缩；横幅显示时仅页脚带以上的可见矩形可点击（点页脚带不会触发复制）。
- 按钮行贴面板底部（距底 20）：主按钮 `复制 BPM`（`Accent` 底 + `OnAccent` 字，宽 ≥132，无结果时禁用态沿用解析按钮的暗朱红 `#2D1B1A`/`#8F6865`/`#4A2826`；点击后 1.2s 内文案变为 `已复制 BPM`）+ 次级按钮 `重新分析`（宽 ≥96，分析中显示 `分析中…` 且不可点）。
- 调性名称：12 个音名（`C, C#, D, D#, E, F, F#, G, G#, A, A#, B`）+ ` 大调` / ` 小调`。
- 数据来源：本地模型分析（Beat This! / MusicalKeyCNN，见 ADR 0008 / 0010；不可用时回退 ADR 0007 的 DSP）。分析在后台线程运行，成功/失败写入日志 `event=analysis ok=1 bpm=<原始两位小数> bpmInt=<取整> tonic=<0-11> minor=<0|1> cached=<0|1> key=<名称>` / `event=analysis ok=0 error=<原因>`；分析结果旁挂缓存文件 `<音频文件名>.analysis.txt`（`version=5`、`source=model`、`models=<模型指纹>`，与音频同目录，`ClearCache` 一并清除），版本、模型指纹或音频尺寸变化时自动失效重算。
- BPM 保留 1 位小数展示与复制（`%.1f`，如 `120.1`；缓存与日志另存两位小数原始值 `bpm` 与取整值 `bpmInt`），估计值折叠进 `85–185` BPM 区间以消除半速/倍速歧义；调性由 MusicalKeyCNN 模型给出，模型不可用时回退 DSP（4096 点 FFT 峰值 chroma + Krumhansl-Kessler 调性轮廓）。

---

## 5. 形状、描边与装饰

- **圆角**：按钮、输入框、标签统一 `2px`（`FillRound`/`StrokeRound` 半径 `2`），其余区域 `0px` 直角。禁止 >2px 圆角（除旧兼容外不再使用）。
- **描边宽度**：
  - 常规边框与分隔线：`1px`；
  - 焦点/激活边框：`1.5px`；
  - 悬停/拖拽高亮：`1.5–2px`。
- **状态表达**：用 `3px` 左侧色条（横幅、状态条）+ `1px` 边框 + 标签/色块，不使用发光光晕或彩色投影；唯一例外是 URL 输入框悬停的橙色主题 Glow（见 4.2）。
- **角标**：卡片/空态面板/顶角使用 `7px` 长 `1px` 宽的 `DrawCornerTicks`，仅作工业测绘感点缀。
- **按钮按压反馈**：按下时 `top/bottom +1px`（`pr.top += 1.f` 类似），不使用缩放/弹跳动画。
- **无 ICON 框原则**：顶栏不使用图标框，空态不用圆框 `♪`，拖拽区不用 `↓` 方框，横幅不用圆形 `!`/`i` 图标。状态指示用 `5×5` 方块 LED 或小文字标签替代。

---

## 6. 动效与渲染性能规范

### 6.1 拖拽区斜纹滚动（`kTimerDropAnim`）

| 参数 | 规范值 |
|---|---|
| 斜纹角度与方向 | 45° 反斜线（`\`）；相位增加时自上而下滚动 |
| 斜纹周期 `kStripePeriodY` | `28` DIP（未解析态同为 28，但为静态） |
| 线宽 | `periodY * 0.5 * 0.70710678`（保证正投影宽度等于半周期） |
| 待机态（未解析） | 静态斜纹：底 `#0E0E10`、亮 `#131316`，虚线边框，文字 `拖拽区 // STANDBY` |
| 激活态（解析成功） | 底 `#0D0D0F`、亮色 `WithAlpha(Pal::StripeLight, 0.08f)`；悬停/拖拽时 `0.14f` |
| 滚动速度 | 默认 `28 px/s`；悬停 `48 px/s`；拖拽中 `72 px/s` |
| 刷新节拍 | 16 ms 定时器；用 `QueryPerformanceCounter`（`NowSeconds`）算 `dt`，限制最大步长 `0.1s`。相位与 `dropAnimTicks` 计数每次 tick 都推进（离屏快照与 T10 计数依赖它），但**主窗口置脏限频**到 `kStripePaintIntervalSec = 0.04s`（≤25 fps，28 px/s 下每步约 1.1 DIP），到间隔时只 `InvalidateRect` 拖拽区 `rDropZone` 的整像素矩形（外扩 2 px 余量并与客户区相交），不再整窗置脏（Issue #24：宿主 UI 线程上每次置脏都是一次同步 `EndDraw`/`Present`） |
| 启停 | `SyncDropTimer()`：`hasTrack && !trFilePath.empty()` 时启动，清理缓存/销毁时停止；`page != 0` 或抽屉动画/打开时停表（节拍页与抽屉期间计数完全不动） |

### 6.2 设置抽屉过渡动画（`kTimerDrawer`）

- 时长：`max(0.06s, 0.19s × |target - from|)`（随距离自适应）。
- 缓动：三次方 ease-out（`1 - (1-k)^3`），`NowSeconds()`（QPC）按真实时间推进，丢帧不改变总时长。
- 节拍：15 ms `SetTimer`；动画期间 `timeBeginPeriod(1)`（结束/销毁时配对 `timeEndPeriod(1)`），避免 `WM_TIMER` 被 15.6 ms 系统节拍量化。每帧 `RedrawWindow(RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE | RDW_NOCHILDREN)` 立即出帧（不等队列），末帧重绘含子窗口。
- 斜纹定时器（`kTimerDropAnim`）在 `animating || drawerAnim >= 0.999` 时跳过相位推进与重绘，避免与抽屉动画重复 `InvalidateRect`。
- **防卡顿核心规则**：动画期间**不移动/不显示**抽屉内的原生 Win32 子窗口；`UpdateChildren()` 仅在非动画且 `settingsOpen && !animating && drawerAnim >= 0.999`（`DrawerControlsReady()`）时显示真实 `EDIT`/`COMBOBOX`；动画过程由 D2D 直接绘制占位预览（Cookie 文本预览、Combo 当前文本 + 矢量折线箭头，预览几何与 `PaintComboField` 完全同参：同字号 `kNativeStandInTextDip=13` DIP、同内边距/颜色/箭头位置，并按原生窗口物理高补齐 `extraDip` 使文字与箭头中线逐像素对齐）。**URL 输入框的 `EDIT` 在抽屉打开期间整体隐藏**（`DrawerHidesLinkEdit()` = `page == 0 && (animating || drawerAnim > 0.001)`）：原生子窗口永远画在父窗口 D2D 之上，而宿主 `WS_CLIPCHILDREN` 会让父窗口完全不重绘子窗口矩形，所以任何区域裁剪（曾用的 `SetWindowRgn`）都会把旧像素留在抽屉上方、遮住抽屉内容；改为隐藏控件 + `RenderSearch` 用 D2D 绘制同一文本框内容（`Pal::TextPrimary` / 空态 `Pal::TextTertiary` 占位，左内边距 8 DIP、`kNativeStandInTextDip` 13 DIP `400` `2|8`），抽屉在同一帧后绘制自然覆盖重叠部分；关闭抽屉动画结束的 `UpdateChildren()` 再恢复控件（已输入内容由控件自身保留）；抽屉遮罩上点击 URL 框先关闭抽屉，动画结束后由 `pendingLinkFocus/pendingLinkX/Y` 调 `FocusEditAt()` 定位光标。
- 遮罩：`#000000` @ `0.68 × a` 全屏压暗；抽屉从右侧 `W - drawerWidth × a` 滑入。
- **像素对齐**：`RenderDrawer` 只把动画中的滑动偏移 `round((drawerX - closedX) * scale) / scale` 量化到整设备像素（静止时几何保持原值）——否则每帧的亚像素偏移会让 DirectWrite 每帧重栅格化字形（字距在词内抖动，且在 ClearType/灰度抗锯齿间反复切换），也就是滑动时「字体反复跳 / 重新栅格化」的根因。

### 6.3 渲染性能约束

- 每帧通过 `ScopedSolidBrush` 复用 `ID2D1HwndRenderTarget` 绑定的唯一 `ID2D1SolidColorBrush`（只做 `SetColor`），禁止在绘制辅助函数内每帧创建/销毁画刷。
- 使用 `D2D1_PRESENT_OPTIONS_NONE`（与显示器垂直同步同步呈现）：抽屉动画每 15 ms 出帧，若用 `IMMEDIATELY` 会与 60 Hz 刷新错拍而产生不规则闪烁/撕裂。
- `ID2D1StrokeStyle* dashStyle`、所有 `IDWriteTextFormat`、封面位图均缓存复用；仅在 `D2DERR_RECREATE_TARGET` 时重建。
- `DrawUiText` / `Measure` 共用线程级 `IDWriteTextLayout` 缓存（键 = `IDWriteTextFormat*` + 文本 + 矩形宽高按 `1/64 DIP` 量化，上限 512 条，随 `ClearFormats()` 清空）：动画期间整页每帧重绘只复用已有 layout，不逐帧重新排版（shaping + 断行）。缓存满 512 条时按 `EvictSomeTextLayouts(128)` **部分淘汰**其中一批（按 `std::map` 键序首部 128 条，逐条 `Release` 并 erase），不再一次全清导致下一帧整页重建 layout 的周期性尖峰。
- 局部置脏：`Render(rt)` 仍始终完整绘制整帧（离屏快照 `WriteSnapshot`、`SampleMainCoverPixelsForTest`、`kMsgMainFrameTest` 与普通 `WM_PAINT` 路径完全一致），定时器只缩小 `InvalidateRect` 的区域——`kTimerDropAnim` 置脏拖拽区 `rDropZone` 的整像素矩形（限频见 §6.1），`kTimerProgress`（33 ms，`busy && indeterminate`）只置脏不确定进度滑块所在的 `rProgressTrack` 整像素矩形（外扩 2 px），不置脏整窗。
- 封面解码：`DecodeImageBytes` 在后台线程解码，原始长边 `> 512` 时先用 `IWICBitmapScaler`（`WICBitmapInterpolationModeFant`）等比缩放到长边 `512`（3000×3000 → 512×512，像素缓冲 36 MB → ~1 MB），再转 BGRA 预乘 `CopyPixels`，`outW/outH` 与返回像素一致；长边 `≤ 512` 的小图严格保持原尺寸原像素不缩放。
- 构建必须为 Release（`/O2 /DNDEBUG /DRELEASE=1`）；性能问题应先排查上述渲染/子窗口操作，而非归因于 Debug/Release。

---

## 7. 交互规范

### 7.1 鼠标与热区

- 命中顺序（`HitTest`）：抽屉层（`WScrim` → `WSettingsClose` → `WUpdateAction` → `WSave` → `WClearCache` → `WQrLogin` → `WQrCookieGuide` → `WCookieBox`）→ 主界面（`WTabParse` → `WTabBeat` → `WZoomOut` → `WZoomIn` → `WSettings` → `page == 0`：`WParse` → `WPaste` → `WClear` → `WLinkBox` → `WCancel` → `WDrop`；`page == 1`：`WBeatCopy` → `WBeatRetry` → `WBannerClose`）。
- 指针样式（`WM_SETCURSOR` + `CursorFor`）：
  - 可点击控件：`IDC_HAND`；
  - 输入框整区（`WLinkBox`、`WCookieBox`）：`IDC_IBEAM`。
- **URL 输入框整框可点**：原生 `EDIT` 覆盖 URL 框内大部分面积（前缀右侧到 `×` 左侧、上下各留 4 DIP，高 30 DIP），点框内文字区即原生 EDIT 命中；`WLinkBox` 仍覆盖前缀 `URL` 和余下边距，点击后聚焦 `editLink`，用 `EM_CHARFROMPOS` / `EM_SETSEL` 根据鼠标 X/Y 将插入符定位到对应字符（点击左/右端则定位首/尾）；Cookie 输入框同理。链接框 EDIT 为 `ES_MULTILINE | ES_AUTOHSCROLL`（无 `ES_WANTRETURN`、无滚动条），长链接单行横向滚动（`EM_GETLINECOUNT == 1`），`ApplyLinkEditFormatting()` 通过 `EM_SETRECTNP` 设置左右边距与垂直居中，占位文案（`kLinkPlaceholder`）在 `WM_PAINT` 中用 `fontUi` 在格式矩形内 `DrawTextW` 绘制：与输入文字同字体、同矩形，因此提示与文字位置完全一致；占位仅在文本为空且未聚焦时显示（聚焦/输入后随 `EN_CHANGE`、`WM_SETFOCUS`/`WM_KILLFOCUS` 触发的 `InvalidateRect(editLink)` 更新）。
- `WClear`（仅输入非空时生效）清空输入并将焦点移回 `editLink`。
- 悬停状态仅在变化时触发重绘（`UpdateHover` / `OnMouseLeave`）。URL 框悬停由原生 `EDIT` 子类转发 `WM_MOUSEMOVE`/`WM_MOUSELEAVE`（用 `GetCursorPos` 换算到宿主坐标再 `UpdateHover`，整框统一 `WLinkBox`），避免指针进入输入区时悬停态丢失；`OnMouseLeave` 也按真实光标位置复核。

### 7.2 键盘与剪贴板

- 原生 `EDIT`（链接框与 Cookie 框）通过 `SubclassProc` 显式支持：
  - `Ctrl+A` 全选（`EM_SETSEL(0, -1)`）：`WM_KEYDOWN` 用 `GetKeyState | GetAsyncKeyState` 判定 Ctrl/Alt，同时支持翻译后的 `WM_CHAR 0x01` 兜底（宿主吞掉 `WM_KEYDOWN` 时仍生效）；链接框双击同样全选。
  - `Ctrl+C` / `Ctrl+X` / `Ctrl+V` / `Ctrl+Z`（发送 `WM_COPY`/`WM_CUT`/`WM_PASTE`/`WM_UNDO`）
  - 拦截对应 `WM_CHAR` 控制字符（`0x03`/`0x16`/`0x18`/`0x1A`）防止提示音。
- **宿主热键抢占防护（FL Studio 的 `TranslateAccelerator`/全局热键）**：FL 的消息循环在分发前处理加速键，会把聚焦 EDIT 的 `Ctrl+A`（以及 `Ctrl+C/X/V/Z`）和 `Enter`/`Backspace`/`Delete` 直接透传给 FL 主窗口，`SubclassProc` 收不到 `WM_KEYDOWN`。因此 `NativeUi::Create` 安装**线程级 `WH_KEYBOARD` 钩子**（`SetWindowsHookExW(WH_KEYBOARD, &KeyboardHookProc, nullptr, GetCurrentThreadId())`，`Destroy` 时 `UnhookWindowsHookEx`；同一 UI 线程多实例共享 `HookOwners`/`HookHandle`，全部销毁才卸载；安装结果记 `event=keyboard-hook ok=1|0`）。钩子在线程从队列取键消息时、宿主的加速键处理之前运行：记录 Ctrl/Alt 按下状态；若 `GetFocus()` 为 `editLink`/`editCookie` 且无 Alt：
  - `Ctrl+A/C/X/V/Z` → 本地执行 `EM_SETSEL(0,-1)` / `WM_COPY` / `WM_CUT` / `WM_PASTE` / `WM_UNDO`；
  - `Backspace` → 向聚焦 EDIT 回放 `WM_CHAR '\b'`（原生单行/多行 EDIT 的退格都走该字符）；
  - `Delete` → 回放 `WM_KEYDOWN VK_DELETE`；
  - `Enter` → 链接框经 `PostMessageW(hwnd, kMsgLinkEnter, …)` 在钩子外调用 `StartResolve()`（避免在钩子内同步启动工作线程）；Cookie 多行框回放 `WM_CHAR '\r'` 插入换行；
  - 命中后返回 `1` 吞掉原始按键，宿主收不到该键；焦点不在本插件输入框时直接 `CallNextHookEx` 放行。链接框的 `WM_CHAR '\r'/'\n'/'\t'` 被 `SubclassProc` 拦截，保持单行语义。
- 钩子细节：修饰键用 `GetKeyState(VK_CONTROL/VK_MENU)` 判定（外部释放 Ctrl 后立即恢复普通字符输入，不卡在组合键状态）；输入法组字中（`ImmGetCompositionStringW` 的 `GCS_COMPSTR`/`GCS_COMPATTR` 非空，或候选窗/候选列表打开）`Backspace`/`Enter` 直接放行给 IME，不吞键也不回放，组字结束或 IME 已消费该键后恢复保护；`SubclassProc` 与钩子共用同一动作表，钩子回放不会重复插入字符（IME 回车/退格与外部 Ctrl 释放均有回归断言）。
- 链接框 `Enter` 触发 `StartResolve()`；`Esc` 关闭抽屉/隐藏横幅。
- 链接框拦截 `WM_PASTE`：读取剪贴板文本并用 `SanitizeSingleLine` 清洗为单行（换行/制表转空格 + Trim）后再 `EM_REPLACESEL`。
- 「粘贴」按钮（`PasteLinkAction`）：读取剪贴板 `CF_UNICODETEXT`，清洗后填入 URL 框，焦点与插入符置尾；剪贴板为空或不可读时显示提示横幅并聚焦输入框。
- 组合框（品质/字体）：`CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED`，子类化拦截点击/Enter/Space/F4/上下键展开；`OnMeasureItem` 行高 `lround(26*scale)`、`CB_SETITEMHEIGHT(-1)` 闭合项高 `34 DIP`（布局高 34 DIP、窗口含边框物理高 40 DIP @96 DPI）。自绘列表项使用 `brushElevated`（`#18181B`）底 / 选中 `brushSel` 底 + 左侧 `3px` 朱红竖条 + 亮字。**闭合选择字段统一由 `PaintComboField` 绘制**（`WM_PAINT`、`WM_PRINTCLIENT` 与 `OnDrawItem` 的 `itemID == -1` 共用，`WM_ERASEBKGND` 拦截）：`#18181B` 满铺背景、`Pal::Border`（聚焦 `Pal::Accent`）1px 边框、`Pal::TextPrimary` 文本（左内边距 `kComboTextInsetDip=10` DIP、右留 `kComboArrowZoneDip=26` DIP）、右侧唯一一枚折线箭头（`kComboArrowCenterDip=15`、`kComboArrowHalfDip=4`、线宽 `kComboChevronStrokeDip=1.3` DIP），不再让 Windows 浅色主题下拉箭头按钮露出形成亮块/双箭头；展开态下 `WM_PAINT` 只覆盖列表框 `hwndList` 顶边以上的选择字段区域。展开的 `WM_MOUSEWHEEL` 由组合框子类与下拉列表子类接管（`ScrollComboList`：`CB_GETCOMBOBOXINFO` 取 `hwndList`，按可见行数用 `LB_SETTOPINDEX` 每次滚动 `min(3, visible/3)` 行），并优先于抽屉滚轮处理。

### 7.3 拖拽区

- 待机态（未解析）：仅展示提示文案，不可交互。
- 激活态（解析成功且缓存文件存在）提供两种交互：
  - **单击**：`WM_LBUTTONDOWN` 记录按下点并捕获鼠标；`WM_LBUTTONUP` 时位移未超过系统拖动阈值（`SM_CXDRAG` / `SM_CYDRAG`）→ `CopyDropFileToClipboard()` 调用 `Drag::CopyFilesToClipboard` 将缓存音频以 `CF_HDROP` + `Preferred DropEffect = COPY` 写入剪贴板（等价资源管理器「复制文件」，可在 FL Studio 轨道/播放列表 `Ctrl+V` 粘贴）；footer 提示 `已复制音频文件到剪贴板 · 在 FL Studio 轨道按 Ctrl+V 粘贴`，铭牌标签 `COPIED` 显示 1.2s，日志 `event=copy-file ok=1 file=<名>`。
  - **按住拖拽**：`WM_MOUSEMOVE` 位移超过阈值 → 释放捕获并 `StartDrag()` 走 OLE 拖拽（`Drag::DoDragFiles`），数据格式 `CF_HDROP` + `Preferred DropEffect = COPY`。
  - 两条路径共用 `ValidateDropFile()`：文件必须存在且位于运行时数据目录 `cache\` 之内（以 `CacheDir()` 归一路径前缀 + 分隔符边界、大小写不敏感比较；开发构建即仓库 `.runtime\cache`，安装版为 `%LOCALAPPDATA%\NetmusicVST\cache`），否则拒绝并横幅提示。
- 拖拽期间 `dragging=true`：斜纹加速至 `72 px/s`，铭牌标签变为 `DRAGGING`，底部状态提示同步更新；悬停标签 `CLICK / DRAG`。
- 宿主动作说明：VST3 与 FL Studio 不提供「直接写入宿主空轨道/Playlist」接口，单击落地为本地剪贴板文件（`CF_HDROP`），不模拟宿主窗口操作。

### 7.4 状态与反馈

- 主状态机：`待机` → `解析中`（阶段：解析链接 / 获取曲目详情 / 获取音频地址 / 下载音频，可取消）→ `成功`（曲目卡 + 激活拖拽区 + 封面后台加载）→ `失败/警告/信息`（横幅 + footer 状态）。
- 成功态：隐藏横幅，footer 显示 `解析完成 · 可将音频拖入 FL Studio`，启动拖拽区斜纹定时器。
- 取消/失败分类（`cancel`/`vip`/`busy`/`parse`/`api`/`network`/`download`）各自映射对应横幅等级（0 错误 / 1 警告 / 2 信息）与 footer 文案。
- 进度：下载阶段显示百分比与字节数（等宽）；未知总量时显示 28% 宽的不确定滑块（1150ms 周期）。

### 7.5 节拍页交互

- 页签点击：`WTabParse` / `WTabBeat` 在 `WM_LBUTTONUP` 时调用 `SwitchPage()`；切页清空 `hover` / `active`，重算布局并同步子窗口可见性。切到节拍页且已有曲目、尚未分析时自动开始分析。
- `复制 BPM`（`WBeatCopy`）：仅当 `beatState == Done` 时可命中；`CopyBpmAction()` 把 1 位小数的 BPM 文本（如 `120.1`）以 `CF_UNICODETEXT` 写入剪贴板，页脚提示 `已复制 BPM <n> · 在 FL Studio 速度显示处双击后 Ctrl+V 粘贴`，日志 `event=copy-bpm ok=1 value=<n>`；无结果时横幅提示 `尚无 BPM 结果 · 请先在「解析」页解析曲目`（分析中提示 `BPM 分析中，请稍候`），日志 `event=copy-bpm ok=0 reason=none`；剪贴板失败时错误横幅 + `event=copy-bpm ok=0 reason=clipboard`。
- `重新分析`（`WBeatRetry`）：`StartAnalysis(true)` 跳过旁挂缓存强制重算，日志 `event=analysis-start force=1`。
- 解析成功（`OnFetchResult` 成功分支）后自动触发一次分析（`event=analysis-start`）；切换曲目/重新解析时递增 `beatToken`，旧线程结果按 token 丢弃，取消标志在解码循环内检查。
- 不做宿主窗口自动化：VST3 没有写宿主 tempo 的接口，插件只把 BPM 放入剪贴板，由用户在 FL Studio 速度显示处双击粘贴。

---

## 8. 资源与验证规范

- 字体族动态枚举（`fonts.cpp`，`EnumFontFamiliesExW`），切换后通过 `ApplyFonts()` 重建 `HFONT` 与 `IDWriteTextFormat` 缓存；`UiGraphics::ResolveFamily()` 将 GDI 单字重家族名解析为 DirectWrite 家族 + 字重（`event=font-family resolved=<家族> weight=<n> requested=<设定值>`）。
- 封面：后台线程 WinHTTP 下载 + WIC 解码（BGRA 预乘；长边 `> 512` 的封面解码时等比缩放到长边 `512`，见 §6.3），主线程建位图并按位图实际尺寸居中方形裁切（`PushAxisAlignedClip`）；无封面时显示 `Pal::InputWell` 底 + 对角细线 + `COVER` 标注。
- 封面渲染域与恢复：封面位图按渲染域隔离（主窗口渲染目标与离屏快照目标各自建立位图，重建目标时释放缓存），宽图水平居中裁切、竖图垂直居中裁切（不拉伸）；主窗口真实像素读回与离屏快照像素一致；`EndDraw` 非 `D2DERR_RECREATE_TARGET` 失败会记录日志并释放渲染目标与封面缓存，下一帧重建后恢复绘制，`D2DERR_RECREATE_TARGET` 路径同样重建恢复。
- 快照与回归验证（`build/editortest.exe`）：
  - 设置 `NETMUSIC_BRIDGE_LOG` 记录 `native-create/layout/fonts/controls/native-ready/keyboard-hook/open-settings/saveSettings/clearCache/fetchResult/drag-*/copy-file/zoom/snapshot` 等事件；
  - `NETMUSIC_SNAPSHOT` 写出待机态 PNG（`build/native-ui-snapshot.png`）；
  - 通过真实 `IComponent::setState` 恢复隔离 cache 目录内的合成 WAV（`applyLocalTrackOnMain`，`event=state-restore ok=1 cache=1 hasTrack=1`，不使用已删除的 `kMsgPreviewTrack` 后门）触发解析成功态，两次采样 `build/native-ui-active.png` 应不同，验证斜纹滚动生效；
  - 验证原生 `EDIT`/`ComboBox` 数量与抽屉开关可见性、`CF_HDROP` 数据对象（`Drag::CreateDataObject` 与单击复制后的剪贴板 `CF_HDROP`）；
  - 原生子控件真实像素验证（`CaptureNativeChildPixels`）：对真实子窗口 HWND 取 `PrintWindow`（回退 `WM_PRINTCLIENT`）像素，断言控件处于可见状态、哨兵色未被覆盖、与背景的对比墨迹像素达到阈值（关闭态质量 ComboBox、显示中的分享链接 EDIT，以及 `WM_DRAWITEM` owner-draw 字段的实心深底 + 亮色文字）；它与**离屏快照**（`NETMUSIC_SNAPSHOT` 经 WIC 写出的 PNG）严格区分——离屏快照只渲染 D2D 内容（封面、自绘文本与色块），不包含原生 EDIT/ComboBox 像素，也不包含 Cookie 文本，因此不能用离屏快照替代原生子控件的真实像素断言。
  - 字体解析：断言日志 `event=font-family resolved=<家族> weight=<字重> requested=<设定字体>`；当前配置为 `MiSans Heavy` 时断言 `resolved=MiSans weight=900`（防止 GDI 单字重家族名在 DirectWrite 静默回退默认字体）；
  - URL 框：原生 `EDIT` 高度 ≥ 28 px 且 `ES_MULTILINE | ES_AUTOHSCROLL`、无 `ES_WANTRETURN`；`EM_GETRECT().left ≥ 6`、`top ≥ 3`（垂直居中 + 左右边距）；长链接 `EM_GETLINECOUNT == 1`（不换行）；点击前缀/边距（宿主 `WLinkBox` 命中）后 `GetFocus() == editLink`；`WM_CHAR 0x01` 触发全选；宿主窗口挂 `Ctrl+A`/`Backspace`/`Delete`/`Enter` 加速键时用 `SendInput` 注入，断言全选与退格/删除生效、Enter 触发 `event=fetchResult`，且加速键回调命中 0 次（验证线程 `WH_KEYBOARD` 钩子先于宿主抢占）；`SetCursorPos` 到 EDIT 上并发送 `WM_MOUSEMOVE` 后快照与待机快照不同（橙色 Glow 生效），移到别处+`WM_MOUSELEAVE` 后快照恢复；打开设置抽屉时链接 `EDIT` 隐藏（`visibleLinkEdits == 0`、`GetWindowRgn == ERROR` 无残留区域）且文本保留，抽屉打开期间快照随 URL 文本变化（证明文本改由 D2D 绘制、不会被原生控件盖住抽屉），关闭后链接 `EDIT` 恢复可见；点击抽屉遮罩上的 URL 框关闭抽屉并在动画结束后聚焦 `editLink`；字体 ComboBox 展开后向组合框/下拉列表发送 `WM_MOUSEWHEEL` 会改变 `LB_GETTOPINDEX`；
  - 单击拖拽区中心：日志出现 `event=copy-file ok=1`，不出现 `event=drag-start`，剪贴板 `CF_HDROP` 暴露缓存路径；
  - 节拍页（`build/editortest.exe`）：`startBeatFromLocalWav` 先经真实 `IComponent::setState` 恢复隔离 cache 内的合成 WAV，再用 `kMsgPage` 走 `SwitchPage` 切页并触发自动分析（不使用已删除的 `kMsgBeatTest` 后门）；断言 `event=page value=1`、`event=beat-page copy=<x>,<y>,<w>,<h>`、`event=analysis ok=1`（合成 120 BPM C 大调 WAV，见 `tools/testwav/testwav.h`）；节拍页 URL `EDIT` 隐藏（`visibleLinkEdits == 0`）；写出 `build/native-ui-beat.png`；按日志像素矩形点击复制按钮后断言 `event=copy-bpm ok=1 value=120.0` 且剪贴板 `CF_UNICODETEXT == "120.0"`（BPM 保留 1 位小数，模型估计 120 BPM 精确为 `120.0`）；`kMsgPage 0` 切回解析页后 URL `EDIT` 恢复可见；
  - `kMsgZoom`（±1 步 = ±10%，不写 config）：`event=zoom value=110 layout=713x510 px=784x561`，EDIT 高度随缩放变化；`-1` 步恢复 `layout=784x561`。
  - 扫码登录（`build/editortest.exe`）：不使用状态注入钩子（`kMsgQrTest`/`kMsgQrStart`/`ApplyQrTestHook` 已删除），改为真实点击「扫码登录 / 刷新二维码」按钮并配合本地回环 HTTP（仅测试模式 `NETMUSIC_API_BASE`）脚本化响应驱动全流程：`801→802→803`（多行 `Set-Cookie` 首行带含逗号 `Expires` 的无关 Cookie）断言隔离 `config.json` 写入正确登录 Cookie、Cookie EDIT 回填、顶栏登录态更新、`event=qr-login ok=1` 且全日志不含 Cookie 明文/hex；二维码矩阵绘于抽屉可视区内；向 Cookie `EDIT` 发送 `WM_MOUSEWHEEL` 断言 `event=drawer-scroll y>0` 且原生控件随滚动上移；`801→802→8821` 与 HTTP 非 200 body 带 `8821`/`-462` 进入中文风控 `Error` 态并展示「改用粘贴 Cookie」按钮（自动滚动保证完整位于 `[header.bottom, H]` 内，含 `560×460 @150%` 小窗高缩放），真实点击后 `GetFocus()==editCookie` 且 `event=qr-cookie-guide focus=1 visible=1`；`801→800` 过期后刷新重取新 key；超长 unikey 编码失败进入终态 `Error` 且取消轮询（2.5s 内 0 次轮询请求）；连续刷新两次并立即关闭重开只生效最新代际、重开后 Cookie EDIT 位置与首次打开一致（`layoutDirty`/`EnsureLayout` 顺序回归）；测试结束恢复原始 Cookie（真实点击保存 + 还原 `config.json` 字节）与非持久化缩放。

---

## 9. 修改前端时的检查清单

- [ ] 新增颜色只从 `Pal::*` 派生，未在 `Render*` 里引入未经规范的随机色值/渐变/发光。
- [ ] 未重新引入大圆角（>2px）、胶囊按钮、柔和投影或装饰性 ICON 框。
- [ ] 布局改动同步更新 `ComputeLayout()` 与 `HitTest()`，热区不小于可视控件范围。
- [ ] 输入框支持整框点击（原生 `EDIT` 覆盖框内大部分 + `WLinkBox` 覆盖前缀/边距）、单行语义与垂直居中（`EM_SETRECTNP` / 自绘占位；占位与文字同矩形同字体）、`Ctrl+A/C/X/V/Z` 与 `Enter/Backspace/Delete`（`WM_CHAR 0x01` 兜底 + 线程 `WH_KEYBOARD` 钩子回放并防宿主加速键抢占），粘贴路径经过单行清洗。
- [ ] 拖拽区单击复制 `CF_HDROP` 到剪贴板、按住超过拖动阈值才进入 OLE 拖拽，两条路径共用缓存目录校验。
- [ ] 动效使用高精度计时与立即绘制、缓存画刷与 `IDWriteTextLayout`；动画位移按整设备像素对齐（避免逐帧重栅格化字形）；动画期间不每帧移动原生子窗口，不让斜纹定时器与抽屉动画重复重绘。
- [ ] 缩放改动同步覆盖布局、鼠标换算、原生控件尺寸/字号、D2D `SetDpi`、Combo 行高与 EDIT 内边距，并写入 `config.zoom`。
- [ ] 运行 `node scripts/build.mjs`、`build\probe.exe`、`build\editortest.exe` 全部通过，并检查新快照。
- [ ] 节拍页：页签切换走 `SwitchPage()` 并隐藏解析页原生控件；BPM/调性只来自本地分析线程（token 防串台、销毁时 join）；`复制 BPM` 写入 `CF_UNICODETEXT` 并记录 `event=copy-bpm`；新增颜色仅引用 `Pal::*` 或既有禁用/暗红派生色。
- [ ] 设置抽屉扫码登录：按钮 `WQrLogin` 在 `ComputeLayout()`/`HitTest()` 与绘制同步；二维码仅由本地 `QrCode::Encode()` 生成（内容 `https://music.163.com/login?codekey=<unikey>`），QR 走旧版明文 `/api/login/qrcode/*`（`QrHeaders()` 固定 `Cookie: os=pc; appver=2.9.7` + Chrome/125，不发送已保存登录态；weapi 通道会在 802→803 触发 8821），803 时从 `Set-Cookie` 取 `MUSIC_U`/`__csrf` 写 `config.json` 并同步编辑框/顶栏；`qrToken` 防串台、关闭抽屉/重试取消 worker 并不阻塞 UI 线程（未结束则 detach），销毁时有界等待后回收；每次抽屉/QR 状态变化先 `EnsureLayout()` 再 `UpdateChildren()`，原生子控件滚轮转发给抽屉；Cookie 值不写日志，快照 PNG 不包含 Cookie 文本；扫码登录由真实按钮点击 + 本地 HTTP 脚本化序列覆盖 803/8821/800/编码失败/非 200 风控码/小窗高缩放引导点击，已删测试消息 ID（`0x63`/`0x67`/`0x69`/`0x6B`）在 TestMode 与非测试生产模式下均断言返回 0 且不改变状态或配置、插件二进制扫描不含假 Cookie/旧测试曲目哨兵。
- [ ] 确认 `git status` 未纳入 `.toolchain/`、`.runtime/`、`dist/`、`build/`。
- [ ] 窄窗高缩放：顶栏降级方案与节拍页堆叠布局在 5 宽度 × 8 缩放 × 2 页面下矩形两两不相交、不越过页脚，命中与可见矩形一致。
- [ ] 抽屉：原生子控件仅完整位于 `[header.bottom, H]` 时显示；任意滚动位置关闭按钮可点；关闭/隐藏持焦子控件后焦点留在插件子窗口内；输入法组字期间 Backspace/Enter 不被钩子吞掉。
- [ ] 原生子控件真实像素断言与离屏快照断言都通过，不把离屏快照当作原生子控件或 Cookie 内容的覆盖证据。
