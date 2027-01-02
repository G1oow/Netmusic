# 插件本体用 C++ 原生 VST3，界面用 Web 技术（WebView2）承载

<!-- status: superseded by 0006 (UI 层改用原生 Direct2D/DirectWrite 自绘；C++ VST3 技术栈决策仍有效) -->

> 状态：界面部分已被 ADR 0006 取代（原生 Direct2D/DirectWrite 自绘，不再使用 WebView2）；「C++ 原生 VST3 插件 + 进程内后端」的技术栈决策仍有效。

我们需要一个能被 FL Studio 加载的 VST3 插件，负责解析网易云分享链接、下载音频、展示曲目信息并支持把音频拖入宿主轨道。插件本体是原生 x64 DLL（VST3 的 C++ COM 风格 ABI），这决定了它必须用能产出 MSVC 兼容 ABI 的语言实现；因此选择 **C++ 实现 VST3 外壳与网络/缓存/加解密后端，界面用 TypeScript/CSS/HTML 渲染在嵌入式 WebView2 中**。Web 界面可以直接沿用既定的 AMOLED `:root` 设计 token，并能在浏览器里预览；后端与界面之间通过窄接口的宿主桥通信。

## 被否决的选项

- **Go**：唯一 Go 的 VST3 框架（justyntemme/vst3go）无 GUI（无 IPlugView）、无 Windows 支持、无 LICENSE、单人维护；本机 `CGO_ENABLED=0` 且无 C 编译器，编不出 DLL。Go 只能做 helper 进程，等于两套语言 + IPC。
- **C# (.NET 8)**：VST3 是 C++ ABI，需要手写 COM vtable 且 NativeAOT 仍要 MSVC 链接器，无成熟先例。
- **Rust (nih-plug)**：仍需 MSVC 链接器；UI 生态离目标视觉差距大。
- **纯 C++ 自绘 UI**：拖拽最稳，但同样的 AMOLED 界面用 C++ 绘制工作量大、视觉迭代慢，与既有的 CSS token 设计稿脱节。

## 后果

- 工具链必须落在仓库目录内（本机无管理员权限、且用户要求依赖不装进系统）；VS Build Tools 因此被排除，见后续 ADR。
- 拖拽到 FL Studio 依赖 Windows OLE 拖拽（`CF_HDROP`）由原生层发起；WebView2 只能提供触发入口。
- 后端在插件进程内完成解析与下载（不引入外部服务进程）。
