# 以 NSIS 3 品牌安装器取代 Inno Setup，并加入安装器覆盖升级与插件内自动更新

<!-- status: accepted -->

> 状态：已接受。**部分取代 ADR 0013** 中的安装器框架与 FL 搜索路径条款：Inno Setup 6.7.4 编译器与便携解包/注册表清理链路（`.toolchain/inno/ISCC.exe`）、`scripts/installer/netmusic.iss` 模板、`WizardStyle=modern`/`InfoBeforeFile`/`AppId` 机制、Inno 自带卸载器 `unins000.exe/.dat/.msg` 与 `_is1` 卸载项写入、「Inno 标准参数是唯一参数体系」以及「安装器不自动改写 FL 搜索路径」条款随之废止；旧 Inno 安装项 `Uninstall\Netmusic.VST3.G1oow_is1` 仅作为**已安装旧版的迁移来源**被读取与卸载。ADR 0013 的以下成果**继续有效**：bundle 自包含布局（插件、`onnxruntime.dll`、模型与许可全部在 `<InstallDir>\Netmusic.vst3\Contents\...` 内，不再有并列 `<InstallDir>\model\`）、`<InstallDir>` 即「直接包含 `Netmusic.vst3` 文件夹的目录」、`/DIR=` 原样使用不追加子目录、默认安装目录末级 `Netmusic`（Issue #22）、许可门禁与 `selectLicensesForAssets`、`.sha256` 同名核对与「安装器非字节确定性」披露。ADR 0011 的 `VERSION` 单一来源、插件 COFF VERSIONINFO、分场景运行时数据目录、GitHub Actions 安全约束（action SHA pin、最小权限、tag 前置校验、测试门禁）也全部继续有效。ADR 0012 的自研 `tools/setup/setup.cpp`、PE overlay 容器、`.netmusic-install.json` 清单卸载与自删卸载协议**不回归**。本 ADR 取代关系以 ADR 0014 第 2–10 节为准。

## 1. 背景

用户验收 ADR 0013 的 Inno Setup 安装器后提出换安装器，并明确选择：

1. **框架换为 NSIS 3**（不是保留 Inno 换皮，也不是回到 ADR 0012 的自研 C++ 容器安装器）。
2. **界面要像音乐插件的安装器**，而不是默认普通安装向导：采用用户在三版交互 Preview 中明确选定的**方案 A「硬件分步面板」**——纯 `nsDialogs` 全客户区自定义暗色界面 + DWM 原生深色标题栏，视觉与插件「工业黑胶 / 信号朱红」同源；不引入第三方皮肤 DLL，不做无边框全自绘窗口，但绝不露出 MUI2 默认灰按钮外壳。
3. **安装目录与 FL Studio 扫描路径配置麻烦**：要求安装器自动检测 FL 安装与现有搜索路径、给出提示，并且**明确授权安装器自动登记 FL Studio 的 VST3 搜索路径**（用户本次会话明确授权推翻 ADR 0013 的「不代改 FL 私有注册表」决定；提供勾选与 `/NOFLPATH=1` 关闭，卸载精确回滚）。
4. **「自动覆盖更新」两者都要**：
   - 安装器本身支持**自动覆盖升级**：双击新版 `setup.exe` 自动识别已装旧版（含 ADR 0013 的 Inno 安装与后续 NSIS 安装），沿用上次安装目录与权限模式，自动先卸载清理旧版再装新版，无需用户先去控制面板手动卸载。
   - 插件内提供**检查更新与自动下载**：设置抽屉内检查 GitHub Releases 最新正式版、自动下载安装包与 `.sha256`、严格校验 SHA-256，经用户确认后拉起安装器，由安装器等待 FL 退出后自动完成覆盖安装。
5. 用户同时授权下载固定版本 NSIS 官方便携 zip 到仓库 `.toolchain/nsis`（不写系统目录、不在系统安装），把 bootstrap、打包脚本、端到端自验与文档从 Inno 完整切换到 NSIS；本地已有的 `.toolchain/inno` 缓存目录保留在磁盘上不删（已 gitignore），但代码不再引用。

ADR 0013 当初否决 NSIS 的理由是「默认向导 UI 较旧、要做出体面现代界面需要额外脚本定制」。本次用户明确把「品牌定制界面」列为核心目标，并在三版 Preview 中选定纯 `nsDialogs` 全客户区方案 A，该否决理由随之失效。

## 2. 与旧决策的边界

| 主题 | 处理 |
|---|---|
| 编译器与打包模板 | Inno `.toolchain/inno/ISCC.exe` + `scripts/installer/netmusic.iss` → NSIS 3.13 `.toolchain/nsis/makensis.exe` + `scripts/installer/netmusic.nsi`（旧 `.iss` 删除） |
| 安装包自包含 bundle 与模型位置 | **不变**：`<InstallDir>\Netmusic.vst3\Contents\{x86_64-win\{Netmusic.vst3,onnxruntime.dll},Resources\{*.onnx,licenses\*}}`，模型查找代码 `src/plugin/net/onnxrt.cpp` 不改 |
| 默认安装目录与 `/DIR=` 语义 | **不变**：管理员默认 `C:\Program Files\Common Files\VST3\Netmusic`，当前用户默认 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`；`/DIR=` 指定的目录就是直接包含 `Netmusic.vst3` 的目录，原样使用不追加 `Netmusic` 子目录。用户本次未选择「直装 VST3 根目录去掉 `Netmusic` 层」，保留 Issue #22 目录归属约定 |
| 卸载程序与卸载注册项 | 改为 `<InstallDir>\Uninstall.exe`（NSIS `WriteUninstaller`）；新安装卸载子键为 `Software\Microsoft\Windows\CurrentVersion\Uninstall\Netmusic.VST3.G1oow`（不带 `_is1`，64 位视图，CurrentUser 写 HKCU、AllUsers 写 HKLM），另在卸载键写入 `InstallLocation`、`InstallMode`（DWORD 0/1）、`UninstallString`/`QuietUninstallString`、`DisplayVersion`、`Publisher` 等标准值，Windows「设置 → 应用 → 安装的应用」与控制面板可见可卸载。旧 Inno 的 `...\Uninstall\Netmusic.VST3.G1oow_is1` 仅作旧版迁移读取来源 |
| FL 搜索路径注册表 | 由「不自动改写」改为**默认勾选自动登记、可关闭、可精确回滚**（第 5 节） |
| 分发产物、许可门禁、VERSION | **不变**：`dist/release/Netmusic-<版本>-win-x64-setup.exe`（research 模式加 `-non-commercial-research` 后缀）+ 同名 `.sha256`（`<hash>  <setupName>\n`）；`public` 拒绝任何非 `allowed` 资产；`non-commercial-research` 在文件名、`INSTALL.md`、Release Notes、安装前说明中带非商业横幅并点名受限资产；安装器内嵌构建时间戳等，**非字节确定性** |

## 3. NSIS 3.13 工具链（`bootstrap-toolchain.mjs`）

- **固定版本与哈希 pin**：NSIS `3.13` 官方便携包 `nsis-3.13.zip`：
  - `size = 2363925` 字节；`sha256 = ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8`（取自 SourceForge 官方项目文件 JSON 元数据并实测下载核对一致）。
  - 镜像 URL（都指向同一个官方 zip，共用同一个 sha256 与 size 校验，逐一轮询直到某一个下载且哈希/大小均通过）：
    1. `https://sourceforge.net/projects/nsis/files/NSIS%203/3.13/nsis-3.13.zip/download`
    2. `https://downloads.sourceforge.net/project/nsis/NSIS%203/3.13/nsis-3.13.zip`
    3. `https://prdownloads.sourceforge.net/nsis/nsis-3.13.zip?download`
  - 下载沿用系统代理解析并显式传给 `curl.exe --proxy`（含 `--fail --location --silent --show-error`），写 `.part`；坏缓存与 `.part` 在重下前先删，哈希或大小不符删 `.part` 换下一镜像，全部镜像失败报中文错误且不留下半截正式缓存。
- **纯 zip 解压，零系统安装、零注册表操作**：不像 Inno 那样需要临时运行其安装器并清理 HKCU 卸载键。NSIS zip 用系统自带 `tar.exe -xf` 在 `.toolchain` 同卷 `_bootstrap_tmp_*` 暂存目录解开，把顶层 `nsis-3.13/` 原子 rename 到暂存目标，写入 marker `.netmusic-nsis-pins.json`（`version`/`sha256`/`size`），再经 `placeDirectoryAtomic` 原子落位到 `<toolchain>/nsis`。`isNsisComplete(root)` 校验 marker 三字段精确匹配且 `NSIS_KEY_FILES` 全部为非空文件（`makensis.exe`、5 个 `Include/*.nsh`、4 个 `Plugins/x86-unicode/*.dll`、非空文件 `Stubs/lzma_solid-x86-unicode` 与 `Stubs/uninst`、`Contrib/Language files/SimpChinese.{nlf,nsh}`、`COPYING`、`nsisconf.nsh`）。幂等命中记 `[toolchain] NSIS already complete`。
- **组件名**：`COMPONENT_NAMES` 含 `'nsis'` 不含 `'inno'`；CLI 无参数完整 bootstrap 自动安装 `nsis`。传 `inno` 作为编程参数 `components` 按未知组件报错。本地既有的 `.toolchain/inno/` 目录不被删除也不被任何脚本引用。NSIS 编译器、头文件与语言文件**仅在构建期使用，不随发行包分发**（NSIS 安装 stub 按 NSIS 标准工作方式内嵌进产物 `setup.exe`）。
- **离线自测**：`node scripts/bootstrap-toolchain.mjs --self-test` 0 网络请求，覆盖 NSIS pin/镜像/组件清单/`isNsisComplete` 正反例/坏缓存与 `.part` 自愈/多镜像 failover，以及其它组件既有断言（一条不删）。
- **许可事实披露**：按 NSIS `COPYING`，NSIS 源码、插件、文档、头文件与图形（压缩模块除外）采用 zlib/libpng 许可（宽松许可，允许二进制再分发），NSIS 内嵌 stub 的 LZMA 压缩模块按 `COPYING` 标注为 Common Public License 1.0。安装器二进制内嵌 stub 属于 NSIS 标准产物形态；安装包内 `licenses/` 仍只放插件与模型相关许可（由 `bundle-assets.mjs` 单一声明驱动），不因此增删插件许可文件。

## 4. NSIS 模板、品牌资产与打包契约

### 4.1 模板与 15 个占位符

`package-release.mjs` 读取 `scripts/installer/netmusic.nsi`（UTF-8 BOM 写到系统临时目录编译，用完删除），替换以下 **15 个且仅有这 15 个** `{{KEY}}` 占位符，替换后正则检查不得有任何 `{{...}}` 残留：

`APP_ID`（`Netmusic.VST3.G1oow`）、`APP_NAME`、`APP_VERSION`、`VERSION_QUAD`、`APP_PUBLISHER`、`APP_PUBLISHER_URL`、`APP_COMMENTS`、`UNINSTALL_DISPLAY_NAME`（`Netmusic VST3 插件`）、`SETUP_NAME`、`OUT_FILE`（完整输出绝对路径）、`ASSETS_DIR`（`scripts/installer/assets` 绝对路径，即直接存放 `netmusic.ico` 与 `rail-vinyl.bmp` 的目录本身——模板里写 `Icon "{{ASSETS_DIR}}\netmusic.ico"`、`UninstallIcon "{{ASSETS_DIR}}\netmusic.ico"` 与 `.onInit` 解包 `File "{{ASSETS_DIR}}\rail-vinyl.bmp"`，**不再多拼一层 `assets` 子目录**）、`INFO_BEFORE_TEXT`、`NSIS_INSTALL_FILES`、`NSIS_UNINSTALL_DELETE_LINES`、`NSIS_PREINSTALL_CLEANUP`。

转义规则（NSIS 双引号字符串内 `$` 是变量/常量/转义前缀，`"` 结束字符串，反斜杠不是转义符）：

- `escapeNsisString`（单行标量）：拒绝 NUL、CR、LF 与花括号；`$` → `$$`，`"` → `$\"`。
- `INFO_BEFORE_TEXT`（多行说明正文，模板内写 `StrCpy $InfoBeforeText "{{INFO_BEFORE_TEXT}}"`，值不含外层引号）：拒绝 NUL 与孤立 CR，CRLF 统一 LF 后一次性字符映射 `$` → `$$`、`"` → `$\"`、`\n` → `$\r$\n`（不会二次转义）。
- `NSIS_INSTALL_FILES`：按 `layout.entries` 逐文件生成 `SetOutPath "$INSTDIR\..."` + `File "<stageDir 绝对源路径>"`（不用 `File /r` 防止混入白名单外文件）；源路径与目标路径拒绝 `"`/`$`/换行/NUL。
- `NSIS_UNINSTALL_DELETE_LINES`：对每个 `layout.entries` 生成 `Delete "$INSTDIR\..."`（不含 `Uninstall.exe`，由模板自处理）。
- `NSIS_PREINSTALL_CLEANUP`：对 `bundle-assets.mjs` 的 `OBSOLETE_BUNDLE_FILES`（`Contents/Resources/skey.onnx`、`Contents/Resources/licenses/skey-weights-NOTICE.txt`）生成限定在 `$INSTDIR\Netmusic.vst3\Contents\...` 下的 `Delete` 行，在安装前清理与卸载时清理历史废弃模型/许可。

`requireNsisCompiler` 检查 `<toolchain>/nsis/makensis.exe` 与模板、`assets/netmusic.ico`、`assets/rail-vinyl.bmp` 存在非空；缺失时中文提示先跑 `node scripts/bootstrap-toolchain.mjs`（`nsis` 组件）或运行资产脚本 `node scripts/installer/generate-assets.mjs`。调 `makensis.exe /V2 <临时脚本>`，非零退出或产物缺失即报错并附输出尾部。`--skip-build` 直接用已有 `dist/` 产物编译安装器；`--stub-exe` 等历史参数继续明确拒绝。

### 4.2 品牌资产

`scripts/installer/generate-assets.mjs`（纯 Node 内置模块零外部依赖，可重复生成字节完全一致的文件，生成器与产物一并入库，`.gitignore` 不忽略 `.bmp`/`.ico`）生成：

- `assets/rail-vinyl.bmp`：192×192、24-bit BI_RGB 高清黑胶圆盘贴图（深炭底 `#121214` 或透明感纯色背景与左侧导轨一致，细沟槽反光、暖纸白内标、信号朱红圆环与中心轴孔，超采样抗锯齿、无位图内嵌文字），供左侧导轨顶部以 `SS_BITMAP | SS_REALSIZEIMAGE` 平滑缩放显示。
- `assets/netmusic.ico`：16/24/32/48/64/128/256 多尺寸 ICO，未压缩 32-bit BGRA DIB 帧（深炭圆角方底 + 黑胶 + 暖米内标 + 信号朱红心），用作安装器、卸载器与窗口标题栏图标。

### 4.3 视觉与页面（方案 A：硬件分步面板，用户已选定）

用户曾看到临时调试测试窗并明确批评「太丑」；随后在三版可交互 Preview 中**明确选定方案 A（硬件分步面板）**，并要求不再弹出桌面测试窗口。方案 A 不使用 MUI2 默认外框与默认灰按钮外壳，改用**纯 `nsDialogs` 全客户区自定义布局**（无 MUI2 页面宏；只 `!include` 官方头 `nsDialogs.nsh`、`LogicLib.nsh`、`WinMessages.nsh`、`FileFunc.nsh`）：

- **外层窗口与标题栏**：`Caption "Netmusic VST3 安装程序"`（卸载器 `"Netmusic VST3 卸载程序"`）、固定大小不可拉伸（`FixOuterWindow`/`un.FixOuterWindow` 去掉 `WS_THICKFRAME`/`WS_MINIMIZEBOX`/`WS_MAXIMIZEBOX`，客户区固定 900×560 DIP 并居中）、DWM 原生深色标题栏（`InitGuiCommon` 里 `DwmSetWindowAttribute`：`DWMWA_USE_IMMERSIVE_DARK_MODE`（20，老版本 Win10 试 19）开启深色；Win11 再用 `DWMWA_CAPTION_COLOR=35` 设 `COLORREF` BGR 值 `0x00121212` 对应 `#121212`、`DWMWA_TEXT_COLOR=36` 设 `0x00EFEFEF` 对应 `#EFEFEF`——使用原生标题栏使窗口拖动、最小化、关闭、Snap 完全可靠）。隐藏系统向导外框自带控件不再按控件 ID 枚举：每个自定义页先 `nsDialogs::Create 1018` 建页，再用 `FillClient`（内含 `HideOuter`）把 `$HWNDPARENT` 的直接子窗口逐个 `ShowWindow(...,0)`（页面自身除外），并用 `MoveWindow` 把页对话框铺满客户区 `(0,0,clientW,clientH)`（实测 `GetParent` 确认父窗口直接是 `$HWNDPARENT`；控件尺寸/字体按 `GetDpiForWindow` 缩放 `$Dpi`，96 DPI 基准坐标严格对应 Preview A 布局）。自定义按钮不直接改 NSIS 页面栈：调用 `SendMessage $HWNDPARENT ${WM_COMMAND} 1 0`（下一步）、`3`（上一步），关闭按钮发 `${WM_CLOSE}`（保留 NSIS 原生取消确认与 Leave 校验；**静默安装下所有页面由 NSIS 原生跳过，绝不弹任何窗口**）。
- **像素精确配色**（全部取自插件 `Pal::*`，与方案 A Preview 一致）：主底 `#0C0C0D`、导轨/页脚底 `#121214`、卡片底 `#141416`、悬停/激活步底 `#1B1B1F`、输入凹槽 `#09090A`、1px 结构边 `#2A2A2E`、强描边 `#4A4A52`、主字 `#F3F3EF`、次字 `#A4A4A0`、三级/技术标注 `#6B6B68`、强调信号朱红 `#E63B2E`、主按钮悬停/强调浅红 `#FF4F42`、成功/LED `#34D399`、警告 `#F5A623`、错误 `#EF4444`。
- **平面自绘控件方案（无需第三方插件、无灰底默认按钮）**：`nsDialogs` 的 `Label` 默认带 `SS_NOTIFY`，支持精确 `SetCtlColors` 前景/背景色与 `${NSD_OnClick}` 回调——
  - **主按钮**（朱红实心白字 700 字重、`SS_CENTER | SS_CENTERIMAGE` 双居中，高 34 DIP、最小宽 104 DIP）：用单个 Label 即可精确上色；**次级按钮**（`#141416` 底、`#F3F3EF` 字、1px `#4A4A52` 描边）用双层 Label（外层 `w+2 × h+2` 设 `#4A4A52` 背景色模拟 1px 边框，内层 `x+1,y+1` 填 `#141416` 底文字，两层都绑同一个 `${NSD_OnClick}`）。宏为 `MKPRIBTN`（`STY_LC` = `SS_CENTER | SS_CENTERIMAGE | SS_NOTIFY`、`$FntBtn` 13px 700）与 `MKSECBTN`（外框 `C_STRONG` 背景 + 内层 `x+1,y+1,w-2,h-2` 的 `C_CARD` 底）；03 页的「请稍候…」主按钮 `$P3Close` 以 `ShowWindow(...,0)` 隐藏占位（页内不可点），未检测到 FL 时 04 页勾选框置灰且不绑点击回调。
  - **方形勾选框（`MKCHECK`）**：外层 `17×17` 边框色 Label（未选 `C_STRONG` `#4A4A52`、选中 `#E63B2E`）+ 内层 `15×14` 色块 Label（宽 15 DIP、高 14 DIP，整体向下微调 1 DIP 使勾号光学居中）（未选为暗色凹槽底 `#09090A`、选中 `#E63B2E` 并显示白色 `✓`；勾号用专用清晰勾选字体 `$FntTick` = 14px 700 字重 `微软雅黑 UI`，避免 `$FntSmall` 的小字号勾号发虚）+ 右侧文字 Label（`STY_LME` = `SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS`，高 17 DIP、与方框同顶对齐并垂直居中，超长省略号，字体 `$FntBody`；文字 Label 也可点击切换）；三个控件绑定同一回调翻转**脚本变量**（`$DoFlPath` / `$MigrateOldEnabled` / `$LaunchFlAfter`，`0/1`，由 `UpdateCheckBox` 统一刷新颜色与 `✓`）。**安装 Section 只读变量不读控件勾选状态**，因此静默安装与 GUI 行为完全一致且零 `BM_GETCHECK` 差异。安装方式页的两张模式卡同理（边框外层卡框 + 内部卡片 Label/标题/说明子 Label + 左侧方形 radio 小方块，状态全存 `$InstallModeSel` 变量，`UpdateModeCards` 按选中项切朱红边框/左侧 3px 条/radio 圆点）。
  - **进度条**：背景 Label `$P3Track`（`#09090A`，6 DIP 高）+ 前景 Label `$P3Fill`（`#E63B2E`，初始 4 DIP 宽），每阶段由 `UiSetProgress` 用 `SetWindowPos(..., 0x0016 = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)` 把 `$P3Fill` 宽度设为 `trackW * pct / 100`（最小 1 像素）并 `RedrawWindow` 刷新。**字体**统一 `gdi32::CreateFontW` 直接传**负像素高度** `-(N * $Dpi / 96)`、`lfCharSet=1`（DEFAULT_CHARSET）、`lfQuality=5`（CLEARTYPE_QUALITY）、字体族 `微软雅黑 UI`（不再用 NSIS `CreateFont`——它按磅换算像素会与 `$Dpi/96` 双重放大，且 `$(^Font)` 落到宋体点阵）；`MakeFonts`/`un.MakeFonts` 定义 7 档：`$FntTitle`（22px, 700）、`$FntCard`（15px, 700）、`$FntBtn`（13px, 700）、`$FntBody`（13px, 400）、`$FntSmall`（12px, 400）、`$FntPct`（40px, 700）、`$FntTick`（14px, 700）。
- **Z 序修正（`FixZOrder` / `un.FixZOrder`）**：`nsDialogs::CreateControl` 在 NSIS 中把后创建的控件放到更早创建控件的 Z 序下方（逆 Z 序），导致背景卡/边框盖住文字与按钮。模板提供 `FixZOrder`/`un.FixZOrder`：从 `GetWindow($HPage, 5)`（`GW_CHILD`）起沿 `GetWindow($0, 2)`（`GW_HWNDNEXT`）遍历兄弟窗口，逐个 `SetWindowPos(..., HWND_TOP=0, 0, 0, 0, 0, 0x0013 = SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE)` 提到顶层，使创建顺序即视觉上下层顺序。**全部 9 处 `nsDialogs::Show` 前（安装器 6 处：`WaitCreate`、`P1Create`、`P2Create`、`P3Create`、`P4Create` 成功/失败两个分支；卸载器 3 处：`un.U1Create`/`un.U2Create`/`un.U3Create`）都必须先 `Call FixZOrder` 或 `Call un.FixZOrder`**。
- **自绘回调中的关闭方式（实测修正）**：在 `nsDialogs` 自定义页 `OnClick` 回调或页内定时器回调里直接执行 NSIS `Quit` 只会设置退出状态、不会打破当前自定义页的模态消息循环（实测点「取消」后窗口滞留，需后续 `WM_CLOSE` 才退出）。因此 GUI 主动关闭统一改为 `SetErrorLevel` 后 `SendMessage $HWNDPARENT ${WM_CLOSE} 0 0`：`OnP1Cancel`（1223）、`OnWaitCancel`（1223）、`OnP4CloseError`（5）与卸载器 `un.OnU1Cancel`（1223），以及 `WaitTick` 30 分钟超时（124）；`.onInit` 参数校验与静默提权阶段的 `Quit` 不受影响、保持不变。
- **安装四步（左侧 180 DIP 宽导轨固定显示 `01 安装方式`、`02 目录与扫描`、`03 正在写入`、`04 安装完成`，当前步左侧 2px 朱红条 + `#1B1B1F` 底 + 朱红序号 + `#F3F3EF` 文字，其余项底 `#121214`、序号 `#6B6B68`、文字 `#A4A4A0`；导轨顶部是 `rail-vinyl.bmp` 黑胶贴图与 `NETMUSIC.VST3` 小字，底部三行技术标注与版本号）**：
  - 顶部语言与编译选项：`LoadLanguageFile "${NSISDIR}\Contrib\Language files\SimpChinese.nlf"`（纯自定义页不用 `MUI_LANGUAGE` 宏——实测 `LoadLanguageFile` 提供 `$(^Name)` 等系统语言串；卸载器同样加载）+ `RequestExecutionLevel user`、`Unicode true`、`SetCompressor /SOLID lzma`、`CRCCheck on`、`SetDatablockOptimize on`、`ShowInstDetails nevershow`/`ShowUninstDetails nevershow`、`Icon`/`UninstallIcon` 指向 `netmusic.ico`、`Caption`/`UninstallCaption`、完整 `VI*` 版本信息、`BrandingText ""`。
  - 步骤 `01 安装方式`：两张并排可选择模式卡，**左卡「仅当前用户（推荐）」**（安装到 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，绿色副标「免管理员权限 · 无需 UAC」）、**右卡「为所有用户安装」**（安装到 `C:\Program Files\Common Files\VST3\Netmusic`，警告色副标「需要管理员权限（会弹出 UAC）」），两卡各由边框外层 + 内层卡片 + 左侧 3px 高亮条 + 方形 radio 小方块（外框 + 圆点）+ 标题/副标/说明子 Label 组成，**默认选中左卡**（`$InstallModeSel` 初值取自 `$InstallMode` = 0，CurrentUser），点击任一卡片子控件走 `OnPickCU`/`OnPickAU` 后由 `UpdateModeCards` 按选中项切朱红边框/侧条/radio。卡片下方是「安装前说明」小标题 + 1px 边框内的多行只读 `EDIT`（`STY_INFO`、`$FntSmall`、凹槽底 `#09090A`、`EM_SETREADONLY`，内容为模板占位符 `INFO_BEFORE_TEXT`，含 research 非商业横幅与受限资产点名，可完整滚动阅读）与一行要点说明。页脚：「取消」（`OnP1Cancel` → `SetErrorLevel 1223` 后向 `$HWNDPARENT` 发 `${WM_CLOSE}` 立即关窗退出）与主按钮「下一步  →」（`OnP1Next` 把 `$InstallModeSel` 写入 `$InstallMode` 后发 `${WM_COMMAND} 1 0`）。**导轨只有 `01` 可点**：`OnRail1` 仅当 `$CurPage == 2` 时发 `${WM_COMMAND} 3 0` 返回 01 页；`OnRail2`/`OnRail3`/`OnRail4` 是空操作，不支持点导轨直接跳到 02/03/04（03/04 更不能在写文件期间跳离）。窗口客户区固定 900×560 DIP。
  - 步骤 `02 目录与扫描`（信息主页面，对齐 Preview A）：`STEP 02 / 04` 小字 + 标题 + 副标；模式摘要行用朱红字显示「安装模式：仅当前用户（免管理员）」或「安装模式：为所有用户（需要管理员权限）」（返回 01 改模式用页脚次级按钮「上一步」发 `${WM_COMMAND} 3 0`，本页没有独立的「更改」按钮）；「安装目录」小标题 + 凹槽色单行 `EDIT`（`STY_EDIT`、`$FntBody`，可编辑路径，`ComputeAutoDir` 自动填入默认目录直到用户改动）+ 次级按钮「浏览…」（`nsDialogs::SelectFolderDialog`）+ 页脚提示「安装目录即直接包含 Netmusic.vst3 文件夹的那个目录；/DIR 指定的目录原样使用」。下方 FL Studio 卡片：10×10 绿色 LED 方块（Label）+「已检测到 FL Studio」或「未检测到 FL Studio（仍可安装，稍后可在 FL 中手动添加搜索路径）」+ `$FlPathDisplay` 路径行；卡内两行 `MKCHECK` 勾选框——「自动登记 FL Studio VST3 搜索路径（plugclass=7，卸载精确回滚）」（默认勾选 `$DoFlPath=1`，受 `/NOFLPATH=1` 影响）与「自动覆盖升级旧版本（保留用户文件与配置）」（默认勾选 `$MigrateOldEnabled=1`；`$PrevFound == 1` 时下方显示「检测到已安装版本 <版本>：<位置>」（超长截断加 `...`），未检测到旧版时该副文案为空）。若检测到 FL 正在运行，卡片底部多显示一行 `#F5A623` 温和提示重启 FL 并重新扫描，**不杀进程**。卡下是红色错误行 `$P2Error`（如盘符根目录、未勾选迁移但目标目录有旧版）与一行运行时数据说明（`%LOCALAPPDATA%\NetmusicVST`，卸载保留）。页脚主按钮「立即安装  →」（`OnP2Install`：读 `$DirEdit` → 拒绝盘符根目录 → `NormalizeDir` 写 `$INSTDIR`/`$DirParam`/`$DirExplicit=1` 并提交 `$InstallMode`；AllUsers 且未提权时 `LaunchElevatedGui` 提权重启；`$MigrateOldEnabled == 0` 且目标目录就是旧版目录时报错拒绝；成功后发 `${WM_COMMAND} 1 0` 进入 03 页）。
  - 步骤 `03 正在写入` 与安装执行机制（**5 个页面全部是 `Page custom`，不使用 `PageEx instfiles`/`PageCallbacks`，也没有原生 `1004`/`1006` 控件**）：页面顺序为 `Page custom WaitCreate WaitLeave`（仅 `$AutoUpdateFlow == 1`（`/WAIT_PID` 自动更新流程）时显示，其余 `Abort` 跳过）→ `Page custom P1Create P1Leave` → `Page custom P2Create P2Leave` → `Page custom P3Create P3Leave` → `Page custom P4Create P4Leave`；卸载器对应 3 个 `UninstPage custom`（`un.U1Create`/`un.U2Create`/`un.U3Create`）。`P3Create` 建纯暗色自绘进度页：右上大号百分比 `$P3Pct`（`$FntPct` 40px 朱红、`STY_LCR`）、6 DIP 高轨道 `$P3Track`（`#09090A`）+ 前景 `$P3Fill`（`#E63B2E`，初始 4 DIP 宽）、阶段文本 `$P3Stage`、4 行阶段状态 `$P3Tag1..4`（`[--]` 待办 `#6B6B68` / `[..]` 进行中朱红 `#E63B2E` / `[OK]` 完成绿 `#34D399` / `[!!]` 失败红 `#EF4444`）与对应 `$P3Text1..4`、错误行 `$P3Err`，以及以 `ShowWindow(...,0)` 隐藏的主按钮占位 `$P3Close`。页面末尾 `${NSD_CreateTimer} P3Tick 90` 起 90ms 定时器（先 `Call FixZOrder` 再 `nsDialogs::Show`）：`P3Tick` 首拍用 `$P3Started` 防重入、`${NSD_KillTimer} P3Tick` 后 `Call DoInstall` 同步执行整个安装；`$InstallFailed == 1` 时把 `$InstallErrText` 写进 `$P3Err`，随后 `SendMessage $HWNDPARENT ${WM_COMMAND} 1 0` 自动前进到 04 页（`P3Leave` 兜底 `KillTimer`）。`DoInstall` 按阶段调 `UiSetProgress`（`$0`=百分比、`$1`=阶段文案：写 `$P3Pct` 文本、`SetWindowPos(..., 0x0016)` 改 `$P3Fill` 宽度并 `RedrawWindow` 刷新；节点 2→6→20→28→72→86→100）与 `UiSetTag`（更新 `$P3Tag1..4` 的 `[--]/[..]/[OK]/[!!]` 与阶段文字颜色），顺序为 `ReadOldFlMeta` → `MigratePrevious`（旧版清理/迁移）→ `PRE_CLEANUP_BODY` → `INSTALL_FILES_BODY` + `WriteUninstaller "$INSTDIR\Uninstall.exe"`（含两个 `FileExists` 存在性校验）→ `WriteUninstallKey` → `DoFlRegister`（**最后**登记 FL 搜索路径）。静默 `/S` 与 GUI 共用同一个 `DoInstall`：Section 只在 `${Silent}` 下 `Call DoInstall`（GUI 已由 `P3Tick` 执行，Section 为 no-op），失败 `SetErrorLevel 5`、其余非零 `$FinalExitCode` 原样退出。卸载器同构：`un.U2Create` 建进度页并起 90ms `un.U2Tick`，首拍 `Call un.DoUninstall` 后前进到 `un.U3Create`；静默卸载由卸载 Section 执行 `un.DoUninstall`。
  - 步骤 `04 安装完成`：`STEP 04 / 04` 小字 + 12×12 绿色 LED（`#34D399`）+ 标题「安装完成」+ 副标题「Netmusic VST3 v<版本> 已安装完成，重新扫描后即可在 FL Studio 中使用。」；失败分支（`$InstallFailed == 1`）改为红色 LED（`#EF4444`）+ 标题「安装未完成」+ 红色 `$InstallErrText` 与一行说明，主按钮「关闭」走 `OnP4CloseError`（`SetErrorLevel 5` 退出）。成功页摘要卡 4 行：安装目录（`$INSTDIR`）、FL 搜索路径（未开启时显示「未开启（/NOFLPATH=1 或已取消勾选）」，否则 `$FlResultText（槽位 N · plugclass=7）`）、旧版本处理（`$OldResultText`）、运行时数据（`%LOCALAPPDATA%\NetmusicVST`，卸载时保留），卡底一行卸载入口说明（「设置 → 应用 → 安装的应用」中的 Netmusic VST3，或安装目录下的 `Uninstall.exe`）。摘要卡下方是自绘勾选框「完成后启动 FL Studio」，**默认不勾选**（`StrCpy $LaunchFlAfter 0`）；未检测到 FL（`$FlDetected != 1`）时该勾选框置灰、不绑点击回调并改文案「完成后启动 FL Studio（未检测到 FL Studio）」。页脚次级按钮「打开安装目录」（`OnP4OpenDir` 执行 `ExecShell "open" "$INSTDIR"`）与主按钮「完成」：`OnP4Finish` 仅在 `$LaunchFlAfter == 1` 且 `$FlDetected == 1` 且 `$FlExe` 非空且文件存在时 `ExecShell "open" "$FlExe"`，随后 `SendMessage $HWNDPARENT ${WM_COMMAND} 1 0` 正常关闭（不写 `exitcode=0` 特判）。
  - 卸载器界面沿用同一套方案 A 暗色语言（`Caption "Netmusic VST3 卸载程序"`、DWM 深色标题栏、左侧导轨固定 `01 确认卸载`/`02 正在移除`/`03 卸载完成`、`un.BuildRail`/`un.FixZOrder`/`un.MakeFonts` 与安装器同源宏；导轨项均为空操作不跳页），**3 个 `UninstPage custom`**：`un.U1Create` 确认页（`UNINSTALL / 01` 小字、标题「卸载 Netmusic VST3」、说明将移除安装目录中的程序文件并回滚本安装登记的 FL Studio 搜索路径、凹槽框显示 `$INSTDIR`、说明 `%LOCALAPPDATA%\NetmusicVST` 的 `config.json`/`cache`/`logs`/`updates` 与安装目录中用户自加文件都会保留、次级「取消」（`un.OnU1Cancel` → `SetErrorLevel 1223` 后发 `${WM_CLOSE}` 立即关窗退出）与主按钮「确认卸载」）→ `un.U2Create` 进度页（`UNINSTALL / 02`、大号百分比 `$U2Pct` + 轨道/前景 `$U2Fill` 进度条 + `un.UiSetUnProgress` 阶段文案，末尾起 90ms `un.U2Tick`，首拍 `Call un.DoUninstall` 后前进）→ `un.U3Create` 完成页（`UNINSTALL / 03`、绿色 LED + 标题「卸载完成」+「已保留的数据」卡片列出 `%LOCALAPPDATA%\NetmusicVST` 中的 `config.json`（含网易云登录状态）、`cache`、`logs`、`updates` 下载缓存与安装目录中用户自己添加的文件，页脚提示可手动删除数据目录，主按钮「完成」）。`un.DoUninstall` 顺序：回滚 FL 搜索路径（`un.DoFlRollback`）→ 逐文件 `Delete` 载荷与废弃清理行 → `Delete "$INSTDIR\Uninstall.exe"` → 从 `licenses` 逐级向上做**不带 `/r` 的 `RMDir`** → 删本卸载键（进度节点 10/30/70/90/100）。静默卸载由卸载 Section 执行同一 `un.DoUninstall`。
  - **隔离桌面 GUI 验收与零桌面弹窗铁律（已实测修正，严禁 `SW_HIDE`）**：安装/卸载功能测试一律带原生 `/S`（可同时带 `/VERYSILENT` `/SUPPRESSMSGBOXES` `/NORESTART` 等兼容参数）+ 沙箱参数后台静默运行（单独验证 `/SILENT`/`/VERYSILENT` 映射时也必须放到隔离桌面并带硬超时兜底）。**严禁用 `WindowStyle=Hidden` / `SW_HIDE` 启动 NSIS 安装器**（NSIS stub 检测到 `SW_HIDE` 启动会直接当作静默安装执行并退出！）。GUI 页面与进度/完成页验收统一走**隔离 Win32 桌面**：`$env:PI_SCRATCH_DIR\nsis-iso-desk.psm1` 的 `IsoDeskApi::StartOnDesk` 在 `CreateDesktop` 建出的不可见桌面上启动本机 worker 进程（`pwsh -EncodedCommand <base64 UTF-16LE>` 执行 `$env:PI_SCRATCH_DIR\gui-worker.ps1`），外层用 `WaitForSingleObject` 做 ≤120s 硬超时强杀兜底，收尾只清理本次桌面进程并 `CloseDesktop`，用户当前桌面零窗口。截图用 `$env:PI_SCRATCH_DIR\nsis-canvas.psm1` 的 `[CanvasShot]`：主窗口按标题精确找（`FindMainByTitle('安装程序')` / `'卸载程序'`，宽 ≥500、高 ≥400 以排除 50×50 辅助窗）；静态页用 `SaveFull`（`PrintWindow` 取根窗口框架 + 逐子控件 `GetWindowDC` 彩色兼容 DC `BitBlt` 合成，同时缓存真实 DWM 深色标题栏像素条）；安装 03 / 卸载 02 进度页用 `SaveLive`（不发消息、非阻塞逐子控件 `GetWindowDC` 抓当前画面拼到缓存画布）。旧稿的 `Start-IsoSetup`/`Save-IsoWindowBmp`（整窗 `PrintWindow`）在多层自绘 STATIC 上会拍到黑块或背景盖字，已废弃不用。候选帧转 PNG 后做像素审计（深色占比、默认灰占比、蓝嫌疑、朱红存在）+ 人工逐张看图双重验收。**绝不点击 04 页的「完成」按钮**（本机检测到 FL 时若勾选状态异常可能启动真实 FL Studio），关 04 页统一用 `PostMessage WM_CLOSE`；点击按钮避免用会误匹配隐藏标签的前缀匹配（卸载完成页用 `WM_CLOSE` 或精确匹配「完成」按钮）。**任何隔离桌面 GUI 测试必须传沙箱 `/UNINSTALLSUBKEY`、`/PREVSUBKEY`（或独立测试名，传 `/UNINSTALLSUBKEY` 即进入隔离模式）、沙箱 `/FLREGKEY` 与 scratch 下 `/DIR=`**，确保即使点「立即安装」也绝不触碰真实 `G:\FL26` 旧安装、真实卸载键与真实 FL 搜索路径槽位。每页至少截 01、02、03 进行中态（如 28% 写入帧）、04 完成态、卸载确认与卸载完成各一张 PNG 到 scratch 供复核，并以像素审计断言深炭黑 `#0C0C0D`/`#121214` 为主、默认灰占比 <0.1%、无蓝按钮、朱红 `#E63B2E` 存在且卡片文字/边框/按钮无遮挡。

## 5. 权限提升、FL 搜索路径与卸载安全

### 5.1 权限与 UAC（CurrentUser 全程零 UAC）

官方 `MultiUser.nsh` 不适合本需求：它把 manifest 设为 `RequestExecutionLevel admin`（导致 `/CURRENTUSER` 也弹 UAC），且官方 NSIS 3.13 zip **不附带 `UAC.dll`**。因此自实现精简权限逻辑：

- manifest `RequestExecutionLevel user`（asInvoker）。`UserInfo::GetAccountType` 返回 `Admin` 代表当前进程已提权（UAC 下未提权的管理员组成员返回非 `Admin`）。
- 最终模式为 AllUsers 且未提权时：
  - GUI：在确认模式后以 `ExecShell "runas"` 重组参数（模式为 `/ALLUSERS`、保留显式/当前目录 `/DIR="..."` 及必要选项）重启提权安装器，未提权父进程退出（`ExecShell` 返回 `<=32` 表示 UAC 取消/失败，提示中文错误或非零退出）。
  - 静默 `/ALLUSERS`：为避免父进程提前退出返回假 0，使用 `$TEMP` 一次性退出码文件：`ExecShell "runas"` 带 `/ELEVATEDCHILD` 与 `/EXITCODEFILE=` 启动子进程，父进程有界轮询读取子进程写入的真实退出码后删除文件并以同码退出；UAC 取消返回非零（1223）。
- 访问卸载注册表、Common Files 与 FL 搜索路径时显式 `SetRegView 64`（匹配 FL 64 位与系统 64 位视图），函数结束 `SetRegView lastused` 恢复。CurrentUser 默认目录通过 `GetKnownFolderPath` 的 `FOLDERID_LocalAppData`（`{F1B32785-6FBA-4FCF-9D55-7B8E7F157091}`）计算真实 LocalAppData，避免 `SetShellVarContext` 造成路径偏移。

### 5.2 命令行参数

支持用户参数：

- 静默与兼容：`/S`（NSIS 原生大小写敏感，原生置 silent）、`/SILENT`、`/VERYSILENT`（脚本内检测调 `SetSilent silent`）；`/SUPPRESSMSGBOXES`、`/SP-`、`/NORESTART` 兼容接收忽略。
- 模式与目录：`/CURRENTUSER`、`/ALLUSERS`、`/DIR=<目录>`（支持 `/DIR="D:\中文 空格目录"`，值原样作 `$INSTDIR` 并置 `$DirExplicit=1` 禁止记忆目录覆盖）、NSIS 原生 `/D=<目录>`（无引号且必须为最后一个参数）。`$INSTDIR` 优先级：显式 `/DIR` 或 `/D` > 上次安装 `InstallLocation` > 当前模式默认目录。拒绝把 `$INSTDIR` 设为盘符根目录。
- 其它：`/NOFLPATH=1`（关闭 FL 搜索路径自动登记，默认开启）、`/LOG=<文件>`（自定义文本日志，NSIS `FileWrite` 写 UTF-16LE 带 BOM；记录模式、目录、旧版迁移、FL 登记动作、结果等关键里程碑）、`/WAIT_PID=<十进制PID>`（等待指定宿主进程退出后覆盖安装，见第 6 节）。

测试沙箱隔离参数（`verifyPackage` 专用，严格校验）：

- `/UNINSTALLSUBKEY=<name>` 与 `/PREVSUBKEY=<name>`：`name` 非空、长度 ≤128、只含 `[A-Za-z0-9._-]`（拒绝 `\`、`/`、`.`/`..`，防逃逸出 `Uninstall` 根键）。**只要传了其中之一即进入卸载键隔离模式**：卸载键只读写 HKCU `Software\Microsoft\Windows\CurrentVersion\Uninstall\<CurrentName>`（默认 `{{APP_ID}}`）与 `<PrevName>`（默认等于 `CurrentName`），绝不读写 HKLM、绝不读取/执行生产 `Netmusic.VST3.G1oow` 或 `Netmusic.VST3.G1oow_is1` 卸载键。卸载器收到 `/UNINSTALLSUBKEY=<CurrentName>` 只删 HKCU 该测试键。
- `/FLREGKEY=<HKCU相对路径>`：默认 `SOFTWARE\Image-Line\Shared\Plugin search paths`；覆盖值必须以大写不敏感的 `SOFTWARE\` 开头、不含 `..` 段、不含前导反斜杠或 `HKEY` 字样，且**只作用于 HKCU**。实际使用的根键写入卸载键 `NetmusicFlRegKey` 值，卸载器据此回滚同一根键（卸载时无需重传）。

### 5.3 FL Studio 搜索路径登记与精确回滚（用户本次授权）

实测本机真实结构（`reg query ... /reg:64`）：

- `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List` 下有 DWORD `Count` 和数字命名的子键 `"0"`、`"1"`、…（本机 `0..9`）。
- 每个数字子键含：`custom`（DWORD，内建 `0`、自定义 `1`）、`path`（REG_SZ，尾部带 `\`，如 `C:\Program Files\Common Files\VST3\`）、`plugclass`（DWORD，VST3=`7`、VST2 默认 `0`）、`selected`（DWORD `0`/`1`）。FL 界面新增的自定义路径默认 `plugclass=0` 只扫 VST2 `.dll`，这是用户过去必须手改注册表才能扫到 `.vst3` 的根因。
- `HKCU\SOFTWARE\Image-Line\Shared\Paths` 下有 `Install path`、`FL Studio`（`FL64.exe` 路径）、`Shared data`，用于只读检测 FL 是否安装并在页面展示。

登记与卸载规则（在 `/FLREGKEY` 指定的根键 `List` 下操作）：

1. 路径比较规范化（统一末尾 `\`），不区分大小写（`StrCmp`）。目标路径为 `<INSTDIR>\`（直接包含 `Netmusic.vst3` 的目录）。
2. **绝不修改 `custom=0` 的内建搜索路径任何值**；**绝不删除数字子键**（避免 FL `List` 出现索引空洞），回滚采用恢复槽位值而非删键。
3. 决策矩阵与卸载回滚：

| 场景 | 安装动作 | `NetmusicFlMode` | 卸载回滚 |
|---|---|---|---|
| 精确路径已存在且已是 `plugclass=7, selected=1`（或内建 `custom=0` 已覆盖） | 不修改 | `0` | 不动 |
| 精确路径已存在、`custom=1`，但 `plugclass`/`selected` 不对 | 记下原 `plugclass`/`selected`，改为 `7`/`1` | `3` | 仅当当前 `path` 仍等于安装记录路径时恢复原 `plugclass`/`selected` |
| 无精确匹配，存在空闲自定义槽（`custom=1` 且 `path=""`） | 复用最小编号空闲槽 `k` 写 `path`/`custom=1`/`plugclass=7`/`selected=1` | `2` | 仅当当前 `path` 仍匹配时恢复为 `path=""`、`custom=1`、`plugclass=0`、`selected=0` 的空闲槽形态 |
| 无精确匹配也无空闲槽 | 在 `maxIdx+1` 新建子键写上述值；必要时更新 `Count` 并记录原值/写入值 | `1` | 同模式 `2` 恢复为空闲槽（不删子键）；若 `Count` 被本次改过且当前仍等于安装写入值，恢复原 `Count` |

- 回滚前检查「该槽当前 `path` 等于安装记录的 `NetmusicFlPath`」：**若用户在安装后用 FL 或注册表把这个槽改成了别的目录，卸载完全不动它**。
- 回滚元数据（`NetmusicFlRegKey`、`NetmusicFlMode`、`NetmusicFlSubkey`、`NetmusicFlPath`、原/新值）存放在本次卸载注册键下，卸载时先回滚 FL 槽位再删卸载键。
- 检测到 FL 正在运行（`tasklist` 只读查询 `FL64.exe` 等）时仅在页面提示用户安装后重启 FL 并重新扫描；**安装器与卸载器都不结束 FL 进程**。卸载器执行 FL 回滚不删 `%LOCALAPPDATA%\NetmusicVST`。

### 5.4 自动覆盖升级（含 Inno 旧版迁移）

- 生产模式查找已装旧版：HKCU/HKLM（`SetRegView 64`）`Uninstall\Netmusic.VST3.G1oow`（前版 NSIS，按 `InstallMode` 判断权限模式）与 `Uninstall\Netmusic.VST3.G1oow_is1`（旧 Inno，按 hive 判断：HKLM=AllUsers、HKCU=CurrentUser），读取 `InstallLocation` 与卸载命令。优先选取与本次 `$INSTDIR` 相同的实例，否则取当前模式对应的已登记实例。
- 严格顺序（避免旧卸载器删掉新装文件或新卸载键）：
  1. 若发现旧版：先调用旧卸载器清理旧安装——Inno `unins000.exe` 用 `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART` 执行并做最长 90 秒轮询（等待旧 `unins000.exe`/旧卸载项/旧主插件二进制消失）；前版 NSIS `Uninstall.exe` 传 `/S` 等定位参数并按 NSIS `_?=` 同步机制等待（实测行为见第 10 节验证记录）；隔离模式下的测试假卸载器执行其记录的 `QuietUninstallString` 并有界轮询。旧卸载器非零退出或超时未完成 → 写日志、**非零中止安装**，绝不继续复制文件造成新旧混杂。
  2. 若旧卸载器文件已不存在（残留卸载键），只按已知相对文件路径清理旧目录中的安装载荷（绝不 `RMDir /r` 删除用户文件），并在确认 `InstallLocation` 匹配后删除该残留旧卸载键。
  3. 迁移清理完成后才写入新 bundle 载荷、`WriteUninstaller` 到 `$INSTDIR\Uninstall.exe`（若 `{{NSIS_PREINSTALL_CLEANUP}}` 用于清理废弃旧模型 `skey.onnx` 等，在复制新文件前执行）。
  4. 写入新卸载键与 `InstallMode` / `UninstallString` / `QuietUninstallString` 等值（两个卸载串都自带 `/CURRENTUSER` 或 `/ALLUSERS`，保证从「应用和功能」直接卸载时能删对键；`/UNINSTALLSUBKEY=$CurrentName` 只在沙箱模式 `$Sandbox == 1` 时附加，生产卸载串绝不含它，见 §5.5）。
  5. **最后**执行新 FL 搜索路径登记（确保旧卸载器对旧路径的 FL 回滚已先完成，不会把新登记路径冲掉）。

### 5.5 卸载与数据目录安全

- 卸载顺序：FL 搜索路径回滚 → `Delete` 卸载元数据内逐文件载荷与废弃清理行 → `Delete "$INSTDIR\Uninstall.exe"` → 对已知目录只做**不带 `/r` 的 `RMDir`**（从 `Contents\Resources\licenses` 逐级向上到 `Netmusic.vst3` 与 `$INSTDIR`）→ `DeleteRegKey` 删除本卸载键。
- 因为卸载全部按已知载荷逐文件 `Delete`、目录只非递归 `RMDir`，**用户后来放进 `$INSTDIR` 或 bundle 内的额外文件与非空目录原样保留**（即使 `Uninstall.exe` 自拷贝临时运行，调用方按轮询等待其结束确认）。绝不 `RMDir /r $INSTDIR`，绝不删除 `%LOCALAPPDATA%\NetmusicVST`（含明文 Cookie 的 `config.json`、`cache`、`logs` 以及下载缓存 `updates\` 均保留，文档明确告知用户可手动清理）。
- `INSTALL.md` 与 Release Notes 如实说明卸载器路径、静默参数与数据目录保留策略（`verifyPackage` 校验 `INSTALL.md` 必需关键词）。
- 卸载串与沙箱边界：`UninstallString` 为 `"<InstallDir>\Uninstall.exe" /CURRENTUSER` 或 `... /ALLUSERS`（不带静默参数），`QuietUninstallString` 同值再加 `/S`；两者都按 `InstallMode` 写 `/CURRENTUSER` 或 `/ALLUSERS`。**仅当 `$Sandbox == 1`（命令行传了 `/UNINSTALLSUBKEY` 或 `/PREVSUBKEY`）时才额外拼 `/UNINSTALLSUBKEY=$CurrentName`**，生产安装的卸载串绝不含 `/UNINSTALLSUBKEY`（避免测试隔离参数泄漏到真实「应用和功能」卸载命令）。卸载器选择注册表 hive 的顺序：`$Sandbox == 1` 恒用 HKCU → 显式 `/ALLUSERS` 用 HKLM → 显式 `/CURRENTUSER` 用 HKCU → 否则比较 `InstallLocation` 与 `$INSTDIR` 判定（全程 `SetRegView 64`）；读取的 `InstallMode`/`InstallLocation` 值名与 `src/plugin/net/update.cpp` 一致。

## 6. 插件内「检查更新」与自动下载安装

### 6.1 用户体验与状态机

设置抽屉在 `04 运行时目录`（含路径框与提示行）之后、`保存设置 / 清理缓存` 按钮行之前新增 **`05  版本与更新`** 区块（保存/清理动作按钮继续位于抽屉内容底部），全部颜色用 `Pal::*` 令牌、随 `config.zoom` 缩放。状态流：

- `Idle`：显示当前版本（来自构建生成的 `NETMUSIC_VERSION_UTF8`），按钮「检查更新」。
- `Checking`：后台查询 GitHub 最新正式版，按钮禁用显示检查中。
- 已是最新 / 当前高于最新：提示「已是最新版本」或「当前版本高于最新发布版」（开发构建常见），按钮可重新检查。
- 发现新版本 → **自动开始下载**：状态行显示新版本号与下载百分比/MB，主按钮变为「取消下载」可中断。
- 下载并 SHA-256 校验通过 → `ReadyToInstall`：主按钮「安装更新」，提示已校验哈希，安装前请保存工程并关闭 FL Studio。
- 点击「安装更新」：现场重算安装包 SHA-256 与已验证哈希一致后拉起外部安装器（不加 `/VERYSILENT`，让安装器显示等待窗口）；状态提示「安装器已启动，请保存工程后退出 FL Studio 以自动完成更新」。安装器绝不强杀 FL 进程，避免用户工程丢失。
- 失败进入可重试错误态（错误文案中文、`Pal::Danger`），日志只记事件与状态/错误摘要，不记录 Cookie。

### 6.2 更新源、资产匹配与测试覆盖门控

- 生产 API：`https://api.github.com/repos/G1oow/Netmusic/releases/latest`（GET；`User-Agent: Netmusic-VST/<version>`、`Accept: application/vnd.github+json`、`X-GitHub-Api-Version: 2022-11-28`），生产**强制 HTTPS**。超时与响应体大小上限受限，非 200 给中文错误（403/429 限流、404 无发行版等单独文案）；拒绝 `draft=true`；`tag_name` 去 `v`/`V` 前缀后按数值 `X.Y.Z` 与当前 `NETMUSIC_VERSION_UTF8` 比较。
- 资产匹配：精确匹配 public 安装包 `Netmusic-<version>-win-x64-setup.exe` 与同名 `.sha256` 资产（插件内更新面向公开 `public` 发行包；研究受限包不作为插件内自动更新目标）。下载 URL 生产强制 `https://`；WinHTTP 跟随 GitHub 302 到 CDN（301/302/307/308，最多有限跳数），**禁止 `https` → `http` 降级重定向**。
- 测试覆盖环境变量 `NETMUSIC_UPDATE_API_BASE`（基址或完整 API 地址以代码实现与 `AGENTS.md` 说明为准）：与 `NETMUSIC_API_BASE` 相同的安全门控——**仅当 `Runtime::TestMode()`（`NETMUSIC_EDITOR_TEST=1`）开启且目标为 `http://` 回环地址（`127.0.0.1` / `localhost` / `[::1]`）时生效**，生产模式或任意非回环地址一律忽略并回退生产 HTTPS API。只有处于该 TestMode 回环覆盖生效状态时，下载 URL 才允许回环 `http://`（供本地 `nettest` 端到端测试），生产永远要求 `https://`。

### 6.3 下载落盘与 SHA-256 强校验

- 保存目录为 `<DataDir>\updates\`（开发构建为仓库 `.runtime\updates\`，安装版为 `%LOCALAPPDATA%\NetmusicVST\updates\`——属于运行时数据目录下的子目录，**插件 bundle 与安装目录仍永不写入**）。下载写 `<setupName>.part`，支持进度回调与取消原子标志。
- `.sha256` 解析：兼容 UTF-8 BOM 与 CRLF/LF；取有效行第一个 token 必须恰好 64 个 hex 字符（大小写均接受，统一转小写比较），文件名 token（兼容 `*` 前缀）必须精确等于所下载 `setupName`（防止张冠李戴的哈希文件）。
- SHA-256 用 Windows 10+ 自带 CNG（`bcrypt.lib`，`BCryptOpenAlgorithmProvider(BCRYPT_SHA256_ALGORITHM)` 等分块计算）流式算文件哈希，不引入第三方哈希库。
- 就绪条件全部满足：文件 ≥ 最小尺寸且 `MZ` 头；GitHub asset `size` 为正整数时与实际字节数一致；`.sha256` 文件名匹配；实算 SHA-256 等于期望 hex。**全部通过才用 `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING)` 原子替换正式文件**；任何失败或取消删除本次 `.part`，且**不破坏此前已下载验证好的正式安装包**。点击安装前再次现场重算磁盘文件 SHA-256 防下载后被替换。

### 6.4 拉起安装器参数与宿主生命周期

- 拉起前只读注册表（`KEY_WOW64_64KEY`）判断已安装位置与模式（顺序：HKCU NSIS `Netmusic.VST3.G1oow` → HKLM 同键 → HKCU Inno `Netmusic.VST3.G1oow_is1` → HKLM Inno 同键；取首个 `InstallLocation` 非空项；`InstallMode==1` 或键在 HKLM 用 `/ALLUSERS`，否则 `/CURRENTUSER`）。未找到卸载键（如开发构建）传 `/CURRENTUSER` 且不传 `/DIR`（沿用安装器默认/记忆目录）。
- 启动参数形如：`/CURRENTUSER /DIR="<InstallLocation>" /WAIT_PID=<GetCurrentProcessId()>`（开发无安装记录时不含 `/DIR`；AllUsers 安装时 `/ALLUSERS`）。**不含 `/VERYSILENT` 或 `/S`**，使安装器显示「等待 FL Studio 关闭」窗口。
- 安装器 `/WAIT_PID` 处理：用 `OpenProcess` 打开目标 PID 句柄（`SYNCHRONIZE` 权限）检测进程是否仍活；若已退出直接进入后续安装；若仍活则显示 `nsDialogs` 等待页，以 `nsDialogs` 500ms 定时器调用 `GetExitCodeProcess` 非阻塞检测（退出码不再等于 `STILL_ACTIVE=259` 即认为已退出），检测到时关闭句柄并自动触发 Next 前进；后续普通向导页在 `$AutoUpdateFlow` 下 Pre 自动跳过，直接执行安装进度页与完成页。静默模式带 `/WAIT_PID` 时在安装前同步等待该 PID 退出（保证静默调用方返回 exit 0 时安装已完成）。超时（30 分钟）或用户点取消返回非零退出码，不强杀宿主。

### 6.5 线程与日志安全

- 检查、下载与哈希计算在后台 worker 线程；沿用项目现有扫码登录/分析 worker 的取消原子量 + 代际 token + UI 线程消息/队列 drain 模式，关闭抽屉不取消进度，销毁视图时取消并安全回收 worker，禁止后台线程在对象析构后访问 UI 成员或向失效窗口发状态更新。进度回调节流避免消息洪泛。关键节点写诊断/桥接日志（`update-check` / `update-download` / `update-launch` 等），不含 Cookie 或登录态。

### 6.6 威胁模型与已知局限（如实披露）

- HTTPS + GitHub Release 同源 `.sha256` 校验能防传输损坏、下载截断、网络中间人篡改单一下载体以及磁盘 `.exe` 下载后被局部替换（启动前复核）；但**若 GitHub 仓库/账号或 Release 页面被完全控制，攻击者可同时替换安装包与 `.sha256`**。要防御这种发布源整体失陷必须引入 Authenticode 代码签名（或离线签名公钥固定校验）。
- 安装器与插件目前**仍未做代码签名**，SmartScreen「未知发布者」提示不变（与 Inno/NSIS 无关）。文档继续要求核对官方 Release 与 `.sha256`。

## 7. 构建、测试与 `verifyPackage` 自验

- `scripts/build.mjs` 把新增的更新模块源文件加入插件与 `nettest`（以及需要的测试宿主）编译列表并链接 `bcrypt.lib`；既有增量编译、原子 `.obj`、VERSIONINFO、许可门禁与 `build.mjs --self-test` 逻辑不变。
- `nettest` 新增 `updatetest`（更新源门控、版本比较、SHA-256 标准向量、`.sha256` 解析、启动参数构造与本地回环 HTTP 全链路：成功下载校验、篡改哈希拒绝且不破坏旧正式文件、文件名张冠李戴拒绝、HTTP 403/404/500/坏 JSON/缺资产拒绝、302 跟随、取消清理），纯离线断言并入 `selftest`（CI `build.mjs --test` 自动覆盖）。本地按用户要求**不运行 `editortest.exe`**；抽屉新增区块涉及的 `editortest` 矩形/滚动断言同步精确更新（不删除不放宽，CI 继续执行）。
- 由于开发者本机可能有真实旧 Inno 安装（如 `G:\FL26\Plugins\Netmusic` 对应 `HKCU\...\Uninstall\Netmusic.VST3.G1oow_is1`）和真实 FL 搜索路径，新 `verifyPackage` 不再依赖「先备份真键再覆盖真键再恢复」的冒险方式，而是：
  - 所有测试安装/卸载调用统一传沙箱隔离参数（`/UNINSTALLSUBKEY=Netmusic.VST3.G1oow.Verify.<pid>`、`/FLREGKEY=SOFTWARE\NetmusicVST.VerifyTest.<pid>\Plugin search paths`，迁移测试另传 `/PREVSUBKEY=...`），保证安装器只触碰这些专用 HKCU 测试键与临时目录。
  - 测试开始与结束对真实 `Netmusic.VST3.G1oow_is1`（HKCU/HKLM）与真实 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths` 做 `reg query /s /reg:64` 快照并**断言前后逐字符一致**，证明零侵入；`finally` 删除沙箱卸载子键与沙箱 `HKCU\SOFTWARE\NetmusicVST.VerifyTest.<pid>` 测试树并清理 `verifyRoot`。
  - `verifyPackage` 保留并覆盖：`.sha256` 与 PE 头、中文+空格路径静默安装 exit 0、HKCU 卸载项与 `Uninstall.exe`/`UninstallString`/`QuietUninstallString`/`InstallLocation` 核对、安装文件集合精确等于 `layout.paths + Uninstall.exe` 且逐文件 sha256/size 一致、无 `model\` 与旧卸载器残留、Cookie 明文扫描、`INSTALL.md` 必需文案、`probe` 冒烟与安装树零改动、`nettest paths` 数据目录规则与 `NETMUSIC_DATA_DIR` 覆盖、`modelpath` 精确解析与 `NETMUSIC_MODELS_DIR` 独占、`modelinstalltest` 真实 ONNX 推理、覆盖安装保留用户文件、迁移旧沙箱实例到不同目录自动清理旧载荷与旧卸载键、沙箱 FL `List` 种子下的槽位复用/`plugclass=7`/`selected=1` 与内建 `custom=0` 不变、卸载后槽位精确恢复、`/NOFLPATH=1` 对照、按注册表 `QuietUninstallString` 卸载、多个数据区偏移篡改副本每一个非零退出且零文件残留。卸载器因 NSIS 自拷贝机制原进程可能先退，调用方用有界轮询等待 `Uninstall.exe`、卸载键与载荷全部消失再断言。

## 8. 被否决/未采用的替代方案

- **保留 Inno 只换 UI**：用户已明确要换框架为 NSIS 3，未选。
- **NSIS 无边框全自绘窗口 / 第三方皮肤 DLL / 默认 MUI2 灰按钮外壳**：无边框自绘需大量 Win32 消息钩子且拖动/最小化/Snap 易出 bug，第三方皮肤 DLL 审计与许可成本高，默认 MUI2 灰按钮外壳已被用户明确否定；故采用纯 `nsDialogs` 全客户区自绘平面控件 + DWM 原生深色标题栏（方案 A）。
- **官方 `MultiUser.nsh` 混合权限模式**：官方 zip 无 `UAC.dll`，`MULTIUSER_EXECUTIONLEVEL Admin` 会让免管理员 `/CURRENTUSER` 也弹 UAC；未采用（仅借鉴其 `SetRegView`/已知目录处理思路，权限提升自实现）。
- **WiX / MSI**：用户本次已选 NSIS；MSI 工具链（.NET SDK + WiX）体积与 bundle 内非 MSI 原生卸载器语义（逐文件保留用户额外文件）成本仍如 ADR 0013 所述，未采用。
- **默认安装目录去掉末级 `Netmusic` 直装 `Common Files\VST3`**：用户本次未勾选「默认直装标准 VST3 目录」，保留 Issue #22 的 `...\VST3\Netmusic` 末级目录归属，靠自动登记 FL 搜索路径解决扫描发现问题。
- **插件内强杀 FL 立即热替换 DLL**：正在加载的 VST3 模块文件被 FL 进程锁定，强杀宿主会丢失未保存工程，明确否决；统一走外部安装器 `/WAIT_PID` 等用户保存退出后安装。
- **把自动下载安装包放系统 `%TEMP%` 或安装目录**：安装目录保持纯净是硬约束，`%TEMP%` 易被清理；统一放数据目录 `updates\` 子目录并文档化。

## 9. 后果

- 正面：安装器换为用户选定的 NSIS 3.13（纯 zip 工具链，bootstrap 零系统安装、零注册表残留清理）；深炭黑胶 + 信号朱红品牌向导；CurrentUser 免管理员全程无 UAC；默认自动登记 FL VST3 搜索路径（`plugclass=7`），用户不再手动改注册表且卸载可安全回滚；支持从旧 Inno 安装无缝自动覆盖升级；插件设置抽屉内可检查更新、自动下载并强校验 SHA-256，由安装器等待 FL 退出后自动完成更新。
- 代价与注意：
  - 新增维护面：NSIS 脚本（权限提升、迁移等待、FL 槽位回滚状态机）与插件更新模块（HTTP/哈希/UI 状态机）需要持续测试；`verifyPackage` 因此新增沙箱迁移与 FL 沙箱键断言（测试本身覆盖加强）。
  - `updates\` 下载的安装包会占用用户数据目录磁盘空间（每份约十几 MB），卸载插件保留数据目录时它也会保留，已在文档中说明清理方式。
  - 若 FL 正在运行时执行安装/卸载，FL 可能直到重启并重新扫描后才加载新搜索路径；若用户在安装后用 FL Plugin Manager 改动过安装器写入的那个槽位路径，卸载器尊重用户后续改动不回滚它。
  - 未做 Authenticode 代码签名与发布源整体失陷防护（见 §6.6）。
  - 远端 GitHub Actions 的 NSIS 打包链路在本地验证通过前仍需 CI 实跑确认；本地不运行 `editortest.exe` 的约定保持不变。

## 10. 验证记录

> 仓库独立工作目录：`F:\Work File\Netmusic-nsis`，本地分支 `feat/nsis-installer`；**未 push、未开 PR**。下列结果均为本地实测；未覆盖/边界项单列在 §10.5，不省略不淡化。

### 10.1 离线自测与静态门禁（全部退出码 0）

| 命令 | 结果 |
|---|---|
| `node scripts/bootstrap-toolchain.mjs --self-test` | 231 条断言，0 网络请求（含 NSIS 3.13 三镜像 sha256/size pin、便携解压与 `isNsisComplete` 完成判定自检） |
| `node scripts/build.mjs --self-test` | 87 条断言 |
| `node scripts/package-release.mjs --self-test` | 123 条断言（纯离线：不联网、不调 `makensis`、不真实安装；覆盖 15 占位符、模板与沙箱契约、许可门禁、research 模式命名与横幅、命令行与哈希解析等） |
| `node scripts/check-release-workflow.mjs` | `WORKFLOW CHECK OK (197 checks)`，退出码 0 |
| `node scripts/check-release-tag.mjs v0.2.0` | `tag v0.2.0 与 VERSION（0.2.0）一致`，退出码 0 |

模板静态 lint（掌舵者 scratch 检查）：0 error / 0 warning。

### 10.2 构建与插件后端测试（本地已跑通，退出码 0）

- `node scripts/build.mjs` 成功：生成 `dist/Netmusic.vst3`（含 `onnxruntime.dll`、`Contents/Resources` 模型与许可）与测试宿主；**本地未运行 `editortest.exe`**（见 §10.5）。
- `build\probe.exe`：`[probe] SUCCESS`。
- `build\nettest.exe selftest`：`selftest=ok`（更新模块离线断言并入 `selftest`）。
- `build\nettest.exe updatetest`：通过——本地回环 HTTP 全链路：版本比较、SHA-256 标准向量、`.sha256` 解析与文件名匹配、302 跟随、哈希篡改拒绝且不破坏旧正式文件、403/404/500/坏 JSON/缺资产拒绝、取消与 `.part` 清理、启动参数不含 `/S`/`/VERYSILENT` 等。
- 插件设置抽屉新增 `05  版本与更新` 区块（位于 `04  运行时目录` 之后、保存按钮行之前）。

### 10.3 安装器端到端沙箱验证（`node scripts/package-release.mjs --skip-build` 每次自动执行 `verifyPackage`，退出码 0）

关键节点（与 §7 一致）：中文+空格目录静默安装 exit 0；卸载键字段（`InstallLocation`/`InstallMode`/`UninstallString`/`QuietUninstallString`）与 `Uninstall.exe`；安装文件集合精确等于 `layout.paths + Uninstall.exe` 且逐文件 sha256/size 一致、无并列 `model\`；Cookie 明文扫描与 `INSTALL.md` 必需文案；`probe` 冒烟前后安装树零改动；stray `AGENTS.md` 下 `nettest paths` 与 `NETMUSIC_DATA_DIR` 覆盖；`modelpath` 精确解析与 `NETMUSIC_MODELS_DIR` 独占；`modelinstalltest` 真实 ONNX 推理（BPM 与调性均来自模型而非 DSP 回退）；同键覆盖安装保留用户文件；沙箱 FL `List` 槽位复用 / `plugclass=7` / `selected=1` / 内建 `custom=0` 不动与卸载精确回滚；`/NOFLPATH=1` 前后快照不变；Inno `_is1` 与 NSIS 旧版迁移 A→B（清理旧载荷与旧卸载键）；按 `QuietUninstallString` 卸载；4 个数据偏移篡改副本全部非零拒绝且零残留；卸载自删除完成。

**真实环境前后快照逐字节一致**：HKCU/HKLM 真实 Inno `_is1` 与 NSIS 卸载键、真实 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths`、`G:\FL26\Plugins\Netmusic` 文件清单均未改变（独立 `env-compare` 6 组快照全部 `IDENTICAL`）。

### 10.4 补充沙箱冒烟与 GUI 视觉审查（隔离 Win32 桌面，用户桌面零弹窗）

- `sandbox-nsis-smoke.mjs`：15/15 PASS——纯 `/S` 与 `/SILENT`（脚本 `SetSilent silent`）隔离桌面静默（`/VERYSILENT` 组合参数由 `verifyPackage` 每次静默安装覆盖）、4 类非法参数退出码 87、盘符根拒绝、`/WAIT_PID` 真实等待存活进程退出后才继续、沙箱清理与真实注册表逐字节一致。
- GUI 审查：在隔离桌面完整走通安装 01→02→03→04 与卸载确认→进度→完成；抓取 01、02、03 进行中（28% 写入帧）、04 完成、卸载确认、卸载完成等 PNG，人工逐张复核 + 像素审计（深炭黑 `#0C0C0D`/`#121214` 为主、默认灰壳 <0.1%、无蓝按钮、朱红 `#E63B2E` 存在，`微软雅黑 UI` 无宋体点阵，卡片文字/边框/按钮无遮挡，当前用户卡高亮正确、模式卡高亮状态经 `UpdateModeCards` 修正并复核）。
- 补充 GUI 导航与取消实测（隔离桌面，全程不点「立即安装」）：P1→02 后点「上一步」按钮返回 01、再次进 02 后点左侧导轨「安装方式」返回 01 均通过；P1「取消」、`/WAIT_PID` 等待页「取消」（对存活测试进程挂起时点击）、卸载器 U1「取消」三个按钮点击后**立即自行关窗**（安装与等待取消退出码均为 1223；U1 取消后已安装载荷完整保留，随后用沙箱静默卸载清理干净），全程零目录/零键残留。
- 产物 `Netmusic-0.2.0-win-x64-setup.exe` 实测大小 13.24 MB（13,881,088 字节，本次最终构建）；sha256 以每次打包输出的同名 `.sha256` 与 README 为准（NSIS 非字节确定性）。

### 10.5 未覆盖 / 边界项（如实披露）

1. 本地按用户既定要求**未运行 `editortest.exe`**（相关测试断言未删未放宽，已同步更新新增抽屉区块矩形/滚动断言，交由 CI 跑）。
2. **远端 GitHub Actions 尚未实跑 NSIS 打包与发布链路**（本地未 push；`.github/workflows/release.yml` 仅通过本地静态校验 197 项）。
3. **未点真实 UAC、未做生产 AllUsers 安装到 `C:\Program Files\Common Files\VST3`**（避免改动本机系统目录与真实提权提示；AllUsers 提权分支仅做代码与参数审查，CurrentUser 全链路已在沙箱实测）。
4. **未对真实旧 Inno 安装（如 `G:\FL26\Plugins\Netmusic` 对应的 `_is1`）做真实迁移卸载**（迁移逻辑用沙箱内构造的 Inno 形态旧卸载项与目录实测，真实环境保持零改动）。
5. **未在真实 `G:\FL26` 写入或回滚 FL 搜索路径**（FL 路径登记/回滚全部在沙箱 `/FLREGKEY` 下断言）。
6. **自动更新未对真实 GitHub Releases 做端到端发布-下载实测**（本地通过 TestMode 门控的回环 HTTP `nettest updatetest` 全链路验证；生产强制 HTTPS，回环 HTTP 覆盖仅在 `NETMUSIC_EDITOR_TEST=1` 且回环地址时生效）。
7. **未做 Authenticode 代码签名**：SmartScreen「未知发布者」提示仍在；HTTPS + 同源 `.sha256` 不能防御 GitHub 仓库/Release 发布源整体失陷（见 §6.6）。
8. GUI 沙箱测试默认走 CU（CurrentUser）模式；AU 卡点击切换高亮在隔离桌面做过交互检查，模式卡高亮状态经 `UpdateModeCards` 修正并复核。
