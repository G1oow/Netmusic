# Netmusic VST

一个 Windows x64 VST3 插件：粘贴网易云音乐**分享链接** → 解析出单曲并下载音频（保留原格式：无损 FLAC 或 MP3，不转 WAV）→ 展示曲目信息 → 从「拖拽区」把缓存音频拖进宿主（FL Studio）轨道；顶栏「节拍」页显示本机模型估计的 BPM 与调性，并把 BPM 复制到剪贴板供 FL Studio 速度显示粘贴。界面为纯原生 Direct2D/DirectWrite（不依赖 WebView2）。

领域术语见 [CONTEXT.md](CONTEXT.md)，架构与范围决策见 [docs/adr/](docs/adr/)，界面视觉/交互规范见 [docs/frontend-design.md](docs/frontend-design.md)，开发与代理约定见 [AGENTS.md](AGENTS.md)。

## 使用流程

1. **解析**：在「解析」页的输入框粘贴分享链接（或整段分享文案），点击「解析」（或按 Enter）。支持 `music.163.com/song?id=`、`/m/song?id=`、`#/song?id=` 变体、`y.music.163.com`、`163cn.tv` 短链与纯数字编号；歌单/专辑/电台链接会被拒绝。解析成功后自动在后台下载音频并开始节拍分析。
2. **拖入宿主 / 单击复制**：解析完成后「拖拽区」激活。按住拖拽区移动超过拖动阈值即发起 OLE 拖拽（`CF_HDROP`），可把缓存音频直接拖入 FL Studio 轨道/播放列表；单击则把同一个缓存音频文件复制到剪贴板（`CF_HDROP`），在 FL 轨道按 `Ctrl+V` 粘贴。两条路径都只允许运行时数据目录 `cache\` 下的文件（开发构建为仓库 `.runtime\cache\`，安装/分发版为 `%LOCALAPPDATA%\NetmusicVST\cache\`）。
3. **节拍页**：点击顶栏「节拍」页签查看当前曲目的 BPM（四舍五入整数，如 `93`、`120`）与调性（如 `C 大调`、`F# 小调`）。「复制 BPM」把整数 BPM 文本写入剪贴板，再到 FL Studio 速度显示处双击 → `Ctrl+V` → 回车；「重新分析」跳过旁挂缓存强制重算。VST3 没有写入宿主 tempo 的接口，插件不做任何宿主窗口自动化。
4. **登录态**：点顶栏「设置」打开抽屉 —— 可直接粘贴 Cookie（完整 Cookie、`MUSIC_U=...` 或裸 token），或点「扫码登录」用网易云音乐 App 扫码确认（803 成功后自动写入 `config.json` 并同步输入框与顶栏状态）。抽屉还提供音质档位（无损 FLAC（优先，需黑胶 VIP）/ 320k MP3 / 128k MP3）、顶栏缩放步进器（80%–150%，步进 10%）（界面字体固定为内嵌 MiSans Bold，不再提供字体选择）、显示当前运行时数据目录（下方提示行会标注是开发构建的仓库 `.runtime` 还是安装版默认数据目录，不可写时会警示）与「清理缓存」（只删 `cache/`，保留 `config.json`）。

## 环境要求

- Windows 10 及以上 x64；宿主实测为 FL Studio 25/26（VST3，2 in / 2 out 立体声直通）。
- 无需 WebView2 Runtime；FLAC/MP3 解码用系统自带的 Media Foundation（Windows N 版需安装 Media Feature Pack）。
- 开发/构建侧：仓库内自带工具链（`.toolchain/`，已 gitignore），不装任何系统组件、不需要管理员权限；只需要系统已有 `node` 与 Windows 自带的 `curl.exe` / `tar.exe` 供引导脚本使用。

## 引导工具链与构建（全部在仓库内）

```powershell
node scripts/bootstrap-toolchain.mjs --self-test   # 离线自检（不下载任何东西，222 条断言）
node scripts/bootstrap-toolchain.mjs               # 幂等安装/校验 .toolchain（LLVM、xwin、VST3 SDK、ONNX Runtime、模型与许可、Inno Setup 便携编译器）
node scripts/build.mjs                             # 增量构建
node scripts/build.mjs --force                     # 全量重编
node scripts/build.mjs --self-test                 # 构建脚本离线自检（版本排序、依赖判定、原子复制、许可清单与筛选、VERSION/COFF VERSIONINFO，共 87 条断言）
node scripts/build.mjs --commercial                # 通用许可过滤构建（按资产清单剔除不允许商业再分发的资产；当前无被排除项）
node scripts/package-release.mjs                   # 用 Inno Setup 编译 Release 安装器并自动跑 verifyPackage 真实安装/推理/卸载自验（默认 public；产物在 dist/release/）
node scripts/package-release.mjs --skip-build      # 直接用已有 dist/ 插件产物编译安装器（跳过 node scripts/build.mjs；工作流内用法）
node scripts/package-release.mjs --self-test       # 纯离线自测（75 条断言，不联网、不调 ISCC、不做真实安装）
node scripts/package-release.mjs --mode non-commercial-research   # 仅当清单含仅限非商业研究的资产时可用的模式（不适用于当前清单）
node scripts/check-release-tag.mjs v0.2.0          # 校验发版 tag 与版本一致（tag 必须等于 v<VERSION>）
node scripts/check-release-workflow.mjs            # 离线静态校验 .github/workflows/release.yml
node scripts/check-release-workflow.mjs --self-test  # 校验器自检（真实文件 + 变异坏例 + 解析器边界）

- 版本与产物：版本号唯一来源是仓库根纯文本 `VERSION`（当前 `0.2.0`，格式 `major.minor.patch`，改版本只改它并打同名 tag `v<版本>`）。每次构建由 `scripts/build.mjs` 生成 `build/generated/netmusic_version.h` 与 `build/generated/netmusic-version.obj`（`scripts/version-resource.mjs` 用纯 Node 生成的 COFF `.rsrc` 对象，插件二进制用默认 `VFT_DLL`；安装器自身的 VERSIONINFO 由 Inno 编译器的 `VersionInfo*` 指令写入，不再需要额外的 `VFT_APP` COFF 对象）。开发产物：`dist/Netmusic.vst3/Contents/x86_64-win/{Netmusic.vst3,onnxruntime.dll}`、`Contents/Resources/{beat_this_small0.onnx,drone-v2.onnx}`、`Contents/Resources/licenses/*`，`Netmusic.vst3` 内嵌 MiSans Bold 字体资源（RT_RCDATA id 101），测试宿主 `build/{probe,nettest,editortest}.exe`；Release 打包产物为 **`dist/release/Netmusic-0.2.0-win-x64-setup.exe`**（research 模式名追加 `-non-commercial-research`）与同名 `.sha256`（不再把 zip 作为发行产物，也没有 `build/setup-stub.exe` 之类的中间 stub）。`dist/`、`build/`、`.toolchain/`、`.runtime/` 均不入库。
- 增量构建用 `clang-cl /showIncludes` 记录每个目标依赖的全部头文件，并把编译参数哈希写进 `build/obj/*.obj.deps.json`：源文件、任一所含头（含 `tools/testwav/testwav.h` 与 VST3 SDK 头）或参数变化才重新编译；编译先写 `*.obj.tmp`，成功后原子改名，单个编译失败会终止其余编译子进程并清理全部临时目标，不留半截 `.obj`。
- 运行时 DLL/模型按「大小 + sha256」比较后再复制（内容相同则跳过），复制在编译链接之后；覆盖目标被宿主占用（例如 FL Studio 仍加载着旧插件）时会打印中文处理指引并以非零退出（不打印裸异常堆栈）。许可文件每次强制复制到 `Contents/Resources/licenses/`，缺任一源文件直接报错退出。
- 商业构建（`--commercial` 或环境变量 `NETMUSIC_COMMERCIAL_BUILD=1`）：按 `scripts/bundle-assets.mjs` 清单的 `redistribution` / `nonCommercialOnly` 标记过滤资产与许可文件，并删除 dist 与 `build/models/` 中残留的被排除/已淘汰资产（旧 S-KEY 模型与 `skey-weights-NOTICE.txt` 无论是否 `--commercial` 都会清除）。当前随包的两个模型（Beat This! small0、MusicalKeyCNN）与 ONNX Runtime 均允许商业再分发，因此 `--commercial` 目前不排除任何资产，保留为通用许可门禁。
- 发布打包（`scripts/package-release.mjs`，详见 ADR 0013）：先清空 `build/release-staging`（用完即删，`--stage-dir` 可改）→ `planPackage` 许可门禁（拒绝时不创建产物、staging 清空删除）→ 默认先跑 `node scripts/build.mjs`（`--skip-build` 跳过插件构建，直接用 `dist/` 已有产物）→ `planInstallLayout` 按 `scripts/bundle-assets.mjs` 清单映射安装布局：整个插件 bundle 自包含，插件与 `onnxruntime.dll` 进 `Netmusic.vst3/Contents/x86_64-win/`（`onnxruntime.dll` 紧贴插件二进制），**模型与许可都进 `Netmusic.vst3/Contents/Resources/`**（模型必须落在 `Contents/Resources/<文件名>`，不再有并列的 `<安装目录>/model/`），另渲染 `INSTALL.md` → `assembleStaging` 按白名单暂存并核对 size/sha256 → 读 `scripts/installer/netmusic.iss` 模板替换生成最终 `.iss` 与安装前说明 `info-before.txt`（UTF-8 BOM）放系统临时目录 → 调 repo-local `.toolchain/inno/ISCC.exe` 编译（LZMA2 solid、`WizardStyle=modern`、简体中文向导）出单文件 Inno 安装器 → 写 `<hash>  <setupName>` 同名 `.sha256` → **自动跑 `verifyPackage` 端到端自验**（核对 `.sha256` 与 PE 头；备份（若有）HKCU `Netmusic.VST3.G1oow_is1` 卸载注册键；`/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /CURRENTUSER /DIR=<中文+空格临时目录> /LOG=<日志>` 真实静默安装并断言退出码 0；断言 HKCU 卸载注册项存在且卸载命令指向该 `unins000.exe`；安装文件集合与 `layout.paths` 完全相等 + 逐文件 sha256、确认无顶层 `model\` 与 `.netmusic-install.json`、`Contents\Resources` 内模型哈希正确、文本无 Cookie 明文泄漏与 `INSTALL.md` 必需文案；`probe` 冒烟且前后安装树零改动；放 stray `AGENTS.md` 跑 `nettest paths` 断言 `mode=installed` 与默认 `%LOCALAPPDATA%\NetmusicVST`、`NETMUSIC_DATA_DIR` 覆盖；`modelpath` 精确断言模型解析到 `<InstallDir>\Netmusic.vst3\Contents\Resources\<name>` 且 `NETMUSIC_MODELS_DIR` 空目录独占覆盖 `found=false`；拷临时 `nettest-modeltest.exe` 到模块目录跑 `modelinstalltest --expect-model-dir <...\Contents\Resources> --analyze-dir <临时目录>` 断言真实 ONNX 推理（`bpmFromModel && keyFromModel` 且加载同目录 `onnxruntime.dll`），测完删除临时 exe 核对无残留；覆盖安装（预放用户文件后二次静默安装保持文件哈希与用户文件）；多个确定性偏移的篡改副本**每一个**都必须非零退出且零安装文件残留，任一篡改副本安装成功或进程启动失败立即判自验失败；放用户额外文件后 `<InstallDir>\unins000.exe /VERYSILENT ...` 卸载，断言安装文件全删、注册表卸载项清除、用户额外文件保留；`finally` 只清理指向本次 `verifyRoot` 的测试卸载注册键并恢复先前备份，恢复失败会保留 `.reg` 备份并不删 `verifyRoot` 后报错）→ `finally` 删除 staging 与临时 `.iss` 目录，失败删除本次产物。门禁不变：`public`（默认）遇任何非 `allowed` 资产**直接中文报错拒绝**（不静默剔除）；`--mode non-commercial-research` 要求清单至少含一个仅限非商业研究的资产，文件名带 `-non-commercial-research` 后缀，`INSTALL.md`/Release Notes/安装前 `InfoBeforeFile` 顶部加醒目非商业横幅并点名受限资产。`--release-notes` 只把渲染后的 Release Notes 输出到 stdout，不构建；`--self-test` 是纯离线自测（75 条断言，不联网、不调 ISCC、不做真实安装）。已移除 `--stub-exe`、`--skip-setup-build` 与自研 `--pack`/`--verify`。**Inno 安装器内嵌时间戳等、非字节确定性**，不宣称「两次打包字节一致」；每次打包输出同名 `.sha256` 供下载核对（`0.2.0` 一次实测产物约 14.97 MB，每次字节数略有差异）。注意传入 Inno 的路径参数（如 `--repo-root`/`--out-dir`/`--stage-dir` 解析出的路径）不能含 `{` 或 `}`，以防被 Inno 当作 `{...}` 常量展开（`escapeInnoString` 会中文报错拒绝）。
- 许可过滤由 `scripts/bundle-assets.mjs` 的 `selectLicensesForAssets` 统一决定（`build.mjs` 与 `package-release.mjs` 共用）：被活跃资产引用的许可必含、仅被排除资产引用的许可剔除、**没被任何资产引用的许可（如 VST3 SDK MIT）始终包含**、`nonCommercialOnly` 只在允许非商业时包含；`build.mjs` 还会校验活跃资产声明的每个许可都在有效集合内并清理 `licenses/` 里的多余文件。
- 发版自动化（`.github/workflows/release.yml`）：`push` tag `v*` 与手动 `workflow_dispatch`（可选 `mode`，tag 触发强制 `public`）触发；权限顶层只读、仅 release job 在 `refs/tags/v` 上获得 `contents: write`；所有 action 固定 40 位 commit SHA；只缓存工具链下载归档；构建 job 依次跑 `check-release-tag` → `bootstrap-toolchain` → `node scripts/build.mjs --test`（在 CI `windows-latest` 上含 `probe`、`nettest selftest`、`editortest`）→ `package-release.mjs --skip-build --mode ...`，再上传 `dist/release/*-setup.exe` 与 `*.sha256` artifact；release job 复核 tag、文件数与 SHA256、渲染 Release Notes 后用 `gh release create`（`--verify-tag`、`--notes-file`，不用 `--clobber`）发布安装器与 `.sha256`。手动非 tag 触发只产出 artifact，不建 Release。本地静态校验用 `node scripts/check-release-workflow.mjs`。**远端运行现状：`v0.1.0`（run `53187108176`，旧 zip 附件）与 `v0.2.0`（run `53194520172`，`setup.exe` + `.sha256`，当时是 ADR 0012 的自研安装器）流水线均已全绿跑通并公开发布 Release。** ADR 0013 的 Inno Setup 打包链路只在本地全链路实测通过，**尚未 `git push`、尚未在远端 GitHub Actions 实跑**；workflow 结构未随 ADR 0013 改动（bootstrap、打包参数、`*-setup.exe` 与 `.sha256` 检查完全兼容）。

## 用 setup.exe 安装与卸载（普通用户）

1. 从发布页下载安装器 `Netmusic-<版本>-win-x64-setup.exe` 与校验文件 `Netmusic-<版本>-win-x64-setup.exe.sha256`（`v0.2.0` 起改用 `setup.exe` 安装器，更早的 `v0.1.0` 历史附件仍是旧 `zip`；当前安装器由 Inno Setup 编译，见 ADR 0013）。
2. 校验下载包（PowerShell，两个哈希应完全一致，不区分大小写）：

   ```powershell
   Get-FileHash .\Netmusic-0.2.0-win-x64-setup.exe -Algorithm SHA256
   Get-Content .\Netmusic-0.2.0-win-x64-setup.exe.sha256   # 形如 <sha256>  <文件名>
   ```

3. **图形安装**：双击运行 `setup.exe`（未签名，SmartScreen 提示未知发布者时请核对上一步 SHA256 并确认来自官方发布页）。向导为简体中文：
   - 启动时先选安装模式：「为所有用户（管理员）」（默认）装到标准 VST3 目录下的 `Netmusic` 子目录 `C:\Program Files\Common Files\VST3\Netmusic`，会触发 UAC 提权；「仅当前用户（免管理员）」装到 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`（默认目录末级即 `Netmusic`，只适用于全新安装或此前未记住安装目录的情况——升级已装过的版本时 Inno Setup 会沿用上次的安装目录 `UsePreviousAppDir=yes`）；
   - 随后是欢迎页、安装前信息页、选择目标位置页（可保持默认、点「浏览…」或直接输入自定义目录——**该目录即直接包含 `Netmusic.vst3` 文件夹的 VST3 目录**）、安装进度与完成页；
   - 安装内容自包含：`<安装目录>\Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3` 与同目录 `onnxruntime.dll`，模型 `Contents\Resources\beat_this_small0.onnx`、`Contents\Resources\drone-v2.onnx`，许可在 `Contents\Resources\licenses\`；另有 `<安装目录>\INSTALL.md` 与 Inno 自带卸载程序 `<安装目录>\unins000.exe`（另有 `unins000.dat`/`unins000.msg`）。没有单独的模型目录选项，也没有并列的 `<安装目录>\model\`。
4. **命令行静默安装 / 卸载**（可选，便于脚本化；都是 Inno 标准参数，退出码 0 为成功）：

   ```powershell
   .\Netmusic-0.2.0-win-x64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS                    # 管理员默认目录 C:\Program Files\Common Files\VST3\Netmusic
   .\Netmusic-0.2.0-win-x64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER                  # 当前用户默认目录 %LOCALAPPDATA%\Programs\Common\VST3\Netmusic
   .\Netmusic-0.2.0-win-x64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /DIR="D:\VST3"   # 自定义目录
   # 静默卸载（也可在 Windows「设置 → 应用 → 安装的应用」/ 控制面板里卸载）
   "D:\VST3\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
   ```

   安装前请关闭正在加载本插件的 FL Studio（被占用的文件按 Inno 默认机制处理）；Inno 安装自带完整性/哈希校验，并可用标准参数 `/LOG=<文件>` 记录安装日志。`/DIR=<目录>` 指定的是**直接包含 `Netmusic.vst3` 文件夹的 VST3 目录**（例如 `/DIR="D:\VST3"` 装完是 `D:\VST3\Netmusic.vst3\...` 与 `D:\VST3\INSTALL.md`）。
5. **在 FL Studio 里找到插件**：装到默认管理员目录 `C:\Program Files\Common Files\VST3\Netmusic`（在 FL 默认扫描的标准 VST3 目录 `C:\Program Files\Common Files\VST3` 之下）时通常直接重新扫描即可；装到当前用户默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` 或自定义目录时，若重扫后未出现插件，按下一节把**直接包含 `Netmusic.vst3` 文件夹的那个目录**加为 FL 自定义 VST3 搜索路径（并把该条目 `plugclass` 改 `7`、`selected=1`）。模型与运行库都在 bundle `Contents\...` 内、随 bundle 一起移动，**不要只把内层 `Contents\x86_64-win\Netmusic.vst3` 单文件拷走**（会丢失同目录的 `onnxruntime.dll` 与模型）。高级用户如需外置模型目录可用 `NETMUSIC_MODELS_DIR` 显式覆盖（设置后独占只查该目录）。
6. **卸载**：在 Windows「设置 → 应用 → 安装的应用」/ 控制面板里找到 `Netmusic VST3 插件` 卸载，或直接运行 `<安装目录>\unins000.exe`（静默：加 `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART`）。卸载只删除安装写入的文件与由它创建且已清空的目录：你后来放进安装目录的其它文件与非空目录不会被删除；运行时数据目录 `%LOCALAPPDATA%\NetmusicVST`（含登录态与缓存）不由卸载程序删除，可自行决定是否清理。之前装过旧版自研安装器的用户（会留下并列的 `model\` 与 `.netmusic-install.json`），建议先用系统卸载或手动清理旧安装目录，避免新旧两份模型并存。
7. 运行时数据（`config.json`、`cache\`、`logs\`）固定在 `%LOCALAPPDATA%\NetmusicVST`，**不会写进安装目录**；即使安装目录的上级碰巧有 `AGENTS.md` 也不会改写位置。`config.json` 内是**明文** `MUSIC_U` / `__csrf`，请不要分享数据目录或把配置文件发给他人。设置抽屉的「运行时目录」会显示当前实际路径与模式提示。
8. 当前发布的安装器与插件二进制均**未做代码签名**，Windows SmartScreen 可能提示「未知发布者」（与用 Inno 还是自研安装器无关）；请以上述 SHA256 校验为准，并只从官方发布页下载。安装器内嵌时间戳等、**两次打包不是字节完全一致**，所以只以发布页附带的同名 `.sha256` 为准。
9. 许可：第三方组件与模型按各自许可分发，许可/来源原文位于 `<安装目录>\Netmusic.vst3\Contents\Resources\licenses\`；**本项目自身未声明开源许可证（仓库无 LICENSE 文件，默认保留所有权利 All rights reserved）**。

## 在 FL Studio 里加载

- **开发构建**：FL Plugin Manager 添加自定义 VST3 搜索路径 `<仓库路径>\dist`（一次性），然后重新扫描插件。
- **安装版**：装到默认管理员目录 `C:\Program Files\Common Files\VST3\Netmusic`（位于 FL 默认扫描的标准 VST3 目录内）时，通常直接重新扫描即可；装到当前用户默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` 或你在界面/`/DIR` 指定的自定义目录时，若未自动扫到，再把**那个安装目录**（直接包含 `Netmusic.vst3` 文件夹的目录）添加为 FL 自定义 VST3 搜索路径。

> **自定义路径关键步骤**（开发 `dist`、免管理员目录与自定义安装目录都需要）：FL 界面里添加的搜索路径默认被当作 VST2（注册表 `plugclass=0`，只扫 `.dll`），必须把该条目的 `plugclass` 改为 `7`（与 `C:\Program Files\Common Files\VST3\` 那条一致）并设 `selected=1`，否则扫不到 `Netmusic.vst3`：
>
> ```powershell
> # 注册表：HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\
> #   path = <仓库路径>\dist（或自定义安装目录）   plugclass = 7      selected = 1
> ```
>
> 扫描日志位于 FL 安装目录下的 `Support\Logs\PluginManager v<版本>.log`（本机为 `G:\FL25\setting\FL Studio\Support\Logs\PluginManager v1.8.1.5589.log`），插件记录写到 `...\Plugin database\Installed\Effects\VST3\Netmusic.fst`。重新扫描后新插件才会出现在插件列表里（先在 Plugin Manager 里点 Find more plugins）。

目录结构（开发构建 bundle 与安装版 bundle 内部布局一致，模型都在 `Contents\Resources\`）：

开发构建 bundle（`dist\Netmusic.vst3`）：

```text
dist\Netmusic.vst3\
  Contents\
    x86_64-win\Netmusic.vst3
    x86_64-win\onnxruntime.dll
    Resources\beat_this_small0.onnx
    Resources\drone-v2.onnx
    Resources\licenses\{*.txt, *.md}
```

Inno Setup 安装版（`<安装目录>` 即直接包含 `Netmusic.vst3` 文件夹的那个目录：管理员默认模式为 `C:\Program Files\Common Files\VST3\Netmusic`，当前用户免管理员模式为 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，`/DIR=` 指定的目录原样使用、不再追加 `Netmusic` 子目录；插件按 `FindModel` 的 `<module>\..\Resources` 自动找到模型）：

```text
<安装目录>\
  Netmusic.vst3\
    Contents\
      x86_64-win\Netmusic.vst3
      x86_64-win\onnxruntime.dll
      Resources\beat_this_small0.onnx
      Resources\drone-v2.onnx
      Resources\licenses\{*.txt, *.md}
  INSTALL.md
  unins000.exe            # Inno 自带卸载程序（另有 unins000.dat / unins000.msg）
```

## 测试

CI 统一测试命令（构建后依次跑三个宿主测试，全部通过才退出 0）：

```powershell
node scripts/build.mjs --test
```

本地验证按用户要求**不运行 `editortest`**（保留其测试与断言不删不放宽；CI `windows-latest` 的 `node scripts/build.mjs --test` 仍执行它），分步跑当前真实可用的命令：

```powershell
node scripts/bootstrap-toolchain.mjs --self-test   # 离线自检（222 条断言，0 网络请求）
node scripts/build.mjs                             # 构建 dist/ 与 build/{probe,nettest,editortest}.exe
build\probe.exe                                    # 冒烟宿主
build\nettest.exe selftest                         # 后端自检
node scripts/build.mjs --self-test                 # 构建脚本离线自检（87 条断言）
node scripts/package-release.mjs --self-test       # 打包脚本纯离线自测（75 条断言，不联网/不调 ISCC/不做真实安装）
node scripts/check-release-workflow.mjs            # 对真实 .github/workflows/release.yml 的静态校验
node scripts/check-release-workflow.mjs --self-test  # 校验器自检（真实文件 + 变异坏例 + 解析器边界）
node scripts/package-release.mjs                   # 真实打包（或加 --skip-build 复用 dist/）：跑真实安装器编译并自动执行
                                                   # verifyPackage 端到端安装/模型推理/卸载自验
# 需要单独跑界面回归时才手动执行 build\editortest.exe（本地按用户要求默认不跑）
```

- `build\nettest.exe <cmd>` 可用子命令：`parse`、`detail`、`url`、`fetch`、`paths [--module-dir <dir>]`、`config`、`clear-cache`、`cfgtest`、`analyzetest`、`onnxtest`、`rsa`、`aes`、`analyze <wav> [--force]`、`beatgen <out.wav> <bpm> <tonic> <major|minor> [seconds]`、`logmel`、`keycqt <wav> [dump.bin]`、`qr`、`qrkey`、`qrcheck`、`setcookie`、`modelpath [--module-dir <dir>] <fileName>`、`modelinstalltest --expect-model-dir <dir> [--analyze-dir <tmp>] <fileName...>`、`selftest`（以不带参数运行的 usage 为准）。`paths` 以 `key=value` 多行输出 `moduleDir` / `repoRoot` / `fallback` / `mode`（`override` / `repo` / `installed`）/ `localAppData` / `defaultDataDir` / `dataDir` / `cacheDir` / `configPath`；`modelpath` 输出 `found` 与 `path`；`modelinstalltest` 在 C++ 内断言 `FindModel` 精确指向 `<expect-model-dir>\<fileName>` 并验证同目录 `onnxruntime.dll` 加载，传 `--analyze-dir` 时真实运行 `Analysis::AnalyzeFile` 断言 BPM 与调性都来自模型而非 DSP。
- `editortest.exe` 与 `nettest` 的隔离测试会自动使用临时数据目录（`NETMUSIC_DATA_DIR`）与测试模式（`NETMUSIC_EDITOR_TEST=1`），不改动真实 `.runtime/config.json` 与 `.runtime/cache`。
- 发行与数据目录断言覆盖：`nettest selftest` 内含 `CmdDataDirTest`（仓库 `dist` 构建 → `.runtime`；stray `AGENTS.md` 的安装目录、无标记目录、仓库 `build/` 测试宿主 → `%LOCALAPPDATA%\NetmusicVST`；`NETMUSIC_DATA_DIR` 覆盖与恢复）；`probe` 校验工厂版本与 `VERSION` 一致并用 `GetFileVersionInfo` 校验 `FileVersion`/`ProductVersion`/`ProductName`/`CompanyName`/`OriginalFilename`；`package-release.mjs` 每次正常打包自动跑的 `verifyPackage` 对 `setup.exe` 实测（系统临时目录里的中文+空格自定义目录静默安装、卸载注册项、逐文件 sha256、模型落 bundle `Contents\Resources` 并真实模型推理、数据目录规则、覆盖安装、篡改拒绝与卸载保留用户额外文件）已覆盖上述断言。
- 发布链路自检：`node scripts/package-release.mjs --self-test`（纯离线 75 条断言：许可门禁、布局映射、模板与 Inno 脚本生成、CLI 参数解析等）、`node scripts/check-release-workflow.mjs --self-test`（工作流静态校验器自检，含 setup.exe 专项变异坏例）、`node scripts/build.mjs --self-test`（构建与 VERSION/COFF VERSIONINFO 自检，87 条断言）、`node scripts/bootstrap-toolchain.mjs --self-test`（工具链与 Inno Setup pin 自检，222 条断言）。端到端安装自验**不是** `--self-test` 的一部分，而是每次正常执行 `node scripts/package-release.mjs` 打包时自动运行。
- 常用环境变量：

| 变量 | 作用 |
|---|---|
| `NETMUSIC_DATA_DIR` | 覆盖运行时数据目录（隔离测试用；生产同样生效，慎设） |
| `NETMUSIC_EDITOR_TEST=1` | 测试模式：启用测试钩子消息与 API 基址覆盖；生产不设时所有测试钩子被忽略 |
| `NETMUSIC_API_BASE` | 仅当测试模式开启且为 `http://` 回环地址时生效；生产与任意非回环地址一律忽略 |
| `NETMUSIC_BRIDGE_LOG` | 编辑器诊断日志输出路径（默认 `<数据目录>\logs\plugin.log`，开发构建即 `.runtime\logs\plugin.log`，安装版为 `%LOCALAPPDATA%\NetmusicVST\logs\plugin.log`） |
| `NETMUSIC_SNAPSHOT` | 首帧 PNG 快照输出路径（供 UI 回归查看） |
| `NETMUSIC_MODELS_DIR` | 模型目录**独占**覆盖（非空时只查该目录，禁用其它回退；指向空目录可强制走 DSP 回退） |
| `NETMUSIC_ONNXRUNTIME_DLL` | `onnxruntime.dll` 路径覆盖 |
| `NETMUSIC_TOOLCHAIN_DIR` / `NETMUSIC_TOOLCHAIN_CACHE_DIR` | 引导脚本的工具链目录与下载缓存目录（默认缓存放 `$env:PI_SCRATCH_DIR\netmusic-toolchain-cache`） |

## 运行时数据与登录态安全

- 运行时数据目录按场景唯一确定（详见 ADR 0003 修订 / ADR 0011 / ADR 0013）：**开发构建**（模块位于 `<仓库>\dist\Netmusic.vst3\` 下且祖先目录含 `AGENTS.md`）用仓库根的 `.runtime/`（已 gitignore）；**安装/分发版**（Inno 安装器装到默认目录 `C:\Program Files\Common Files\VST3\Netmusic`、免管理员默认目录、任意自定义目录、手动复制到 `C:\Program Files\Common Files\VST3` 或 FL 自定义搜索路径，即使上级碰巧有 stray `AGENTS.md`）固定用 `%LOCALAPPDATA%\NetmusicVST`；环境变量 `NETMUSIC_DATA_DIR` 非空时优先覆盖。
- 数据目录内容：`config.json`（**明文**保存登录态 `MUSIC_U` / `__csrf`，以及音质、缩放字段；`font` 字段仅保留兼容）、`cache\<songId>\<歌手 - 标题> [<档位>].<ext>` 与同目录 `<音频文件名>.meta.txt`（`ext/quality/size/md5` 缓存元数据，缺失或不匹配即视为缓存未命中并重新下载）、分析旁挂缓存 `<音频文件名>.analysis.txt`（`version=7`、`source=model`、`models=<模型指纹>`，只在 BPM 与调性都来自模型时写入）、`logs\plugin.log`（编辑器诊断日志）。
- 插件 bundle / 安装目录**永不写入**运行时文件：`editortest` 结束前扫描 `dist/Netmusic.vst3` 断言无配置/缓存/日志残留，`package-release.mjs` 自验也断言安装目录在 `probe` 与模型验证过程中不被写入额外文件。设置抽屉的「运行时目录」只读框显示当前路径，下方提示行按 `override` / `installed` / `repo` 给出中文说明，不可写时改用警示色（日志 `event=data-dir mode=... writable=0|1 warn=0|1 pathHex=... noteHex=...`，不记录明文路径）。仓库改名、移动会改变开发构建的数据位置，安装版不受影响。
- 登录态在磁盘上以**明文**保存（本机任何进程/备份均可读）；日志不会记录 Cookie 值（`editortest` 对全日志做明文与 hex 双重扫描断言）。`config.json` 损坏时会被备份为 `config.json.corrupt-<timestamp>` 并在界面提示，不会静默丢登录态。
- 「清理缓存」只删除 `<数据目录>/cache`（含音频、`.meta.txt` 与 `.analysis.txt`，删除前做路径归一与边界校验），保留 `config.json`。

## 音质档位、VIP 与试听限制

- 三个档位：无损 FLAC（优先，需黑胶 VIP）、320k MP3、128k MP3；始终保留网易云原格式，不转 WAV，缓存文件名带档位标签（`lossless` / `320k` / `128k` / `<N>k` / `<ext>-<N>k`），不同档位互不串档。
- 没有登录态或登录态无黑胶 VIP 时会自动降级（例如请求无损但服务端下发 320k MP3），界面明确标注「降级音质」并给出说明，不静默失败。
- VIP 曲目拿不到播放地址（code `-110`）时提示粘贴包含黑胶 VIP 权益的 `MUSIC_U`；服务端返回 `freeTrialInfo`（仅试听片段）时直接拦截，不下载、不缓存，也不把试听片段当成完整曲目展示。
- 扫码登录走旧版明文 `/api/login/qrcode/*` 通道（固定客户端身份串与 UA）；网易云风控按网络环境/会话指纹动态判定，真机扫码可能在手机确认后返回 `8821`（或 `-462`）。此时界面显示中文风控说明并提供「改用粘贴 Cookie」按钮（必要时自动滚动到可视位置并可一键聚焦 Cookie 输入框），可点「刷新二维码」重试。

## 模型与第三方许可

随包分发的第三方运行时与模型（许可证文件位于 bundle 内 `Contents\Resources\licenses\`，由 `scripts/bundle-assets.mjs` 单一声明驱动，缺失即构建报错。下表「文件」列给出开发 bundle 相对路径；Inno Setup 安装版中这些文件仍在 `<InstallDir>\Netmusic.vst3\` 下的同一相对位置——模型收回 bundle 内的 `Contents\Resources`，不再有并列的 `<安装目录>\model\`）：

| 组件 | 文件 | 许可 |
|---|---|---|
| ONNX Runtime 1.22.0 | `Contents\x86_64-win\onnxruntime.dll` | MIT（附 `onnxruntime-LICENSE.txt` 与 `onnxruntime-ThirdPartyNotices.txt`） |
| Beat This! small0（BPM） | `Contents\Resources\beat_this_small0.onnx` | MIT（代码与权重，附 `beat-this-LICENSE.txt`） |
| VST3 SDK 3.8.1（头文件/桩） | 编入插件二进制 | MIT（附 `vst3sdk-LICENSE.txt`） |
| drone-v2（调性） | `Contents\Resources\drone-v2.onnx` | MIT（代码与权重，附 `drone-v2-LICENSE.txt`） |
| MiSans Bold（界面字体） | 内嵌于 `Netmusic.vst3`（PE RT_RCDATA id 101，不裸放 `.ttf`） | 小米字体许可（附官方原件 `MiSans-LICENSE.pdf` 与 `MiSans-NOTICE.txt`） |

- 两个随包模型与 ONNX Runtime 均允许公开与商业再分发（`scripts/bundle-assets.mjs` 中 `redistribution: 'allowed'`、`commercialUse: true`）；原 S-KEY 模型（权重仅限非商业研究）与旧 MusicalKeyCNN `keynet.onnx` 均已淘汰，不再随包分发（见 ADR 0015）。
- 模型与运行库缺失、损坏或输入异常（过短/过静/形状不符/输出非有限等）时，BPM 与调性各自回退到内置 DSP 估计（自相关 + 对数正态先验；4096 点 FFT 峰值 chroma + Krumhansl-Kessler 相关），DSP 回退结果不写入模型缓存（缓存为 `version=7`、`source=model`、`models=beat-this-small0+drone-v2`，指纹不符自动失效重算）。
- 工具链下载的组件以 `scripts/bootstrap-toolchain.mjs` 中固定的 URL/commit 与 sha256 为准（LLVM 23.1.7、xwin 0.10.0 / MSVC 14.44.17.14 / SDK 10.0.26100、VST3 SDK 3.8.1、ONNX Runtime 1.22.0、Beat This! small0 与 drone-v2 两个模型及其许可快照、MiSans 字体包与官方许可 PDF，以及仅构建期使用的 Inno Setup 6.7.4 安装器编译器与简体中文语言文件）。
- 许可过滤（`scripts/bundle-assets.mjs` 的 `selectLicensesForAssets`）会被构建与打包共用：被活跃资产引用的许可必含、仅被排除资产引用的许可剔除、未被任何资产引用的许可（如 VST3 SDK MIT）始终包含。**本项目自身代码未声明开源许可证**（仓库无 LICENSE 文件，默认保留所有权利 All rights reserved）；第三方组件与模型分别遵循上述许可。

## 目录结构

```
CONTEXT.md            术语表
AGENTS.md             开发/代理约定（工具链、构建、测试、环境变量、模型许可）
README.md             本文件
docs/adr/             架构与范围决策（0001–0013；0011 为单一版本源/VERSIONINFO/发行门禁，0012 为 setup.exe 历史方案（已被 0013 取代），0013 为 Inno Setup 安装器与 bundle 内模型）
docs/frontend-design.md  原生前端设计规范
scripts/              bootstrap-toolchain.mjs（工具链引导，含 Inno Setup 便携编译器）、build.mjs + build-lib.mjs（增量构建/资产复制）、
                      bundle-assets.mjs（随包运行时/模型/许可单一声明 + 许可筛选）、version.mjs、version-resource.mjs（COFF VERSIONINFO）、
                      package-release.mjs（Inno Setup 打包并自动跑 verifyPackage 真实安装自验）、check-release-tag.mjs、check-release-workflow.mjs、
                      installer/netmusic.iss（Inno Setup 安装器模板）、
                      release-install-template.md / release-notes-template.md（INSTALL.md 与 Release Notes 模板）
.github/workflows/release.yml  GitHub Release 工作流（本地用 check-release-workflow.mjs 静态校验；v0.1.0 与 v0.2.0（旧自研安装器版）远端已跑通发布，Inno 打包链路尚未远端实跑）
src/plugin/           插件 C++ 源码（netmusic、projectstate、ui/*、net/*）
tools/{probe,nettest,editortest,testwav}/  冒烟与测试宿主、合成测试音频
.toolchain/ .runtime/ dist/ build/  [gitignored] 工具链（含 inno/）、运行时数据（.runtime 仅开发构建；安装版用 %LOCALAPPDATA%\NetmusicVST）、产物与中间文件
VERSION               单一版本源（纯文本，当前 0.2.0；发版 tag v<VERSION>）
1.js                  网易云接口参考实现（只读）
```
