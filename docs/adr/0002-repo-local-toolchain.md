# 便携工具链：仓库内 clang-cl + xwin，不装 VS/CMake/JUCE

<!-- status: accepted (partially amended by 0006 and 0008) -->

> 状态：部分修订（ADR 0006 / 0008）。界面已改为原生 Direct2D/DirectWrite 自绘，不再使用 WebView2 与 `WebView2Loader.dll`；bundle 已随包附带 ONNX Runtime 与 ONNX 模型（「不打包第三方 DLL」的旧约束取消，见 ADR 0008）。工具链本体仍有效：LLVM `clang-cl` + `lld-link`、`xwin` 提供 MSVC CRT 与 Windows SDK、VST3 SDK 以 include 根引入、依赖只装仓库内 `.toolchain/`、用仓库内 Node 脚本（`bootstrap-toolchain.mjs` / `build.mjs`）编排而不引入 CMake/Ninja/JUCE。

> 勘误（#20 / ADR 0011）：上文提到「LLVM 官方 Windows 便携包（clang-cl + lld-link + llvm-lib + llvm-rc）」，但当前固定的 LLVM 23.1.7 包内实际没有 `llvm-rc` 也没有 `rc.exe`，且 `lld-link` 不接受 `.res` 输入。Windows VERSIONINFO 资源改由 `scripts/version-resource.mjs` 直接生成 `.rsrc` COFF 对象（`build/generated/netmusic-version.obj`）参与链接，不引入额外工具。ADR 0002 的其余结论（repo-local 工具链、无 CMake/Ninja/JUCE）不变。

本机没有管理员权限、没有 VS Build Tools，且用户要求依赖与工具链只允许安装在本仓库目录内，因此不能用 VS 安装器（它会写系统目录）。改为把整套工具链放进仓库 `/.toolchain/`（gitignore）：**LLVM 官方 Windows 便携包（clang-cl + lld-link + llvm-lib + llvm-rc）提供 MSVC ABI 编译能力，`xwin` 把 MSVC CRT 与 Windows SDK 的头/库拉取到仓库内，VST3 SDK 用 `steinbergmedia/vst3_public_sdk`，WebView2 用 NuGet 的 `Microsoft.Web.WebView2`（头文件 + WebView2Loader）**。构建编排用仓库内 Node 脚本直接调用 clang-cl（不做 CMake/Ninja/JUCE）。

## 被否决的选项

- **VS Build Tools（winget）**：需管理员 UAC，且组件仍装到 `C:\Program Files`，违反 repo-local 约束。
- **JUCE 8 + CMake/Ninja**：在无 VS 环境下 CMake 的工具集探测与 `rc.exe` 需求要额外适配，且额外 ~250 MB；VST3 SDK 自带的 `SingleComponentEffect`/`EditController` 辅助类已足够覆盖工厂、组件、编辑控制器样板。
- **Zig（windows-gnu ABI）**：体积最小，但 GNU ABI 与 FL Studio（MSVC 主机）的 COM 互操作无官方保证，且 VST3 SDK 未官方支持 mingw。

## 后果

- 构建脚本必须自己维护 clang-cl 的 `/imsvc`、`/libpath:` 等参数与响应文件；新增 C++ 源文件的方式由该脚本统一管理。
- 工具链体积：下载 ≈ 900 MB+，磁盘 ≈ 3–4 GB；F: 剩余 28.9 GB，可容纳。
- 需要 WebView2 与 OLE 拖拽（`IDropSource` + `IDataObject`/`CF_HDROP`）自行实现，不能用 JUCE 的 `performExternalDragDropOfFiles`。
