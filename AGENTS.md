# AGENTS.md — Netmusic VST

VST3 插件：输入网易云音乐分享链接 → 解析 → 下载音频（FLAC / 320k MP3，原格式，不转 WAV）→ 展示曲目信息 → 从「拖拽区」把音频拖进 FL Studio 轨道。
领域术语见 [CONTEXT.md](CONTEXT.md)，架构与范围决策见 [docs/adr/](docs/adr/)。

## 硬约束

- **依赖与工具链只允许装在仓库目录内**：全部放 `/.toolchain/`（已 gitignore）。禁止 winget / VS 安装器 / 全局 npm 等写入系统目录（本机也无管理员权限）。
- **运行时数据只放 `/.runtime/`**（已 gitignore）：`config.json`（含**明文**登录态 `MUSIC_U`）、`cache/<songId>/<歌手 - 标题>.<ext>`。找不到仓库标记时回退 `%LOCALAPPDATA%\NetmusicVST\`。
- **Git**：远端只允许 `main` 与 `dev`；提交只在 `dev`；项目前期允许未经逐次确认自动推送 `dev`（见 ADR 0005）。推送 `main`、force push、删分支/标签必须当次确认。不建其它分支。
- **不修改 `1.js`**：网易云接口参考实现，原样保留在仓库根。
- 提交前检查 `git status`，确认 `.toolchain/`、`.runtime/`、`dist/`、`build/` 未被纳入。

## 工具链（repo-local，`.toolchain/`）

`node scripts/bootstrap-toolchain.mjs` 幂等安装（已存在则跳过；下载缓存放 `$PI_SCRATCH_DIR/netmusic-toolchain-cache`）。

| 组件 | 版本 | 路径 | 来源 |
|---|---|---|---|
| LLVM（`clang-cl.exe` / `lld-link.exe` / `llvm-readobj` 等） | 23.1.7 `x86_64-pc-windows-msvc` | `.toolchain/llvm/` | 南京大学 github-release 镜像（GitHub 直连约 40 KB/s，镜像约 18 MB/s） |
| MSVC CRT + Windows SDK（`/winsysroot` 布局） | MSVC 14.44.17.14、SDK 10.0.26100 | `.toolchain/xwin/` → `VC/Tools/MSVC/14.44.17.14/{include,lib/x64}`、`Windows Kits/10/{Include,Lib}/10.0.26100/{ucrt,um,shared,winrt}` | `xwin 0.10.0 splat --use-winsysroot-style --preserve-ms-arch-notation --disable-symlinks --arch x86_64` |
| VST3 SDK（include 根） | master（SDK 3.8.1） | `.toolchain/vst3sdk/` → `public.sdk/source`, `base/…`, `pluginterfaces/…` | steinbergmedia `vst3_public_sdk` + `vst3_base` + `vst3_pluginterfaces`（经 `gh-proxy.org`）。上游已拆仓，`vst3_public_sdk` 只有 `source/`+`samples/`，需重排成 `public.sdk/` 根 |
| WebView2 SDK | 1.0.4402.50 | `.toolchain/webview2/build/native/{include/WebView2.h, x64/WebView2Loader.dll}` | NuGet flat container |

运行时前提：系统已安装 WebView2 Runtime（本机 EdgeWebView2 159）。凡插件运行时需要的 DLL（如 `WebView2Loader.dll`）由构建复制进 bundle，不依赖系统目录。

## 构建 / 验证

```powershell
node scripts/bootstrap-toolchain.mjs   # 幂等：缺什么下什么
node scripts/build.mjs [--force]       # build/obj/*.obj → dist/Netmusic.vst3 + build/probe.exe
build\probe.exe                        # 冒烟宿主：导出符号→工厂→类信息→createInstance→总线→接口→process 直通
```

- 产物：`dist/Netmusic.vst3/Contents/x86_64-win/Netmusic.vst3`（+ `WebView2Loader.dll`）。`dist/` 与 `build/` 均不入库。
- 在 FL 里加载：FL Plugin Manager 添加自定义 VST3 搜索路径 `<repo>\dist`（一次性）。

编译/链接要点（`scripts/build.mjs`）：
- 编译：`clang-cl /c /std:c++20 /EHsc /MT /O2 /utf-8`，`/imsvc` 指向 xwin 的 MSVC + ucrt/um/shared/winrt；`/I .toolchain/vst3sdk`；`/DRELEASE=1`（`base/source/fdebug.h` 强制要求 DEVELOPMENT/RELEASE/NDEBUG 之一）。
- 链接：`lld-link /DLL`，`/LIBPATH` 指向 xwin 的 `lib/x64`、`ucrt/x64`、`um/x64`。
- 必编 SDK 源：`public.sdk/source/main/{dllmain,pluginfactory}.cpp`、`public.sdk/source/vst/{vstsinglecomponenteffect,vstcomponentbase,vstparameters,vstbus,vstinitiids}.cpp`、`public.sdk/source/common/{pluginview,commoniids}.cpp`、`base/source/{fobject,fstring,baseiids,fdebug,fbuffer,timer,updatehandler,fstreamer,fdynlib}.cpp`、`base/thread/source/{fcondition,flock}.cpp`、`pluginterfaces/base/{funknown,conststringtable,ustring,coreiids}.cpp`。
- **不要单独编 `vsteditcontroller.cpp`**：它被 `vstsinglecomponenteffect.cpp` 直接 `#include`（重复符号）。
- **`GetPluginFactory` 必须 `extern "C"` 导出**：SDK 的 `BEGIN_FACTORY_DEF` 宏不带 C 链接，而宿主导入的是未修饰的符号名（SDK 自带 `module_win32.cpp` 即 `GetProcAddress("GetPluginFactory")`）。`InitDll`/`ExitDll` 由 `dllmain.cpp` 的 `extern "C"` 导出。
- `IPlugFactory` 新 SDK 里 `getClassInfo2` 在 `IPluginFactory2`（需 queryInterface）；`IPlugView` 没有 `platformType()`，用 `isPlatformTypeSupported(kPlatformTypeHWND)`。

## 身份信息（勿改）

- 产品名 `Netmusic`，vendor `G1oow`，bundle `dist/Netmusic.vst3`，版本 `0.1.0`。
- VST3 类 UID `9C4F1A27-7B3E-4D52-8A61-C0D9E243B7F1`（FL/宿主按 UID 缓存，改了会丢工程引用）。
- 类别 `Audio Module Class` / subCategories `Fx`；AudioEffect 2 in / 2 out 立体声直通。

## 目录结构（现状 + 规划）

```
CONTEXT.md            术语表（只放领域术语）
AGENTS.md             本文件
docs/adr/             架构与范围决策（0001 技术栈、0002 工具链、0003 运行时数据、0004 MVP 范围、0005 分支与推送）
scripts/              bootstrap-toolchain.mjs（工具链安装）、build.mjs（构建 + probe）
src/plugin/           插件 C++ 源码（netmusic.h/.cpp、netmusicentry.cpp；后续加 editor/webview/dragdrop/net/*）
src/ui/               AMOLED WebView2 页面（HTML/CSS/JS，待建）
tools/probe/          probe.cpp 冒烟宿主
.toolchain/           [gitignored] 工具链
.runtime/             [gitignored] config.json + cache/
dist/ build/          [gitignored] 产物与中间文件
1.js                  网易云接口参考（只读）
```
