# 前端从 WebView2 改为原生 Direct2D/DirectWrite 自绘

<!-- status: accepted (partially amended by 0008) -->

> 状态：部分修订（ADR 0008）。界面与交互决策仍有效（原生 Direct2D/DirectWrite/WIC，不依赖 WebView2 Runtime）；但下文「bundle 只含 `Netmusic.vst3` 一个二进制」已不再成立——bundle 现附带 `Contents/x86_64-win/onnxruntime.dll`、`Contents/Resources/*.onnx` 与 `Contents/Resources/licenses/` 许可证目录；`node scripts/build.mjs --commercial` 可产出不含 `skey.onnx` 的商业构建。

WebView2 版本在独立宿主（`editortest`）里运行正常，但在 FL Studio（Fruity Wrapper）宿主里暴露出宿主耦合问题：FL 以 VST3 标准的 `"editor"` 名称请求编辑器（原 `createView` 只接受 `"view"`）、不调用 `IPlugView::onSize` 导致 WebView2 控制器 bounds 未同步（表现为纯黑窗口），且依赖系统 WebView2 Runtime 与 `WebView2Loader.dll`。用户决定把前端整体替换为原生 UI（方案 A）。

选择 **Win32 子窗口 + Direct2D 1.0 `ID2D1HwndRenderTarget` 自绘 + DirectWrite 文本 + WIC 封面解码 + 原生 `EDIT` / owner-draw `COMBOBOX` 承载文本与下拉输入**，全部使用 Windows SDK（xwin）自带头/库（`d2d1.lib`、`dwrite.lib`、`windowscodecs.lib`），不引入第三方 UI 框架。

## 被否决的选项

- **GDI+ + 原生控件**：代码最少，但无硬件加速、视觉上限低，AMOLED 质感难做。
- **Dear ImGui + DX11**：控件现成，但字体需自行从 `.ttf/.ttc` 建 atlas，199 个字体名到字体文件的映射与切换麻烦，且偏工具风。
- **JUCE / WinUI 3 / Qt 等框架**：体积、构建集成、授权或部署依赖不满足"仓库内工具链、无管理员、单 DLL 插件"的约束。

## 后果

- 插件不再依赖 WebView2 Runtime / `WebView2Loader.dll`，`.toolchain/webview2` 从构建与 bootstrap 中移除（磁盘上的旧目录可手动删）；bundle 只含 `Netmusic.vst3` 一个二进制。
- 旧的 `src/ui/` 页面、`src/plugin/ui/webview.*`、`docs/protocol.md` 与 JSON 桥协议被删除；UI 与后端在同一进程内直接调用（`Config`、`Fetch::Run`、`Fonts::List`、`Drag::DoDragFiles`）。
- 文案、状态机、配色令牌与交互流程保持与 Web 版一致：`Pal::*` 对应原 `:root` 的 14 个 AMOLED 变量，错误/取消/VIP/进度提示与拖拽行为沿用原逻辑。
- 输入焦点、IME、中文输入、粘贴与选区由原生 `EDIT` 控件负责；样式通过 `WM_CTLCOLOREDIT` 与 D2D 自绘外框匹配 AMOLED。
- 重新引入自绘控件维护成本（布局/命中/滚动/动画在 `src/plugin/ui/nativeui.cpp` 内实现，约 3000 行）。
