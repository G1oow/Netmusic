# Netmusic VST

一个 Windows x64 VST3 插件：粘贴网易云音乐**分享链接** → 解析出单曲并下载音频（保留原格式：无损 FLAC 或 MP3，不转 WAV）→ 展示曲目信息 → 从「拖拽区」把缓存音频拖进宿主（FL Studio）轨道；顶栏「节拍」页显示本机模型估计的 BPM 与调性，并把 BPM 复制到剪贴板供 FL Studio 速度显示粘贴。界面为纯原生 Direct2D/DirectWrite（不依赖 WebView2）。

领域术语见 [CONTEXT.md](CONTEXT.md)，架构与范围决策见 [docs/adr/](docs/adr/)，界面视觉/交互规范见 [docs/frontend-design.md](docs/frontend-design.md)，开发与代理约定见 [AGENTS.md](AGENTS.md)。

## 使用流程

1. **解析**：在「解析」页的输入框粘贴分享链接（或整段分享文案），点击「解析」（或按 Enter）。支持 `music.163.com/song?id=`、`/m/song?id=`、`#/song?id=` 变体、`y.music.163.com`、`163cn.tv` 短链与纯数字编号；歌单/专辑/电台链接会被拒绝。解析成功后自动在后台下载音频并开始节拍分析。
2. **拖入宿主 / 单击复制**：解析完成后「拖拽区」激活。按住拖拽区移动超过拖动阈值即发起 OLE 拖拽（`CF_HDROP`），可把缓存音频直接拖入 FL Studio 轨道/播放列表；单击则把同一个缓存音频文件复制到剪贴板（`CF_HDROP`），在 FL 轨道按 `Ctrl+V` 粘贴。两条路径都只允许运行时数据目录 `cache\` 下的文件（开发构建为仓库 `.runtime\cache\`，安装/分发版为 `%LOCALAPPDATA%\NetmusicVST\cache\`）。
3. **节拍页**：点击顶栏「节拍」页签查看当前曲目的 BPM（四舍五入整数，如 `93`、`120`）与调性（如 `C 大调`、`F# 小调`）。「复制 BPM」把整数 BPM 文本写入剪贴板，再到 FL Studio 速度显示处双击 → `Ctrl+V` → 回车；「重新分析」跳过旁挂缓存强制重算。VST3 没有写入宿主 tempo 的接口，插件不做任何宿主窗口自动化。
4. **登录态与设置**：点顶栏「设置」打开抽屉 —— 可直接粘贴 Cookie（完整 Cookie、`MUSIC_U=...` 或裸 token），或点「扫码登录」用网易云音乐 App 扫码确认（803 成功后自动写入 `config.json` 并同步输入框与顶栏状态）。抽屉还提供音质档位（无损 FLAC（优先，需黑胶 VIP）/ 320k MP3 / 128k MP3）、顶栏缩放步进器（80%–150%，步进 10%）（界面字体固定为内嵌 MiSans Bold，不再提供字体选择）、显示当前运行时数据目录（下方提示行会标注是开发构建的仓库 `.runtime` 还是安装版默认数据目录，不可写时会警示）、「04  版本与更新」（检查 GitHub Releases 最新正式版，发现新版自动下载并用 SHA-256 校验，点「安装更新」拉起安装器等待你保存工程并退出 FL Studio 后自动覆盖安装，不强杀 FL）与「保存设置 / 清理缓存」（只删 `cache/`，保留 `config.json` 与 `updates/`）。

## 环境要求

- Windows 10 及以上 x64；宿主实测为 FL Studio 25/26（VST3，2 in / 2 out 立体声直通）。
- 无需 WebView2 Runtime；FLAC/MP3 解码用系统自带的 Media Foundation（Windows N 版需安装 Media Feature Pack）。
- 开发/构建侧：仓库内自带工具链（`.toolchain/`，已 gitignore），不装任何系统组件、不需要管理员权限；只需要系统已有 `node` 与 Windows 自带的 `curl.exe` / `tar.exe` 供引导脚本使用。

## 引导工具链与构建（全部在仓库内）

```powershell
node scripts/bootstrap-toolchain.mjs --self-test   # 离线自检（不下载任何东西，226 条断言）
node scripts/bootstrap-toolchain.mjs               # 幂等安装/校验 .toolchain（LLVM、xwin、VST3 SDK、ONNX Runtime、模型与许可、MiSans 字体与官方许可 PDF、NSIS 3.13 便携编译器）
node scripts/build.mjs                             # 增量构建
node scripts/build.mjs --force                     # 全量重编
node scripts/build.mjs --self-test                 # 构建脚本离线自检（版本排序、依赖判定、原子复制、许可清单与筛选、VERSION/COFF VERSIONINFO，共 83 条断言）
node scripts/build.mjs --commercial                # 通用许可过滤构建（按资产清单剔除不允许商业再分发的资产；当前无被排除项）
node scripts/package-release.mjs                   # 用 NSIS 3.13 编译 Release 安装器并自动跑沙箱 verifyPackage 安装/推理/卸载自验（默认 public；产物在 dist/release/）
node scripts/package-release.mjs --skip-build      # 直接用已有 dist/ 插件产物编译安装器（跳过 node scripts/build.mjs；工作流内用法）
node scripts/package-release.mjs --self-test       # 纯离线自测（144 条断言，不联网、不调 makensis、不做真实安装）
node scripts/package-release.mjs --mode non-commercial-research   # 仅当清单含仅限非商业研究的资产时可用的模式（不适用于当前清单）
node scripts/check-release-tag.mjs v0.3.0          # 校验发版 tag 与版本一致（tag 必须等于 v<VERSION>）
node scripts/check-release-workflow.mjs            # 离线静态校验 .github/workflows/release.yml
node scripts/check-release-workflow.mjs --self-test  # 校验器自检（真实文件 + 变异坏例 + 解析器边界）

- 版本与产物：版本号唯一来源是仓库根纯文本 `VERSION`（当前 `0.3.0`，格式 `major.minor.patch`，改版本只改它并打同名 tag `v<版本>`）。每次构建由 `scripts/build.mjs` 生成 `build/generated/netmusic_version.h` 与 `build/generated/netmusic-version.obj`（`scripts/version-resource.mjs` 用纯 Node 生成的 COFF `.rsrc` 对象，插件二进制用默认 `VFT_DLL`；安装器自身的 VERSIONINFO 由 NSIS `VI*` 指令写入）。开发产物：`dist/Netmusic.vst3/Contents/x86_64-win/{Netmusic.vst3,onnxruntime.dll}`、`Contents/Resources/{beat_this_small0.onnx,drone-v2.onnx}`、`Contents/Resources/licenses/*`，`Netmusic.vst3` 内嵌 MiSans Bold 字体资源（RT_RCDATA id 101），测试宿主 `build/{probe,nettest,editortest}.exe`；Release 打包产物为 **`dist/release/Netmusic-0.3.0-win-x64-setup.exe`**（research 模式名追加 `-non-commercial-research`）与同名 `.sha256`（不再把 zip 作为发行产物，也没有 `build/setup-stub.exe`）。`dist/`、`build/`、`.toolchain/`、`.runtime/` 均不入库。
- 增量构建用 `clang-cl /showIncludes` 记录每个目标依赖的全部头文件，并把编译参数哈希写进 `build/obj/*.obj.deps.json`：源文件、任一所含头（含 `tools/testwav/testwav.h` 与 VST3 SDK 头）或参数变化才重新编译；编译先写 `*.obj.tmp`，成功后原子改名，单个编译失败会终止其余编译子进程并清理全部临时目标，不留半截 `.obj`。
- 运行时 DLL/模型按「大小 + sha256」比较后再复制（内容相同则跳过），复制在编译链接之后；覆盖目标被宿主占用（例如 FL Studio 仍加载着旧插件）时会打印中文处理指引并以非零退出（不打印裸异常堆栈）。许可文件每次强制复制到 `Contents/Resources/licenses/`，缺任一源文件直接报错退出。
- 商业构建（`--commercial` 或环境变量 `NETMUSIC_COMMERCIAL_BUILD=1`）：按 `scripts/bundle-assets.mjs` 清单的 `redistribution` / `nonCommercialOnly` 标记过滤资产与许可文件，并删除 dist 与 `build/models/` 中残留的被排除/已淘汰资产（旧 S-KEY 模型与 `skey-weights-NOTICE.txt` 无论是否 `--commercial` 都会清除）。当前随包的两个模型（Beat This! small0、MusicalKeyCNN）与 ONNX Runtime 均允许商业再分发，因此 `--commercial` 目前不排除任何资产，保留为通用许可门禁。
- 发布打包（`scripts/package-release.mjs`，详见 ADR 0014）：先清空 `build/release-staging`（用完即删，`--stage-dir` 可改）→ `planPackage` 许可门禁（拒绝时不创建产物、staging 清空删除）→ 默认先跑 `node scripts/build.mjs`（`--skip-build` 跳过插件构建，直接用 `dist/` 已有产物）→ `planInstallLayout` 映射 bundle 自包含布局：插件与 `onnxruntime.dll` 进 `Netmusic.vst3/Contents/x86_64-win/`，**模型与许可进 `Netmusic.vst3/Contents/Resources/`**（不再有并列 `<安装目录>/model/`），另渲染 `INSTALL.md` → `assembleStaging` 按白名单暂存并核对 size/sha256 → 读 `scripts/installer/netmusic.nsi` 模板替换精确 15 个占位符（转义规则 `$`→`$$`、`"`→`$\"`、多行安装前说明换行→`$\r$\n` 单次映射防二次转义；逐文件 `SetOutPath`+`File` 白名单写入，不用 `File /r`）写成 UTF-8 BOM 临时 `.nsi`（放系统临时目录，用完即删）→ 调 repo-local `.toolchain/nsis/makensis.exe`（`/V2`，LZMA solid、`CRCCheck on`、纯 `nsDialogs` 方案 A 暗色四步向导「01 安装方式 / 02 目录与扫描 / 03 正在写入 / 04 安装完成」）编译出单文件 NSIS 安装器 → 写 `<hash>  <setupName>` 同名 `.sha256` → **自动跑沙箱化 `verifyPackage` 端到端自验**：所有安装/卸载都带唯一沙箱参数 `/UNINSTALLSUBKEY`、`/PREVSUBKEY`、`/FLREGKEY`（HKCU 下专用测试键，带原生 `/S` 抑制 CRC 错误框）与系统临时目录里的中文+空格 `/DIR`，核对 `.sha256` 与 PE 头、沙箱卸载项 `UninstallString`/`QuietUninstallString`/`InstallLocation`/`InstallMode`、文件集合精确等于 `layout.paths + Uninstall.exe` 且逐文件 sha256/size 一致、无并列 `model\` 或旧 `unins000.*` 残留、`INSTALL.md` 必需文案与 Cookie 明文扫描、`probe` 冒烟前后安装树零改动、`nettest paths` 数据目录规则、`modelpath` 精确解析与 `NETMUSIC_MODELS_DIR` 独占、`modelinstalltest` 真实 ONNX 推理、同键覆盖安装保留用户文件并清理废弃历史文件、FL 沙箱 `List` 种子复用空闲槽且 `custom=0` 不动且卸载精确回滚、`/NOFLPATH=1` 对照、目录 A→B 沙箱迁移清理旧载荷与旧卸载项、按注册表 `QuietUninstallString` 卸载、多个数据区比例偏移的篡改副本**每一个**非零退出且零文件与键残留（卸载自拷贝用有界轮询等待）。`finally` 只删本次沙箱键，并对真实旧 Inno 卸载键（HKCU/HKLM `_is1`）、真实 NSIS 卸载键、真实 FL 搜索路径注册表、`G:\FL26\Plugins\Netmusic` 目录、真实用户/公共开始菜单的 Netmusic 相关条目与真实 `%LOCALAPPDATA%\NetmusicVST` 文件元数据（共 8 项，只读，绝不读取 `config.json` 内容）做前后快照比对，证明零侵入；清理失败或快照不一致会保留 `verifyRoot` 并中文报错。`finally` 删除 staging 与临时 `.nsi` 目录，失败删除本次产物。门禁不变：`public`（默认）遇任何非 `allowed` 资产直接中文报错拒绝；`--mode non-commercial-research` 要求清单至少含一个仅限非商业研究的资产（当前清单全 `allowed`，research 模式会明确拒绝），可用时文件名带 `-non-commercial-research` 后缀，`INSTALL.md`/Release Notes/安装前 `INFO_BEFORE_TEXT` 顶部带非商业横幅并点名受限资产。`--release-notes` 只输出 Release Notes 到 stdout 不构建。已移除 `--stub-exe`、`--skip-setup-build` 与 `--pack`/`--verify`。**NSIS 安装器内嵌时间戳等、非字节确定性**，只以每次输出并发布的同名 `.sha256` 为准（`0.2.0` 一次实测产物约 13.24 MB，每次字节数略有差异）。模板中的路径/文案插值会检查并拒绝会被 NSIS 当作常量展开的 `{`/`}`（`escapeNsisString` 中文报错）。
- 许可过滤由 `scripts/bundle-assets.mjs` 的 `selectLicensesForAssets` 统一决定（`build.mjs` 与 `package-release.mjs` 共用）：被活跃资产引用的许可必含、仅被排除资产引用的许可剔除、**没被任何资产引用的许可（如 VST3 SDK MIT）始终包含**、`nonCommercialOnly` 只在允许非商业时包含；`build.mjs` 还会校验活跃资产声明的每个许可都在有效集合内并清理 `licenses/` 里的多余文件。
- 发版自动化（`.github/workflows/release.yml`）：`push` tag `v*` 与手动 `workflow_dispatch`（可选 `mode`，tag 触发强制 `public`）触发；权限顶层只读、仅 release job 在 `refs/tags/v` 上获得 `contents: write`；所有 action 固定 40 位 commit SHA；只缓存工具链下载归档（`NETMUSIC_TOOLCHAIN_CACHE_DIR=.toolchain-dl-cache`，缓存 key 哈希包含 `scripts/bootstrap-toolchain.mjs`，因此 NSIS 切换会自动换缓存键，workflow 结构无需改动）；构建 job 依次跑 `check-release-tag` → `bootstrap-toolchain` → `node scripts/build.mjs --test`（在 CI `windows-latest` 上含 `probe`、`nettest selftest`、`editortest`）→ `package-release.mjs --skip-build --mode ...`，再上传 `dist/release/*-setup.exe` 与 `*.sha256` artifact；release job 复核 tag、文件数与 SHA256、渲染 Release Notes 后用 `gh release create`（`--verify-tag`、`--notes-file`，不用 `--clobber`）发布安装器与 `.sha256`。手动非 tag 触发只产出 artifact，不建 Release。本地静态校验用 `node scripts/check-release-workflow.mjs`（197 项检查，自测 261 断言）。**远端运行现状：`v0.1.0`（旧 zip）与 `v0.2.0`（`setup.exe` + `.sha256`，当时是 ADR 0012 的自研安装器）流水线曾在 GitHub Actions 跑通并发布 Release；ADR 0014 的 NSIS 打包链路在本地全链路实测，远端 GitHub Actions 需推送代码后实跑确认（含 CI 上的 `editortest`）。**

## 用 setup.exe 安装与卸载（普通用户）

1. 从发布页下载安装器 `Netmusic-<版本>-win-x64-setup.exe` 与校验文件 `Netmusic-<版本>-win-x64-setup.exe.sha256`（`v0.2.0` 起改用 `setup.exe` 安装器，更早的 `v0.1.0` 历史附件是旧 `zip`；当前安装器由 NSIS 3.13 编译，方案 A 暗色品牌界面见 ADR 0014）。
2. 校验下载包（PowerShell，两个哈希应完全一致，不区分大小写）：

   ```powershell
   Get-FileHash .\Netmusic-0.3.0-win-x64-setup.exe -Algorithm SHA256
   Get-Content .\Netmusic-0.3.0-win-x64-setup.exe.sha256   # 形如 <sha256>  <文件名>
   ```

3. **图形安装**：双击运行 `setup.exe`（未签名，SmartScreen 提示未知发布者时请核对上一步 SHA256 并确认来自官方发布页）。安装器界面 1:1 对齐 Preview A 原稿：深炭黑胶 + 信号朱红暗色四步分步面板，**无边框固定窗口（客户区 820×499 DIP）+ 自绘顶栏**（顶栏拖动移动窗口，右上 `×` 关闭；01/02 页取消退出码 1223，安装写文件页忽略关闭），左侧导轨展示黑胶标识与当前步骤（导轨不跳页），简体中文：
   - **01 安装方式**：上下两条可选模式条——上条「为所有用户安装」（默认目录 `C:\Program Files\Common Files\VST3\Netmusic`，需管理员权限）、下条「仅当前用户安装（推荐）」（默认目录 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，免 UAC；新安装默认选此项，有上次安装记忆时沿用上次模式）。点击模式条任意位置均可切换，右上同步显示 `MODE` 标签。**公开版不显示安装前说明框**，仅非商业研究包（`non-commercial-research`）在底部显示带非商业横幅的「安装前说明」只读滚动框；页脚主按钮「下一步」（取消用顶栏 `×`）。
   - **02 目录与扫描**：标题「安装位置与宿主扫描」、模式摘要行（可点右侧「更改」返回 01）、安装目录输入框与「浏览…」（**该目录即直接包含 `Netmusic.vst3` 文件夹的目录**），下方 FL Studio 检测状态行显示是否检测到 FL 及其路径，并提供两个默认勾选的选项：「自动登记 FL VST3 搜索路径（推荐）」（写入 `plugclass=7`，卸载自动还原槽位）与「自动覆盖升级旧版本」（自动识别旧 Inno `_is1` 或前版 NSIS 安装并先清理再装新版；取消勾选时若同目录检测到旧版会提示先卸载）；页脚提供「上一步」与主按钮「立即安装」。
   - **03 正在写入 → 04 安装完成**：03 页显示大号百分比、进度条与 4 行阶段状态，期间不响应关闭；04 页展示安装目录、FL 搜索路径、旧版处理三行摘要与「完成后启动 FL Studio」勾选框（检测到 FL 时默认勾选；未检测到则禁用），页脚仅主按钮「完成」（点「完成」才按勾选启动 FL；点顶栏 `×` 直接以退出码 0 关闭、不启动 FL；失败页标题为「安装未完成」，点顶栏 `×` 以退出码 5 关闭且不启动 FL）。卸载器三页（确认卸载 / 正在移除 / 卸载完成）沿用同一视觉语言：**01 确认卸载** 显示安装目录与「数据保留」说明，提供默认不勾选的「同时删除个人设置、登录状态与本地缓存（默认保留）」勾选行（点方框或文字均可切换，下方小字说明将删除 `config.json`/`cache`/`logs`/`updates`）与「重新检测」次级按钮；检测到 FL Studio 正在运行或插件 DLL 被占用时，页面内联显示中文占用提示（不弹任何对话框、**绝不强杀 FL**）并阻止进入卸载；页脚「取消」退出码 1223 且不删除任何文件。**03 卸载完成** 按结果显示：默认「已保留的数据」卡（`%LOCALAPPDATA%\NetmusicVST` 与用户自加文件）、勾选清理后的「已清理的个人数据」卡、或失败时红色 `ERROR`「卸载未完成」卡（如文件仍被占用）；点「完成」或顶栏 `×` 均以真实退出码退出（成功 0、失败非零）。
   - 安装内容自包含：`<安装目录>\Netmusic.vst3\Contents\x86_64-win\{Netmusic.vst3,onnxruntime.dll}`、模型 `Contents\Resources\beat_this_small0.onnx` 与 `drone-v2.onnx`、许可 `Contents\Resources\licenses\*`、`INSTALL.md` 与卸载器 `<安装目录>\Uninstall.exe`（**不再有并列 `<安装目录>\model\`**）。卸载项登记在 `Uninstall\Netmusic.VST3.G1oow`（当前用户安装写 HKCU、为所有用户安装写 HKLM，卸载项显示名为 `Netmusic VST3 插件`），Windows「设置 → 应用 → 安装的应用」与控制面板「应用和功能」可见可卸载（`UninstallString` 为 `"<安装目录>\Uninstall.exe" /CURRENTUSER` 或 `/ALLUSERS`，`QuietUninstallString` 同值加 `/S`，生产卸载串不含任何测试参数；为所有用户安装的卸载器未提权时会自行请求 UAC）。安装器同时在开始菜单程序目录创建 `Netmusic\卸载 Netmusic VST3.lnk`（当前用户安装写用户开始菜单、为所有用户安装写公共开始菜单，目标 `<安装目录>\Uninstall.exe` 并带对应的 `/CURRENTUSER` 或 `/ALLUSERS`，`/NOSHORTCUTS=1` 可关闭），卸载时只删除本安装记录的那个快捷方式并仅在其 `Netmusic` 子目录已空时非递归移除该子目录。
4. **命令行静默安装 / 卸载**（退出码 0 成功、非零失败；静默下不弹窗口）：

   ```powershell
   # 同时兼容 Inno 风格参数与 NSIS 原生 /S（建议脚本调用同时带 /S 以确保任何早期完整性检查也不弹框）
   .\Netmusic-0.3.0-win-x64-setup.exe /S /CURRENTUSER /VERYSILENT /SUPPRESSMSGBOXES /NORESTART                     # 当前用户默认目录（免 UAC）
   .\Netmusic-0.3.0-win-x64-setup.exe /S /ALLUSERS /VERYSILENT /SUPPRESSMSGBOXES /NORESTART                       # 为所有用户默认目录（未提权会请求 UAC）
   .\Netmusic-0.3.0-win-x64-setup.exe /S /CURRENTUSER /VERYSILENT /DIR="D:\VST3 自定义"                            # 自定义目录
   # 也支持 NSIS 原生 /D=（不能加引号且必须是最后一个参数）：.\setup.exe /S /CURRENTUSER /D=D:\VST3
   # /NOFLPATH=1 关闭 FL 搜索路径自动登记；/LOG="C:\install.log" 写 UTF-16LE 安装日志；/WAIT_PID=<pid> 等宿主退出后再装
   # 静默卸载（三种入口任选：Windows「设置 → 应用 → 安装的应用」/ 控制面板「应用和功能」的 Netmusic VST3 插件、
   # 开始菜单「卸载 Netmusic VST3」快捷方式、或直接运行 <安装目录>\Uninstall.exe；/S 区分大小写）：
   & "D:\VST3\Uninstall.exe" /S /CURRENTUSER          # 当前用户安装（免 UAC 目录可直接执行）
   & "D:\VST3\Uninstall.exe" /S /ALLUSERS             # 为所有用户安装（管理员终端执行，或由卸载器自行请求 UAC）
   # 也兼容 /VERYSILENT /SUPPRESSMSGBOXES /NORESTART；退出码 0 成功、5 有文件未能移除、1223 取消/UAC 取消、87 参数非法
   ```

   `/DIR=<目录>` 原样作为 `$INSTDIR`（**直接包含 `Netmusic.vst3` 文件夹**，不追加子目录；优先级为显式 `/DIR`/`/D` > 上次安装 `InstallLocation` > 当前模式默认目录）。安装器与卸载器都**绝不强杀 FL 进程**：若文件被 FL 占用请退出 FL 后重试（卸载器会自拷贝到临时目录运行，脚本调用时外层进程可能先于实际卸载返回，请在有界时间内轮询确认载荷与卸载键消失，不要固定 sleep 一秒就断言完成；为所有用户安装的静默卸载在未提权时由卸载器自提权并用退出码文件回传真实退出码，UAC 取消返回 1223）。NSIS 启动时自带 CRC 完整性自检（`CRCCheck on`），并可用同名 `.sha256` 与 `/LOG=` 核对。
5. **在 FL Studio 里找到插件**：安装器默认勾选「自动登记 FL VST3 搜索路径」，会把 `<安装目录>\` 以 `plugclass=7`、`selected=1` 登记到 `HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List`（优先复用 `custom=1, path=""` 空闲槽，绝不修改 `custom=0` 内建路径、不删数字子键）。因此装完通常**只需在 FL Plugin Manager 点「Find more plugins」重新扫描**即可找到 `Netmusic`（若安装时 FL 正在运行，请先重启 FL 再重扫；若未勾选自动登记或用 `/NOFLPATH=1` 关闭导致没扫到，再按下一节手动添加）。模型与运行库都在 bundle `Contents\...` 内，**不要只把内层 `Contents\x86_64-win\Netmusic.vst3` 单文件拷走**。高级用户可用 `NETMUSIC_MODELS_DIR` 显式独占指定外置模型目录。
6. **卸载与覆盖升级**：完整的一站式说明同时写在安装后的 `INSTALL.md` 与 Release Notes 中，三种入口任选其一——（1）Windows「设置 → 应用 → 安装的应用」（或控制面板「程序和功能」/「应用和功能」）找到 **`Netmusic VST3 插件`** → 卸载（为所有用户安装会自动请求管理员权限，UAC 取消退出码 1223）；（2）开始菜单「卸载 Netmusic VST3」快捷方式，或直接双击 `<安装目录>\Uninstall.exe`（暗色三页：确认卸载 → 正在移除 → 卸载完成）；（3）命令行：当前用户 `& "<安装目录>\Uninstall.exe" /S /CURRENTUSER`，为所有用户 `& "<安装目录>\Uninstall.exe" /S /ALLUSERS`（退出码 0 成功、5 有文件未能移除、1223 取消或 UAC 取消、87 参数非法；NSIS 卸载器自拷贝，脚本请轮询确认清理完成）。若 FL Studio 正在运行或 `Netmusic.vst3` 被占用，第 1 页会给出中文提示并阻止卸载（**绝不强杀 FL**，请先保存工程并关闭 FL 后点「重新检测」或「确认卸载」）。第 1 页的「同时删除个人设置、登录状态与本地缓存」**默认不勾选**：默认卸载只逐文件删除安装写入的载荷、对已知目录做非递归清理（**保留你后来放进安装目录的自有文件与非空目录**）、删除本安装创建的卸载项与开始菜单快捷方式、并按原样回滚未被改动的 FL 搜索路径槽位；**不会删除**运行时数据目录 `%LOCALAPPDATA%\NetmusicVST`（`config.json` 含明文 `MUSIC_U` Cookie、`cache`、`logs` 与 `updates\` 更新下载缓存）。勾选后只删该目录下的 `config.json`、`config.json.corrupt-*`、`cache`、`logs` 与 `updates`（根目录只做非递归 `RMDir`，你放在其中的其它文件保留），卸载完成页会如实说明已清理范围。如想手动彻底清理数据目录（会丢失登录态与本地缓存，请确认不再需要后再执行）：`Remove-Item "$env:LOCALAPPDATA\NetmusicVST" -Recurse -Force`。**覆盖升级**：直接双击新版 `setup.exe` 会自动识别旧版（旧 Inno `_is1` 或前版 NSIS `Netmusic.VST3.G1oow`），沿用上次的安装目录与权限模式，先卸载清理旧版（含旧开始菜单快捷方式）再安装新版，无需先手动卸载。
7. 运行时数据（`config.json`、`cache\`、`logs\`、`updates\`）固定在 `%LOCALAPPDATA%\NetmusicVST`，**不会写进安装目录**；即使安装目录的上级碰巧有 `AGENTS.md` 也不会改写位置。`config.json` 内是**明文** `MUSIC_U` / `__csrf`，请不要分享数据目录或把配置文件发给他人。设置抽屉的「04  运行时目录」会显示当前实际路径与模式提示。
8. **插件内自动更新（设置抽屉「04  版本与更新」）**：点「检查更新」查询 `https://github.com/G1oow/Netmusic` 的 GitHub Releases 最新正式版（面向公开 `public` 安装包；非商业研究受限包不作为插件内更新目标，请手动下载核对）；发现新版本后自动下载安装包到 `<数据目录>\updates\`（同名 `.sha256` 在内存中读取校验、不落盘；下载中可点「取消下载」），用 Windows CNG SHA-256 严格校验文件名与哈希一致（下载写 `.part`、全部通过才原子替换正式文件，失败保留此前已验证的安装包）。校验通过后点「安装更新」，插件会在启动前再次重算磁盘文件 SHA-256，然后拉起外部安装器（传 `/CURRENTUSER` 或 `/ALLUSERS`、已安装时带 `/DIR="<安装目录>"` 和 `/WAIT_PID=<FL 进程 PID>`，**不加静默参数**）：安装器显示等待窗口，等你在 FL Studio 保存工程并退出 FL 后自动完成覆盖安装（30 分钟超时或取消则非零退出，**绝不强制结束 FL**）。生产更新只走 HTTPS 并禁止 `https→http` 降级重定向。
9. 当前发布的安装器与插件二进制均**未做代码签名**，Windows SmartScreen 可能提示「未知发布者」（与 Inno、NSIS 或自研安装器无关）；请从官方发布页下载并核对同名 `.sha256`。安装器内嵌时间戳等、**两次打包不是字节完全一致**，所以只以发布页附带的同名 `.sha256` 为准。关于更新校验的威胁模型：HTTPS + GitHub Release 同源 `.sha256` 能防传输损坏、下载截断、单文件被中间人篡改以及磁盘 `.exe` 下载后被局部替换（启动前复核哈希）；但**如果 GitHub 仓库/账号或 Release 页面被整体控制，攻击者可以同时替换安装包与 `.sha256`**——防御发布源整体失陷必须引入 Authenticode 代码签名（当前尚未做代码签名）。
10. 许可：第三方组件与模型按各自许可分发，许可/来源原文位于 `<安装目录>\Netmusic.vst3\Contents\Resources\licenses\`；**本项目自身未声明开源许可证（仓库无 LICENSE 文件，默认保留所有权利 All rights reserved）**。NSIS 编译器与头文件仅构建期使用，安装包内嵌 NSIS 标准 stub（按 NSIS `COPYING` 许可分发），`licenses\` 内容仍只由 `bundle-assets.mjs` 清单决定。

## 在 FL Studio 里加载

- **开发构建**：FL Plugin Manager 添加自定义 VST3 搜索路径 `<仓库路径>\dist`（一次性），然后重新扫描插件。
- **安装版**：安装器默认勾选「自动登记 FL VST3 搜索路径」并已写入 `plugclass=7`、`selected=1`，装完后在 Plugin Manager 点「Find more plugins」重新扫描通常即可直接找到 `Netmusic`（若安装时 FL 正在运行需先重启 FL）。只有在你取消勾选自动登记、传了 `/NOFLPATH=1` 或重扫仍未出现时，才把**那个安装目录**（直接包含 `Netmusic.vst3` 文件夹的目录）手动添加为 FL 自定义搜索路径。

> **手动添加自定义路径关键步骤**（开发 `dist` 或关闭了自动登记的安装目录需要）：安装器自动登记时已写好 `plugclass=7`；若你在 FL 界面里手动 `Add path` 添加，FL 会默认当作 VST2（注册表 `plugclass=0`，只扫 `.dll`），必须把该条目的 `plugclass` 改为 `7`（与 `C:\Program Files\Common Files\VST3\` 那条一致）并设 `selected=1`，否则扫不到 `Netmusic.vst3`：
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

NSIS 3 安装版（`<安装目录>` 即直接包含 `Netmusic.vst3` 文件夹的那个目录：管理员模式默认 `C:\Program Files\Common Files\VST3\Netmusic`，当前用户免管理员默认 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`，`/DIR=` 指定的目录原样使用、不再追加 `Netmusic` 子目录；插件按 `FindModel` 的 `<module>\..\Resources` 自动找到模型）：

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
  Uninstall.exe           # NSIS 卸载程序（Windows 卸载项名 Netmusic VST3 插件；卸载子键 Netmusic.VST3.G1oow）
```

## 测试

CI 统一测试命令（构建后依次跑三个宿主测试，全部通过才退出 0）：

```powershell
node scripts/build.mjs --test
```

本地验证按用户要求**不运行 `editortest`**（保留其测试与断言不删不放宽；CI `windows-latest` 的 `node scripts/build.mjs --test` 仍执行它），分步跑当前真实可用的命令：

```powershell
node scripts/bootstrap-toolchain.mjs --self-test   # 离线自检（226 条断言，0 网络请求）
node scripts/build.mjs                             # 构建 dist/ 与 build/{probe,nettest,editortest}.exe
build\probe.exe                                    # 冒烟宿主
build\nettest.exe selftest                         # 后端自检（含更新模块纯离线断言）
build\nettest.exe updatetest                       # 插件内更新本地回环 HTTP 端到端自测
node scripts/build.mjs --self-test                 # 构建脚本离线自检（83 条断言）
node scripts/package-release.mjs --self-test       # 打包脚本纯离线自测（144 条断言，不联网/不调 makensis/不做真实安装）
node scripts/check-release-workflow.mjs            # 对真实 .github/workflows/release.yml 的静态校验（197 项检查）
node scripts/check-release-workflow.mjs --self-test  # 校验器自检（261 断言）
node scripts/package-release.mjs                   # 真实打包（或加 --skip-build 复用 dist/）：用 makensis 编译安装器并自动执行
                                                   # 沙箱 verifyPackage 安装/模型推理/FL 沙箱/迁移/篡改拒绝/卸载与真实环境零侵入自验
# 需要单独跑界面回归时才手动执行 build\editortest.exe（本地按用户要求默认不跑；CI --test 会跑）
```

- `build\nettest.exe <cmd>` 可用子命令：`parse`、`detail`、`url`、`fetch`、`paths [--module-dir <dir>]`、`config`、`clear-cache`、`cfgtest`、`analyzetest`、`onnxtest`、`rsa`、`aes`、`analyze <wav> [--force]`、`beatgen <out.wav> <bpm> <tonic> <major|minor> [seconds]`、`logmel`、`keycqt <wav> [dump.bin]`、`qr`、`qrkey`、`qrcheck`、`setcookie`、`modelpath [--module-dir <dir>] <fileName>`、`modelinstalltest --expect-model-dir <dir> [--analyze-dir <tmp>] <fileName...>`、`selftest`、`updatetest`（以不带参数运行的 usage 为准）。`paths` 以 `key=value` 多行输出 `moduleDir` / `repoRoot` / `fallback` / `mode`（`override` / `repo` / `installed`）/ `localAppData` / `defaultDataDir` / `dataDir` / `cacheDir` / `configPath`；`modelpath` 输出 `found` 与 `path`；`modelinstalltest` 在 C++ 内断言 `FindModel` 精确指向 `<expect-model-dir>\<fileName>` 并验证同目录 `onnxruntime.dll` 加载，传 `--analyze-dir` 时真实运行 `Analysis::AnalyzeFile` 断言 BPM 与调性都来自模型而非 DSP；`updatetest` 在本地回环 HTTP 服务上测试更新检查、302 跟随、大文件分块流式下载、CNG SHA-256 与 `.sha256` 文件名匹配、哈希/大小不符与 403/404/500/坏 JSON 拒绝且不破坏旧正式文件、中途取消清理 `.part` 等端到端场景。
- `editortest.exe` 与 `nettest` 的隔离测试会自动使用临时数据目录（`NETMUSIC_DATA_DIR`）与测试模式（`NETMUSIC_EDITOR_TEST=1`），不改动真实 `.runtime/config.json` 与 `.runtime/cache`。安装器的 `verifyPackage` 同样不改真实卸载键、真实 FL 搜索路径、真实开始菜单与真实 `%LOCALAPPDATA%\NetmusicVST`（只用 `/UNINSTALLSUBKEY`/`/PREVSUBKEY`/`/FLREGKEY` 沙箱键、`/STARTMENUDIR`/`/DATADIR` 沙箱重定向目录与临时 `/DIR`，并做前后 8 项真实环境只读快照比对）。
- 发行与数据目录断言覆盖：`nettest selftest` 内含 `CmdDataDirTest`（仓库 `dist` 构建 → `.runtime`；stray `AGENTS.md` 的安装目录、无标记目录、仓库 `build/` 测试宿主 → `%LOCALAPPDATA%\NetmusicVST`；`NETMUSIC_DATA_DIR` 覆盖与恢复）以及更新模块离线断言；`probe` 校验工厂版本与 `VERSION` 一致并用 `GetFileVersionInfo` 校验 `FileVersion`/`ProductVersion`/`ProductName`/`CompanyName`/`OriginalFilename`；`package-release.mjs` 每次正常打包自动跑的沙箱 `verifyPackage` 对 `setup.exe` 实测（中文+空格目录静默安装、沙箱卸载注册项与 `QuietUninstallString`、逐文件 sha256、模型落 bundle `Contents\Resources` 并真实推理、数据目录规则、覆盖安装清废弃文件、FL 沙箱登记与卸载回滚、`/NOFLPATH=1`、沙箱迁移、多偏移篡改拒绝与卸载保留用户额外文件，开始菜单卸载快捷方式创建/解析/卸载清理、`/NOSHORTCUTS=1`、默认卸载保留假数据目录、`/CLEANUSERDATA=1` 只删固定四项并保留用户自加文件、`/UELEVDRY` 提权判定与参数拼装干跑、非沙箱传沙箱专用参数 87 拒绝，以及真实环境前后 8 项快照一致）。
- 发布链路自检：`node scripts/package-release.mjs --self-test`（纯离线 `144` 条断言：许可门禁、布局映射、NSIS 转义与模板 15 占位符契约、CLI 参数解析、卸载提权判定/参数拼装与快捷方式/数据清理安全契约等）、`node scripts/check-release-workflow.mjs --self-test`（工作流静态校验器自检 261 断言）、`node scripts/build.mjs --self-test`（构建与 VERSION/COFF VERSIONINFO 自检 83 断言）、`node scripts/bootstrap-toolchain.mjs --self-test`（工具链与 NSIS 3.13 pin 自检 226 断言，0 网络请求）。端到端安装自验**不是** `--self-test` 的一部分，而是每次正常执行 `node scripts/package-release.mjs` 打包时自动运行。
- 常用环境变量：

| 变量 | 作用 |
|---|---|
| `NETMUSIC_DATA_DIR` | 覆盖运行时数据目录（隔离测试用；生产同样生效，慎设） |
| `NETMUSIC_EDITOR_TEST=1` | 测试模式：启用测试钩子消息与 API 基址覆盖；生产不设时所有测试钩子被忽略 |
| `NETMUSIC_API_BASE` | 仅当测试模式开启且为 `http://` 回环地址时生效；生产与任意非回环地址一律忽略 |
| `NETMUSIC_UPDATE_API_BASE` | 插件内更新检查 API 基址覆盖：仅当测试模式开启（`NETMUSIC_EDITOR_TEST=1`）且为 `http://` 回环地址（`127.0.0.1`/`localhost`/`[::1]`）时生效（拼接 `/repos/G1oow/Netmusic/releases/latest`），只有此时才允许回环 `http://` 资产下载；生产与任意非回环一律忽略并强制 `https://api.github.com/repos/G1oow/Netmusic/releases/latest` |
| `NETMUSIC_BRIDGE_LOG` | 编辑器诊断日志输出路径（默认 `<数据目录>\logs\plugin.log`，开发构建即 `.runtime\logs\plugin.log`，安装版为 `%LOCALAPPDATA%\NetmusicVST\logs\plugin.log`） |
| `NETMUSIC_SNAPSHOT` | 首帧 PNG 快照输出路径（供 UI 回归查看） |
| `NETMUSIC_MODELS_DIR` | 模型目录**独占**覆盖（非空时只查该目录，禁用其它回退；指向空目录可强制走 DSP 回退） |
| `NETMUSIC_ONNXRUNTIME_DLL` | `onnxruntime.dll` 路径覆盖 |
| `NETMUSIC_TOOLCHAIN_DIR` / `NETMUSIC_TOOLCHAIN_CACHE_DIR` | 引导脚本的工具链目录与下载缓存目录（默认缓存放 `$env:PI_SCRATCH_DIR\netmusic-toolchain-cache`） |

## 运行时数据与登录态安全

- 运行时数据目录按场景唯一确定（详见 ADR 0003 修订 / ADR 0011 / ADR 0013 / ADR 0014）：**开发构建**（模块位于 `<仓库>\dist\Netmusic.vst3\` 下且祖先目录含 `AGENTS.md`）用仓库根的 `.runtime/`（已 gitignore）；**安装/分发版**（NSIS 安装器装到默认目录 `C:\Program Files\Common Files\VST3\Netmusic`、免管理员默认目录、任意自定义目录、手动复制到 `C:\Program Files\Common Files\VST3` 或 FL 自定义搜索路径，即使上级碰巧有 stray `AGENTS.md`）固定用 `%LOCALAPPDATA%\NetmusicVST`；环境变量 `NETMUSIC_DATA_DIR` 非空时优先覆盖。
- 数据目录内容：`config.json`（**明文**保存登录态 `MUSIC_U` / `__csrf`，以及音质、缩放字段；`font` 字段仅保留兼容）、`cache\<songId>\<歌手 - 标题> [<档位>].<ext>` 与同目录 `<音频文件名>.meta.txt`（`ext/quality/size/md5` 缓存元数据，缺失或不匹配即视为缓存未命中并重新下载）、分析旁挂缓存 `<音频文件名>.analysis.txt`（`version=7`、`source=model`、`models=<模型指纹>`，只在 BPM 与调性都来自模型时写入）、`logs\plugin.log`（编辑器诊断日志）、`updates\`（插件内自动更新下载的安装包 `<setupName>`；下载中写 `.part`，校验通过后原子替换；卸载与「清理缓存」都不删它）。
- 插件 bundle / 安装目录**永不写入**运行时文件：`editortest` 结束前扫描 `dist/Netmusic.vst3` 断言无配置/缓存/日志残留，`package-release.mjs` 自验也断言安装目录在 `probe` 与模型验证过程中不被写入额外文件。设置抽屉的「运行时目录」只读框显示当前路径，下方提示行按 `override` / `installed` / `repo` 给出中文说明，不可写时改用警示色（日志 `event=data-dir mode=... writable=0|1 warn=0|1 pathHex=... noteHex=...`，不记录明文路径）。仓库改名、移动会改变开发构建的数据位置，安装版不受影响。
- 登录态在磁盘上以**明文**保存（本机任何进程/备份均可读）；日志不会记录 Cookie 值（`editortest` 对全日志做明文与 hex 双重扫描断言）。`config.json` 损坏时会被备份为 `config.json.corrupt-<timestamp>` 并在界面提示，不会静默丢登录态。
- 「清理缓存」只删除 `<数据目录>/cache`（含音频、`.meta.txt` 与 `.analysis.txt`，删除前做路径归一与边界校验），保留 `config.json` 与 `updates\`（`updates\` 里的安装包可手动删除）。

## 音质档位、VIP 与试听限制

- 三个档位：无损 FLAC（优先，需黑胶 VIP）、320k MP3、128k MP3；始终保留网易云原格式，不转 WAV，缓存文件名带档位标签（`lossless` / `320k` / `128k` / `<N>k` / `<ext>-<N>k`），不同档位互不串档。
- 没有登录态或登录态无黑胶 VIP 时会自动降级（例如请求无损但服务端下发 320k MP3），界面明确标注「降级音质」并给出说明，不静默失败。
- VIP 曲目拿不到播放地址（code `-110`）时提示粘贴包含黑胶 VIP 权益的 `MUSIC_U`；服务端返回 `freeTrialInfo`（仅试听片段）时直接拦截，不下载、不缓存，也不把试听片段当成完整曲目展示。
- 扫码登录走旧版明文 `/api/login/qrcode/*` 通道（固定客户端身份串与 UA）；网易云风控按网络环境/会话指纹动态判定，真机扫码可能在手机确认后返回 `8821`（或 `-462`）。此时界面显示中文风控说明并提供「改用粘贴 Cookie」按钮（必要时自动滚动到可视位置并可一键聚焦 Cookie 输入框），可点「刷新二维码」重试。

## 模型与第三方许可

随包分发的第三方运行时与模型（许可证文件位于 bundle 内 `Contents\Resources\licenses\`，由 `scripts/bundle-assets.mjs` 单一声明驱动，缺失即构建报错。下表「文件」列给出开发 bundle 相对路径；NSIS 安装版中这些文件仍在 `<InstallDir>\Netmusic.vst3\` 下的同一相对位置——模型收回 bundle 内的 `Contents\Resources`，不再有并列的 `<安装目录>\model\`）：

| 组件 | 文件 | 许可 |
|---|---|---|
| ONNX Runtime 1.22.0 | `Contents\x86_64-win\onnxruntime.dll` | MIT（附 `onnxruntime-LICENSE.txt` 与 `onnxruntime-ThirdPartyNotices.txt`） |
| Beat This! small0（BPM） | `Contents\Resources\beat_this_small0.onnx` | MIT（代码与权重，附 `beat-this-LICENSE.txt`） |
| VST3 SDK 3.8.1（头文件/桩） | 编入插件二进制 | MIT（附 `vst3sdk-LICENSE.txt`） |
| drone-v2（调性） | `Contents\Resources\drone-v2.onnx` | MIT（代码与权重，附 `drone-v2-LICENSE.txt`） |
| MiSans Bold（界面字体） | 内嵌于 `Netmusic.vst3`（PE RT_RCDATA id 101，不裸放 `.ttf`） | 小米字体许可（附官方原件 `MiSans-LICENSE.pdf` 与 `MiSans-NOTICE.txt`） |

- 两个随包模型与 ONNX Runtime 均允许公开与商业再分发（`scripts/bundle-assets.mjs` 中 `redistribution: 'allowed'`、`commercialUse: true`）；原 S-KEY 模型（权重仅限非商业研究）与旧 MusicalKeyCNN `keynet.onnx` 均已淘汰，不再随包分发（见 ADR 0015）。
- 模型与运行库缺失、损坏或输入异常（过短/过静/形状不符/输出非有限等）时，BPM 与调性各自回退到内置 DSP 估计（自相关 + 对数正态先验；4096 点 FFT 峰值 chroma + Krumhansl-Kessler 相关），DSP 回退结果不写入模型缓存（缓存为 `version=7`、`source=model`、`models=beat-this-small0+drone-v2`，指纹不符自动失效重算）。
- 工具链下载的组件以 `scripts/bootstrap-toolchain.mjs` 中固定的 URL/commit 与 sha256 为准（LLVM 23.1.7、xwin 0.10.0 / MSVC 14.44.17.14 / SDK 10.0.26100、VST3 SDK 3.8.1、ONNX Runtime 1.22.0、Beat This! small0 与 drone-v2 两个模型及其许可快照、MiSans 字体包与官方许可 PDF，以及仅构建期使用的 NSIS 3.13 便携编译器与简体中文语言文件）。
- 许可过滤（`scripts/bundle-assets.mjs` 的 `selectLicensesForAssets`）会被构建与打包共用：被活跃资产引用的许可必含、仅被排除资产引用的许可剔除、未被任何资产引用的许可（如 VST3 SDK MIT）始终包含。**本项目自身代码未声明开源许可证**（仓库无 LICENSE 文件，默认保留所有权利 All rights reserved）；第三方组件与模型分别遵循上述许可。

## 目录结构

```
CONTEXT.md            术语表
AGENTS.md             开发/代理约定（工具链、构建、测试、环境变量、模型许可）
README.md             本文件
docs/adr/             架构与范围决策（0001–0014；0011 为单一版本源/VERSIONINFO/发行门禁，0012 为自研安装器历史方案，0013 为 Inno 安装器（已被 0014 部分取代，bundle 内模型布局保留），0014 为 NSIS 安装器与插件内自动更新）
docs/frontend-design.md  原生前端设计规范
scripts/              bootstrap-toolchain.mjs（工具链引导，含 NSIS 便携编译器）、build.mjs + build-lib.mjs（增量构建/资产复制）、
                      bundle-assets.mjs（随包运行时/模型/许可单一声明 + 许可筛选）、version.mjs、version-resource.mjs（COFF VERSIONINFO）、
                      package-release.mjs（NSIS 打包并自动跑沙箱 verifyPackage 自验）、check-release-tag.mjs、check-release-workflow.mjs、
                      installer/netmusic.nsi（NSIS 方案 A 模板）、installer/generate-assets.mjs 与 installer/assets/（品牌图标与导轨黑胶位图）、
                      release-install-template.md / release-notes-template.md（INSTALL.md 与 Release Notes 模板）
.github/workflows/release.yml  GitHub Release 工作流（本地用 check-release-workflow.mjs 静态校验；v0.1.0 与 v0.2.0（旧自研安装器版）远端已跑通发布，NSIS 打包链路需 push 后远端实跑确认）
src/plugin/           插件 C++ 源码（netmusic、projectstate、ui/*、net/*）
tools/{probe,nettest,editortest,testwav,testhttp}/  冒烟与测试宿主、合成测试音频与回环 HTTP 测试服务
.toolchain/ .runtime/ dist/ build/  [gitignored] 工具链（含 nsis/）、运行时数据（.runtime 仅开发构建，含 config/cache/logs/updates；安装版用 %LOCALAPPDATA%\NetmusicVST）、产物与中间文件
VERSION               单一版本源（纯文本，当前 0.3.0；发版 tag v<VERSION>）
1.js                  网易云接口参考实现（只读）
```
