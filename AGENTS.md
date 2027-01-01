# AGENTS.md — Netmusic VST

VST3 插件：输入网易云音乐分享链接 → 解析 → 下载音频（FLAC / 320k MP3，原格式，不转 WAV）→ 展示曲目信息 → 从「拖拽区」把音频拖进 FL Studio 轨道；设置抽屉可粘贴 Cookie 或使用内置二维码扫码登录获取登录态；顶栏「节拍」页展示本地模型估计的 BPM 与调性，并把 BPM 复制到剪贴板供 FL Studio 速度显示粘贴。
领域术语见 [CONTEXT.md](CONTEXT.md)，架构与范围决策见 [docs/adr/](docs/adr/)，前端视觉/交互规范见 [docs/frontend-design.md](docs/frontend-design.md)。

## 硬约束

- **依赖与工具链只允许装在仓库目录内**：全部放 `/.toolchain/`（已 gitignore）。禁止 winget / VS 安装器 / 全局 npm 等写入系统目录（本机也无管理员权限）。
- **运行时数据只放 `/.runtime/`**（已 gitignore）：`config.json`（含**明文**登录态 `MUSIC_U`，字段 `cookie` / `quality`（`lossless`|`exhigh`|`standard`）/ `font` / `zoom`；JSON 损坏时备份为 `config.json.corrupt-<timestamp>` 并提示，不静默丢登录态）、`cache/<songId>/<歌手 - 标题> [<档位>].<ext>`（档位标签 `lossless` / `320k` / `128k` / `<N>k` / `<ext>-<N>k`）与同目录 `<音频文件名>.meta.txt`（`ext/quality/size/md5` 缓存元数据；缺失、档位不符或大小/MD5 不符即视为缓存未命中并重下）、同目录分析旁挂缓存 `<音频文件名>.analysis.txt`（见节拍分析）、`logs/plugin.log`（编辑器诊断日志，追加写入）。找不到仓库标记（`AGENTS.md`）时回退 `%LOCALAPPDATA%\NetmusicVST\`；`NETMUSIC_DATA_DIR` 可覆盖数据目录（隔离测试用；生产环境同样生效，慎设）。
- **Git**：远端只允许 `main` 与 `dev`；提交只在本地 `dev`；推送任何分支（含 `dev`）、任何 PR/MR 与任何远端 Issue 操作均需用户当次明确同意（ADR 0005 的「免确认自动推 dev」授权已废止，见该 ADR）；推送 `main`、force push、删分支/标签必须当次确认。不建其它分支。
- **不修改 `1.js`**：网易云接口参考实现，原样保留在仓库根。
- 提交前检查 `git status`，确认 `.toolchain/`、`.runtime/`、`dist/`、`build/` 未被纳入。
- **模型许可**：随包资产与许可由 `scripts/bundle-assets.mjs` 单一声明驱动并强制复制（8 个许可/来源文件：ONNX Runtime LICENSE + ThirdPartyNotices、VST3 SDK MIT、Beat This! MIT、MusicalKeyCNN MIT 声明 + cnn-rs LICENSE/ROSA LICENSE/SOURCE.md），任一许可文件缺失构建直接报错退出。`beat_this_small0.onnx`、`keynet.onnx`（MusicalKeyCNN）与 `onnxruntime.dll` 均允许公开与商业再分发（`redistribution: 'allowed'`、`commercialUse: true`）；旧 `skey.onnx`（权重仅限非商业研究）已淘汰，仓库内 notices 已删除，构建时自动清理 dist/build 残留。MusicalKeyCNN 训练数据含 GiantSteps MTG / Beatport EDM Key Dataset（标注 CC BY-SA 4.0）的许可 caveat 见 ADR 0010。`node scripts/build.mjs --commercial`（或 `NETMUSIC_COMMERCIAL_BUILD=1`）保留为通用过滤门禁（按 `redistribution` / `nonCommercialOnly` 过滤与清理，当前清单下无被排除项）。

## 工具链（repo-local，`.toolchain/`）

`node scripts/bootstrap-toolchain.mjs` 幂等安装（完整校验通过则跳过；下载统一写 `.part`、curl `--fail`、sha256 校验不符先删坏缓存再重下，解压/整理在 `.toolchain` 同卷 `_bootstrap_tmp_*` 暂存后原子落位；默认缓存放 `$PI_SCRATCH_DIR/netmusic-toolchain-cache`，可用 `NETMUSIC_TOOLCHAIN_DIR` / `NETMUSIC_TOOLCHAIN_CACHE_DIR` 覆盖；`--self-test` 离线自检路径映射/哈希自愈/代理参数）。系统/环境代理解析后对所有下载显式传给 `curl --proxy`。

| 组件 | 版本 | 路径 | 来源 |
|---|---|---|---|
| LLVM（`clang-cl.exe` / `lld-link.exe` / `llvm-readobj` 等） | 23.1.7 `x86_64-pc-windows-msvc` | `.toolchain/llvm/` | GitHub release `clang+llvm-23.1.7-x86_64-pc-windows-msvc.tar.xz` 经 `gh-proxy.org`（NJU 已滚动下架 23.1.7；sha256 `3e54d032…eac0` 经官方 attestation 核对） |
| MSVC CRT + Windows SDK（`/winsysroot` 布局） | xwin `0.10.0`（MSVC 14.44.17.14、SDK 10.0.26100） | `.toolchain/xwin/` → `VC/Tools/MSVC/14.44.17.14/{include,lib/x64}`、`Windows Kits/10/{Include,Lib}/10.0.26100/{ucrt,um,shared,winrt}` | `xwin 0.10.0 splat --use-winsysroot-style --preserve-ms-arch-notation --disable-symlinks --arch x86_64`；归档 sha256 固定，完成判定要求关键 MSVC/SDK 头/库齐全 + `.netmusic-xwin-complete.json` 标记有效 |
| VST3 SDK（include 根） | SDK 3.8.1（固定 commit：`vst3_public_sdk` `586dc5e6`、`vst3_base` `fcf9da0b`、`vst3_pluginterfaces` `4f547e8e`） | `.toolchain/vst3sdk/` → `public.sdk/…`, `base/…`, `pluginterfaces/…` | steinbergmedia 三子仓 `<commit>.tar.gz`（经 `gh-proxy.org`，commit 与 sha256 双固定）；解压后顶层目录重排为 `.toolchain/vst3sdk/{public.sdk,base,pluginterfaces}`，完成判定校验三目录关键文件 + `.netmusic-vst3-pins.json` 固定版本标记有效 |
| ONNX Runtime（`onnxruntime.dll`，MIT） | 1.22.0 `win-x64` | `.toolchain/onnxruntime/{bin/onnxruntime.dll,include/}` | NuGet `Microsoft.ML.OnnxRuntime`（`bootstrap-toolchain.mjs` 解包） |
| 分析模型（ONNX）与许可 | `beat_this_small0.onnx` 10.5 MB（**代码与权重 MIT**）、`keynet.onnx` 1.85 MB（MusicalKeyCNN，**MIT 声明**；训练数据 caveat 见 ADR 0010） | `.toolchain/models/`；许可在 `.toolchain/licenses/`（`beat-this-LICENSE.txt`、`musical-key-cnn-LICENSE.txt`、`musical-key-cnn-rs-LICENSE.txt`、`musical-key-cnn-rs-LICENSE-ROSA.txt`、`musical-key-cnn-rs-SOURCE.md`、`evidence/`） | Beat This!：HuggingFace `nilsbc/beat-this-onnx`（rev `0d66b58e`）；keynet：`padenot/musical-key-cnn-rs`（rev `24594152`，MIT 导出）；许可文本 pin 到 `a1ex90/MusicalKeyCNN` rev `fa12f1c4` 等；全部固定 URL + sha256 校验 |

运行时前提：Windows 自带组件——Direct2D / DirectWrite / WIC（`d2d1.dll` / `dwrite.dll` / `windowscodecs.dll`）与 Media Foundation（`mfplat.dll` / `mfreadwrite.dll`，FLAC/MP3 解码，Win10+ 系统组件）；插件不需要 WebView2 Runtime。**bundle 内附带 `onnxruntime.dll`（MIT，12.4 MB）与两个 ONNX 模型（约 11.8 MB：`beat_this_small0.onnx` 10.5 MB + `keynet.onnx` 1.85 MB）**（`Contents/x86_64-win/onnxruntime.dll`、`Contents/Resources/*.onnx`，见 ADR 0008 / 0010）；`onnxruntime.dll` 由插件运行时 `LoadLibraryExW` 从插件目录动态加载（不链接 import lib、不装系统组件），缺失/失败时回退内置 DSP（见 ADR 0007）。

## 构建 / 验证

```powershell
node scripts/bootstrap-toolchain.mjs [--self-test]  # 幂等安装；--self-test 离线自检不下载
node scripts/build.mjs [--force] [--test] [--commercial] [--self-test]
  # 增量构建 dist/Netmusic.vst3 与 build/{probe,nettest,editortest}.exe；
  # --force 全量重编；--commercial 通用许可过滤（当前无被排除项）；--test 构建后依次跑
  # probe / nettest selftest / editortest；--self-test 离线自检构建脚本逻辑
node scripts/build.mjs --test          # 统一测试命令（构建 + 上述三项测试，全部通过才退出 0）
build\probe.exe                        # 冒烟宿主：导出符号→工厂→类信息→createInstance→总线→接口→process 直通
build\nettest.exe <cmd>                # 后端：parse/detail/url/fetch/paths/config/clear-cache/cfgtest/analyzetest/onnxtest/rsa/aes/analyze/beatgen/logmel/keycqt/qr/qrkey/qrcheck/setcookie/selftest（以无参数 usage 为准）
build\editortest.exe                   # 编辑器宿主（自动设 NETMUSIC_EDITOR_TEST=1 与隔离 NETMUSIC_DATA_DIR）：createView→attached→原生 UI 渲染/布局/字体/控件/设置抽屉/快照/真实像素/遮罩/键盘钩子/IME + CF_HDROP + 单击复制 + 缩放 + 节拍页 + 扫码登录 + 工程状态与多实例回归
```

- 产物：`dist/Netmusic.vst3/Contents/x86_64-win/Netmusic.vst3`（纯原生 UI）+ 同目录 `onnxruntime.dll` + `Contents/Resources/{beat_this_small0.onnx,keynet.onnx}`（`build/models/`、`build/onnxruntime.dll` 为测试副本）+ `Contents/Resources/licenses/<许可文件>`。`build.mjs` 按 `scripts/bundle-assets.mjs` 清单复制，目标内容相同（大小 + sha256）则跳过复制，**缺源模型或许可文件直接报错退出**，并按 `OBSOLETE_BUNDLE_FILES` / `OBSOLETE_TEST_FILES` 清除旧 S-KEY 残留（dist 与 build）；复制位于编译链接之后，覆盖/链接目标被宿主占用时输出中文处理指引并以非零退出。`dist/` 与 `build/` 均不入库。
- `editortest.exe` 设置 `NETMUSIC_BRIDGE_LOG=build\editortest-bridge.log`（插件把 `attached/com/native-create/layout/fonts/controls/native-ready/open-settings/saveSettings/clearCache/fetchResult/drag-*/snapshot/page/beat-page/analysis-start/analysis/copy-bpm` 等事件写入该日志）与 `NETMUSIC_SNAPSHOT=build\native-ui-snapshot.png`（首帧后用 WIC 写出 PNG），并验证原生 EDIT/ComboBox 控件、设置抽屉开关、字体数量、快照非空、CF_HDROP 与节拍页（合成 120 BPM C 大调 WAV → `event=analysis ok=1` → 点击复制按钮 → 剪贴板 `120.0`，快照 `build\native-ui-beat.png`）。
- `editortest.exe` 另外验证设置抽屉扫码登录（全部真实 UI 路径，不再用状态注入钩子）：通过真实 `WM_LBUTTONDOWN/UP` 点击抽屉按钮并配合本地回环 HTTP（测试模式 `NETMUSIC_API_BASE`）驱动 `801→802→803`（多行 `Set-Cookie` 首行为带逗号 `Expires` 的无关 Cookie）断言隔离 `config.json` 写入正确 `MUSIC_U`/`__csrf`、Cookie 编辑框回填、顶栏登录态更新、`event=qr-login ok=1` 且全日志不含 Cookie 值明文或 hex；`801→802→8821`（及 HTTP 非 200 body 带 `8821`/`-462`）进入 `Error` 且 `qrRiskControl=1`（标题「触发风控验证（8821）」/「触发风控拦截（-462）」），抽屉自动滚动使「改用粘贴 Cookie」按钮（`WQrCookieGuide`/`rQrCookieBtn`）完整落入 `[header.bottom, H]`（含 `560×460 @150%` 小窗高缩放），真实点击后日志 `event=qr-cookie-guide focus=1 visible=1` 且 `GetFocus()==editCookie`；`801→800` 过期与刷新重取 key；超长 unikey 编码失败（`event=qr-key ok=0 encode-failed`）进入终态 `Error` 并取消 worker（轮询数恒 0）；连续刷新两次并立即关开抽屉只生效最新代际且无布局残留；向 Cookie EDIT 发 `WM_MOUSEWHEEL` 断言 `event=drawer-scroll` 且子控件上移，关闭重开布局/位置一致；已移除 `kMsgPreviewTrack`(0x63)/`kMsgBeatTest`(0x67)/`kMsgQrTest`(0x69)/`kMsgQrStart`(0x6B) 与 `ApplyQrTestHook`（在 TestMode 与生产模式下发送这些 ID 均返回 0、不改变曲目/QR/页面/配置），插件二进制扫描不含假 Cookie 与旧测试曲目哨兵（旧预览/节拍测试改经真实 `IComponent::setState` 恢复隔离 cache 内合成 WAV；保留 TestMode 门控的 `kMsgQueueBeatResultTest` `0x7E` 仅做 T13 乱序队列测试）。扫码状态统一经 UI 线程 `OnQrMessage`（`DrainQrPending` 队列与已注册 `kMsgQr` 共用），拒绝非当前 `qrToken` 与 `Idle`/`Confirmed`/`Error` 终态后的消息。
- 在 FL 里加载：FL Plugin Manager 添加自定义 VST3 搜索路径 `<repo>\dist`（一次性）。注意该自定义路径必须登记为 VST3 类型：FL 的界面添加搜索路径默认当作 VST2（`plugclass=0`，只扫 `.dll`），需把注册表 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\plugclass` 改为 7（与 `C:\Program Files\Common Files\VST3\` 那条一致）并 `selected=1`，然后重新扫描；扫描日志在 `G:\FL25\setting\FL Studio\Support\Logs\PluginManager v1.8.1.5589.log`，插件记录写到 `...\Plugin database\Installed\Effects\VST3\Netmusic.fst`。
- 构建脚本行为：编译输出先写 `<name>.obj.tmp`，成功后原子改名为 `<name>.obj` 并写 `<name>.obj.deps.json`（`/showIncludes` 记录的全部头文件 + 编译参数哈希），源文件、任一所含头文件（含测试辅助头与第三方 SDK 头）更新或参数哈希变化才重编（`--force` 全量）。单个编译失败会终止其余编译子进程、清理全部 `*.obj.tmp` 并以非零退出（旧 `.obj` 保持原样，不留半截目标）。MSVC 工具集与 Windows SDK 版本目录按数值版本排序取最高有效版本。`--self-test` 离线自检版本排序、依赖判定、`/showIncludes` 解析、原子复制与许可/资产清单逻辑。
- 环境变量：`NETMUSIC_DATA_DIR`（数据目录覆盖）、`NETMUSIC_EDITOR_TEST=1`（测试模式：启用测试钩子消息与 API 基址覆盖；生产不设时所有测试钩子被忽略）、`NETMUSIC_API_BASE`（**仅当测试模式开启且为 `http://` 回环地址时生效，生产与任意非回环地址一律忽略**）、`NETMUSIC_BRIDGE_LOG`（编辑器诊断日志路径）、`NETMUSIC_SNAPSHOT`（首帧 PNG 输出路径）、`NETMUSIC_MODELS_DIR`、`NETMUSIC_ONNXRUNTIME_DLL`（模型/运行库路径覆盖，指向空目录可强制 DSP 回退）、`NETMUSIC_TOOLCHAIN_DIR` / `NETMUSIC_TOOLCHAIN_CACHE_DIR`（工具链与缓存在仓库外时由引导脚本使用）。
- 测试后门收敛：已删除 `kMsgPreviewTrack`(0x63)/`kMsgBeatTest`(0x67)/`kMsgQrTest`(0x69)/`kMsgQrStart`(0x6B) 与 `ApplyQrTestHook`；保留的测试钩子消息（`kMsgZoom` 0x64、`kMsgPage` 0x66、`kMsgLayoutRects` 0x75、`kMsgQueueBeatResultTest` 0x7E 等）全部受 `Runtime::TestMode()`（`NETMUSIC_EDITOR_TEST=1`）门控，非测试模式返回 0 且无副作用/无日志；`editortest` 含生产门控断言（不设测试模式时钩子被忽略、真实 `.runtime` 配置与缓存不被改动）。

编译/链接要点（`scripts/build.mjs`）：
- 编译：`clang-cl /c /std:c++20 /EHsc /MT /O2 /utf-8`，`/imsvc` 指向 xwin 的 MSVC + ucrt/um/shared/winrt；`/I .toolchain/vst3sdk`；`/DRELEASE=1`（`base/source/fdebug.h` 强制要求 DEVELOPMENT/RELEASE/NDEBUG 之一）。
- 链接：`lld-link /DLL /OPT:REF /OPT:ICF /NOIMPLIB`，`/LIBPATH` 指向 xwin 的 `lib/x64`、`ucrt/x64`、`um/x64`；系统库含 `d2d1.lib`、`dwrite.lib`、`windowscodecs.lib`（原生 UI）、`winmm.lib`（抽屉动画高精度计时 `timeBeginPeriod`）、`mfplat.lib`/`mfreadwrite.lib`/`mfuuid.lib`/`propsys.lib`（Media Foundation 解码）与 `ole32/oleaut32`（拖拽）等。
- 必编 SDK 源：`public.sdk/source/main/{dllmain,pluginfactory}.cpp`、`public.sdk/source/vst/{vstsinglecomponenteffect,vstcomponentbase,vstparameters,vstbus,vstinitiids}.cpp`、`public.sdk/source/common/{pluginview,commoniids}.cpp`、`base/source/{fobject,fstring,baseiids,fdebug,fbuffer,timer,updatehandler,fstreamer,fdynlib}.cpp`、`base/thread/source/{fcondition,flock}.cpp`、`pluginterfaces/base/{funknown,conststringtable,ustring,coreiids}.cpp`。
- **不要单独编 `vsteditcontroller.cpp`**：它被 `vstsinglecomponenteffect.cpp` 直接 `#include`（重复符号）。
- **`GetPluginFactory` 必须 `extern "C"` 导出**：SDK 的 `BEGIN_FACTORY_DEF` 宏不带 C 链接，而宿主导入的是未修饰的符号名（SDK 自带 `module_win32.cpp` 即 `GetProcAddress("GetPluginFactory")`）。`InitDll`/`ExitDll` 由 `dllmain.cpp` 的 `extern "C"` 导出。
- `IPlugFactory` 新 SDK 里 `getClassInfo2` 在 `IPluginFactory2`（需 queryInterface）；`IPlugView` 没有 `platformType()`，用 `isPlatformTypeSupported(kPlatformTypeHWND)`。
- 编辑视图：`src/plugin/ui/editor.cpp`（`EditorView : CPluginView`，`createView("view"|"editor"|nullptr)`，接受 FL 的 `"editor"` 请求；`attached` 中 `CoInitializeEx(STA)` 后创建 `src/plugin/ui/nativeui.cpp` 的原生子窗口 `NetmusicNativeHost`；`onSize` 转发 `NativeUi::Resize`；另有定时器把子窗口客户区贴合父窗口尺寸，兼容 FL 不调用 `onSize` 的情况）。`NativeUi` 用 Direct2D `ID2D1HwndRenderTarget` 绘制（工业黑胶配色令牌在 `Pal::*`、规范见 [docs/frontend-design.md](docs/frontend-design.md)）、DirectWrite 排版（按 `config.font` 切换字体族，CJK 走系统 fallback；GDI 单字重家族名如 `MiSans Heavy` 经 `UiGraphics::ResolveFamily()` 解析为 DWrite 家族 + 字重，避免 `CreateTextFormat` 静默回退默认字体，日志 `event=font-family`；`DrawUiText`/`Measure` 共用线程级 `IDWriteTextLayout` 缓存，抽屉滑动偏移按整设备像素对齐以免逐帧重栅格化字形）、WIC 解码封面（后台线程 WinHTTP 下载 + WIC→BGRA，主线程建 `ID2D1Bitmap`，方形裁切）。顶栏页签 `解析`（`page=0`）/`节拍`（`page=1`）由 `SwitchPage()` 切换：解析页含搜索行、曲目卡/待机面板、拖拽区与状态条；节拍页显示本地估计的 BPM（46px 等宽，1 位小数）+ 调性（`C 大调`/`F# 小调`）+ 状态行与 `复制 BPM` / `重新分析` 按钮，并隐藏 URL 原生 EDIT。文本输入是原生 `EDIT`（链接框用 `ES_MULTILINE | ES_AUTOHSCROLL` 模拟单行、`EM_SETRECTNP` 垂直居中并由子类 `WM_PAINT` 用同一格式矩形自绘占位文案，覆盖 URL 框内大部分面积；Cookie 多行）与 owner-draw `COMBOBOX`（音质/字体），子类化拦截 Enter/Esc/Ctrl+A 等快捷键（Ctrl+A 另有 `WM_CHAR 0x01` 兜底、链接框双击全选），并以线程级 `WH_KEYBOARD` 钩子（`KeyboardHookProc`，安装结果记 `event=keyboard-hook`）在宿主 `TranslateAccelerator`/全局热键处理前吞掉聚焦 EDIT 上的 `Ctrl+A/C/X/V/Z` 并回放 `Enter`（`kMsgLinkEnter` → `StartResolve`）/`Backspace`（`WM_CHAR '\b'`）/`Delete`（`WM_KEYDOWN VK_DELETE`）、整框点击定位与下拉展开；顶栏 `− / 百分比 / +` 缩放步进器写入 `config.zoom`（`80–150`，步进 10）并统一缩放布局/鼠标换算/原生控件/字体/D2D DPI；fetch 在工作线程跑 `Fetch::Run` 后 `PostMessageW` 回 UI 线程；解析成功后自动在后台线程跑 `Analysis::AnalyzeFile`（`beatToken` 丢弃过期结果，`Destroy` 时 join）；`CopyBpmAction()` 把 1 位小数的 BPM 以 `CF_UNICODETEXT` 写入剪贴板（日志 `event=copy-bpm`，页脚提示去 FL 速度显示处双击粘贴；VST3 无宿主 tempo 写入接口，不做宿主窗口自动化）；拖拽区单击把缓存音频以 `CF_HDROP` 复制到剪贴板（`Drag::CopyFilesToClipboard`），按住移动超过 `SM_CXDRAG/SM_CYDRAG` 才调用 `Drag::DoDragFiles`。诊断日志默认写 `.runtime\logs\plugin.log`（`NETMUSIC_BRIDGE_LOG` 可覆盖）。
- 设置抽屉扫码登录：`01 登录态 Cookie` 标签行右侧「扫码登录 / 刷新二维码」按钮（`WQrLogin`，高 22、宽 ≥72，`Loading` 禁用）；`StartQrLogin()` 在后台线程调用 `Netease::FetchQrKey` 取 `unikey`，`QrCode::Encode(QrLoginUrl(key))` 生成矩阵，抽屉内以 D2D 自绘 144×144 白底方框（`#FFFFFF` + 4 模块静区 + `#0C0C0D` 模块）与右侧状态文案；线程随后每 2 秒调用 `CheckQrLogin`（801 等待 / 802 已扫码 / 803 成功 / 800 过期 / 错误），结果经 `PostMessageW(kMsgQr)` 回 UI 线程，`qrToken` 丢弃过期消息；803 时在 UI 线程写 `config.cookie`、保存 `config.json`、同步 Cookie 编辑框与顶栏登录态（日志 `event=qr-login ok=1`）。关闭抽屉、重试、销毁时取消并 join 线程；日志 `event=qr-start/qr-key/qr-status/qr-cancel`，**不记录 Cookie 值**。QR 状态变化与抽屉开关先 `layoutDirty = true` → `EnsureLayout()` → `UpdateChildren()` 防色块错位；原生子控件（Cookie EDIT、关闭态 ComboBox；URL EDIT 在抽屉打开期间整体隐藏，改由 D2D 绘制文本，因原生子窗口 + 宿主 `WS_CLIPCHILDREN` 会让区域裁剪残留旧像素盖住抽屉）的 `WM_MOUSEWHEEL` 在抽屉打开时转发给抽屉滚动（`event=drawer-scroll`）。
- OLE 拖拽源在 `src/plugin/ui/drag.cpp`：`HdropDataObject : IDataObject`（`CF_HDROP` + `Preferred DropEffect=COPY`，`EnumFormatEtc` 支持）与 `IDropSource`，`DoDragFiles()` 在 UI 线程跑 `DoDragDrop`；`CopyFilesToClipboard()` 以同样的 `CF_HDROP` + `Preferred DropEffect=COPY` 写入剪贴板。仅允许拖拽/复制 `.runtime\cache\` 下的文件。
- 字体列表 `src/plugin/ui/fonts.cpp`：`EnumFontFamiliesExW`（`DEFAULT_CHARSET`，过滤 `@` 竖排名，排序去重）。
- 节拍分析：`src/plugin/net/audio.{h,cpp}`（Media Foundation `IMFSourceReader` 解 FLAC/MP3/WAV → 单声道 float，线性插值重采样到 44100 Hz，最多前 12 分钟，支持取消）、`onnxrt.{h,cpp}`（运行时从插件目录 `LoadLibraryExW` 加载 `onnxruntime.dll`；`FindModel` 依次查 `NETMUSIC_MODELS_DIR` / `<module>\..\Resources` / `<module>\models`）、`beatmodel.{h,cpp}`（自研 log-mel：22050 Hz / n_fft 1024 / hop 441 / 128 mel / 30–11000 Hz / Slaney mel 且**无**面积归一化 / `log1p(1000·x)`；Beat This! small0 分块 1500 帧、border 6、`keep_first` 聚合；±3 帧局部极大峰值 + 相邻合并 + 最小二乘拟合 beat 序号→帧得 BPM，折叠进 `85–185`；输入来自 44.1k 解码结果的偶样本 2:1 下采样 `kBeatRate=22050`）、`keymodel.{h,cpp}`（MusicalKeyCNN `keynet.onnx`：44100 Hz 单声道、≥3.0 s、≤240 s、过静/输出非有限即失败；自研 105-bin log-magnitude CQT（hop 8820 = 5 fps、24 bins/oct、fmin 65 Hz、127-tap Blackman-Harris 2:1 抽取、`log1p`，对齐 rosa/librosa 参考）→ 输入 `spectrogram [1,1,105,T]` → `logits [1,24]` argmax → Camelot 类别映射 `kKeyTonic`/`kKeyMinor`（前 12 为小调，自 G#/Ab 小调起）→ tonic + 大小调；取消每 8 帧检查；`ComputeLogCqt` 测试缝 + `nettest keycqt` 导出 + `selftest` 内 `CmdKeyParityTest` 固定参考探针/logits 对齐）与 `analysis.{h,cpp}`（模型优先，缺 DLL/模型或失败时 BPM 与调性各自回退原 DSP：1024 点 FFT 谱通量 → 去均值 → 自相关 + 对数正态先验 → 抛物线插值；4096 点 FFT 峰值 chroma → Krumhansl-Kessler 相关；模型推理取前 240 秒；结果旁挂缓存 `<音频文件名>.analysis.txt`，`version=4`、`source=model`、`models=beat-this-small0+musical-key-cnn-keynet`（与 `bundle-assets.mjs` 的 `MODEL_FINGERPRINT` 一致），只在 BPM 与调性都来自模型时写入，DSP 回退结果不写缓存，旧版本/损坏/缺失/重复/NUL 后缀/指纹不符/尺寸不符一律未命中重算）。
- 扫码登录后端：`src/plugin/net/qrcode.{h,cpp}`（自研 QR 编码器：字节模式 / 纠错 M / 版本 5–8，最多 152 字节，含 Reed-Solomon、8 掩码惩罚打分、对齐/时序/格式/版本信息）、`netease.{h,cpp}` 新增 `QrLoginUrl / FetchQrKey / CheckQrLogin`（旧版明文通道 `/api/login/qrcode/unikey`、`/api/login/qrcode/client/login`，表单 `type=1` / `key=...&type=1`；`QrHeaders()` 固定 `Cookie: os=pc; appver=2.9.7` + Chrome/125 UA，不发送已保存登录态——weapi 通道（空 csrf_token）在 802→803 确认时会被风控 8821 拦截，明文通道实测取 key 200、轮询 801；803 从 `Set-Cookie` 取 `MUSIC_U`+`__csrf`，JSON `cookie` 字段兜底，`8821`/`-462` 转中文错误文案）、`http.{h,cpp}` 的 `Result::rawHeaders` + `SetCookieValue` 响应头解析；`nettest qr/qrkey/qrcheck/setcookie` 为对应测试命令。

## 身份信息（勿改）

- 产品名 `Netmusic`，vendor `G1oow`，bundle `dist/Netmusic.vst3`，版本 `0.1.0`。
- VST3 类 UID `9C4F1A27-7B3E-4D52-8A61-C0D9E243B7F1`（FL/宿主按 UID 缓存，改了会丢工程引用）。
- 类别 `Audio Module Class` / subCategories `Fx`；AudioEffect 2 in / 2 out 立体声直通。

## 目录结构（现状 + 规划）

```
CONTEXT.md            术语表（只放领域术语）
AGENTS.md             本文件
README.md             项目简介、使用流程、构建/测试/商业构建命令与模型许可说明
docs/adr/             架构与范围决策（0001 技术栈（UI 被 0006 取代）、0002 工具链（部分修订）、0003 运行时数据、0004 MVP 范围、0005 分支与推送（免确认推 dev 已废止）、0006 原生 UI、0007 本地节拍分析（DSP 回退）、0008 本地模型分析、0009 扫码登录、0010 调性模型 MusicalKeyCNN）
docs/frontend-design.md  前端设计规范（设计令牌、排版、布局尺寸、组件、动效与交互规范）
scripts/              bootstrap-toolchain.mjs（工具链安装）、build.mjs + build-lib.mjs（增量构建/版本选择/原子复制）、bundle-assets.mjs（随包运行时/模型/许可单一声明）
src/plugin/           插件 C++ 源码：netmusic.h/.cpp（处理器+控制器）、netmusicentry.cpp（工厂）、projectstate.h/.cpp（工程状态持久化，不含 Cookie）、
                      ui/{nativeui,editor,fonts,drag}.{h,cpp}、net/{json,text,weapi,http,runtime,netease,qrcode,fetch,audio,onnxrt,beatmodel,keymodel,analysis}.{h,cpp}
tools/probe/          probe.cpp 冒烟宿主
tools/nettest/        nettest.cpp 后端命令行测试
tools/editortest/     editortest.cpp 编辑器/原生 UI/拖拽/节拍页/扫码登录宿主测试
tools/testwav/        testwav.h 合成节拍/调性测试音频（nettest beatgen 与 editortest 共用）
.toolchain/           [gitignored] 工具链 + onnxruntime/（DLL+头+许可）+ models/（beat_this_small0.onnx、keynet.onnx）+ licenses/（Beat This! / MusicalKeyCNN / cnn-rs / rosa 许可与 SOURCE.md、evidence/ 选型留证）
.runtime/             [gitignored] config.json + cache/<songId>/<歌手 - 标题> [<档位>].<ext>（附 .meta.txt / .analysis.txt）+ logs/
dist/ build/          [gitignored] 产物与中间文件
1.js                  网易云接口参考（只读）
```
