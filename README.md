# Netmusic VST

一个 Windows x64 VST3 插件：粘贴网易云音乐**分享链接** → 解析出单曲并下载音频（保留原格式：无损 FLAC 或 MP3，不转 WAV）→ 展示曲目信息 → 从「拖拽区」把缓存音频拖进宿主（FL Studio）轨道；顶栏「节拍」页显示本机模型估计的 BPM 与调性，并把 BPM 复制到剪贴板供 FL Studio 速度显示粘贴。界面为纯原生 Direct2D/DirectWrite（不依赖 WebView2）。

领域术语见 [CONTEXT.md](CONTEXT.md)，架构与范围决策见 [docs/adr/](docs/adr/)，界面视觉/交互规范见 [docs/frontend-design.md](docs/frontend-design.md)，开发与代理约定见 [AGENTS.md](AGENTS.md)。

## 使用流程

1. **解析**：在「解析」页的输入框粘贴分享链接（或整段分享文案），点击「解析」（或按 Enter）。支持 `music.163.com/song?id=`、`/m/song?id=`、`#/song?id=` 变体、`y.music.163.com`、`163cn.tv` 短链与纯数字编号；歌单/专辑/电台链接会被拒绝。解析成功后自动在后台下载音频并开始节拍分析。
2. **拖入宿主 / 单击复制**：解析完成后「拖拽区」激活。按住拖拽区移动超过拖动阈值即发起 OLE 拖拽（`CF_HDROP`），可把缓存音频直接拖入 FL Studio 轨道/播放列表；单击则把同一个缓存音频文件复制到剪贴板（`CF_HDROP`），在 FL 轨道按 `Ctrl+V` 粘贴。两条路径都只允许运行时数据目录 `cache\` 下的文件（开发构建为仓库 `.runtime\cache\`，安装/分发版为 `%LOCALAPPDATA%\NetmusicVST\cache\`）。
3. **节拍页**：点击顶栏「节拍」页签查看当前曲目的 BPM（保留 1 位小数，如 `120.0`）与调性（如 `C 大调`、`F# 小调`）。「复制 BPM」把 1 位小数 BPM 文本写入剪贴板，再到 FL Studio 速度显示处双击 → `Ctrl+V` → 回车；「重新分析」跳过旁挂缓存强制重算。VST3 没有写入宿主 tempo 的接口，插件不做任何宿主窗口自动化。
4. **登录态**：点顶栏「设置」打开抽屉 —— 可直接粘贴 Cookie（完整 Cookie、`MUSIC_U=...` 或裸 token），或点「扫码登录」用网易云音乐 App 扫码确认（803 成功后自动写入 `config.json` 并同步输入框与顶栏状态）。抽屉还提供音质档位（无损 FLAC（优先，需黑胶 VIP）/ 320k MP3 / 128k MP3）、界面字体、顶栏缩放步进器（80%–150%，步进 10%）、显示当前运行时数据目录（下方提示行会标注是开发构建的仓库 `.runtime` 还是安装版默认数据目录，不可写时会警示）与「清理缓存」（只删 `cache/`，保留 `config.json`）。

## 环境要求

- Windows 10 及以上 x64；宿主实测为 FL Studio 25/26（VST3，2 in / 2 out 立体声直通）。
- 无需 WebView2 Runtime；FLAC/MP3 解码用系统自带的 Media Foundation（Windows N 版需安装 Media Feature Pack）。
- 开发/构建侧：仓库内自带工具链（`.toolchain/`，已 gitignore），不装任何系统组件、不需要管理员权限；只需要系统已有 `node` 与 Windows 自带的 `curl.exe` / `tar.exe` 供引导脚本使用。

## 引导工具链与构建（全部在仓库内）

```powershell
node scripts/bootstrap-toolchain.mjs --self-test   # 离线自检（不下载任何东西）
node scripts/bootstrap-toolchain.mjs               # 幂等安装/校验 .toolchain（LLVM、xwin、VST3 SDK、ONNX Runtime、模型与许可）
node scripts/build.mjs                             # 增量构建
node scripts/build.mjs --force                     # 全量重编
node scripts/build.mjs --self-test                 # 构建脚本离线自检（版本排序、依赖判定、原子复制、许可清单与筛选、VERSION/COFF VERSIONINFO，共 87 条断言）
node scripts/build.mjs --commercial                # 通用许可过滤构建（按资产清单剔除不允许商业再分发的资产；当前无被排除项）
node scripts/build.mjs --commercial                # 通用许可过滤构建（按资产清单剔除不允许商业再分发的资产；当前无被排除项）
node scripts/package-release.mjs                   # 打包可自验 Release（默认 public；产物在 dist/release/）
node scripts/package-release.mjs --skip-build      # 复用已有 dist/ 产物直接打包（工作流内用法）
node scripts/package-release.mjs --self-test       # 打包脚本离线自检 + 临时 repo 端到端打包自验（28 条断言；需先构建 dist 与 build/probe、build/nettest）
node scripts/package-release.mjs --mode non-commercial-research   # 仅当清单含仅限非商业研究的资产时可用的模式（不适用于当前清单）
node scripts/check-release-tag.mjs v0.1.0          # 校验发版 tag 与版本一致（tag 必须等于 v<VERSION>）
node scripts/check-release-workflow.mjs            # 离线静态校验 .github/workflows/release.yml
node scripts/check-release-workflow.mjs --self-test  # 校验器自检（真实文件 + 变异坏例 + 解析器边界）

- 版本与产物：版本号唯一来源是仓库根纯文本 `VERSION`（当前 `0.1.0`，格式 `major.minor.patch`，改版本只改它并打同名 tag `v0.1.0`）。每次构建由 `scripts/build.mjs` 生成 `build/generated/netmusic_version.h`（`NETMUSIC_VERSION_STRING` 等宏，编译加 `/I build/generated`）与 `build/generated/netmusic-version.obj`（`scripts/version-resource.mjs` 用纯 Node 生成的最小 COFF `.rsrc` 对象，写入 Windows `FileVersion`/`ProductVersion`/`ProductName`/`CompanyName`/`OriginalFilename` 等 VERSIONINFO；工具链里没有 `rc.exe`/`llvm-rc`，`lld-link` 也不接受 `.res`，所以不用 `.rc` 流程）。产物：`dist/Netmusic.vst3/Contents/x86_64-win/{Netmusic.vst3,onnxruntime.dll}`、`Contents/Resources/{beat_this_small0.onnx,keynet.onnx}`、`Contents/Resources/licenses/*`，测试宿主 `build/{probe,nettest,editortest}.exe`，以及打包产物 `dist/release/Netmusic-0.1.0-win-x64.zip` 与 `.zip.sha256`。`dist/`、`build/`、`.toolchain/`、`.runtime/` 均不入库。
- 增量构建用 `clang-cl /showIncludes` 记录每个目标依赖的全部头文件，并把编译参数哈希写进 `build/obj/*.obj.deps.json`：源文件、任一所含头（含 `tools/testwav/testwav.h` 与 VST3 SDK 头）或参数变化才重新编译；编译先写 `*.obj.tmp`，成功后原子改名，单个编译失败会终止其余编译子进程并清理全部临时目标，不留半截 `.obj`。
- 运行时 DLL/模型按「大小 + sha256」比较后再复制（内容相同则跳过），复制在编译链接之后；覆盖目标被宿主占用（例如 FL Studio 仍加载着旧插件）时会打印中文处理指引并以非零退出（不打印裸异常堆栈）。许可文件每次强制复制到 `Contents/Resources/licenses/`，缺任一源文件直接报错退出。
- 商业构建（`--commercial` 或环境变量 `NETMUSIC_COMMERCIAL_BUILD=1`）：按 `scripts/bundle-assets.mjs` 清单的 `redistribution` / `nonCommercialOnly` 标记过滤资产与许可文件，并删除 dist 与 `build/models/` 中残留的被排除/已淘汰资产（旧 S-KEY 模型与 `skey-weights-NOTICE.txt` 无论是否 `--commercial` 都会清除）。当前随包的两个模型（Beat This! small0、MusicalKeyCNN）与 ONNX Runtime 均允许商业再分发，因此 `--commercial` 目前不排除任何资产，保留为通用许可门禁。
- 发布打包（`scripts/package-release.mjs`，详见 ADR 0011）：先清空并新建 `build/release-staging`（用完即删，`--stage-dir` 可改）→ 许可门禁 → 默认先跑 `node scripts/build.mjs`（`--skip-build` 跳过）→ 按 `scripts/bundle-assets.mjs` 清单白名单从 `.toolchain` 校验 sha256 + size 复制模型/运行库/许可并渲染 `INSTALL.md`（只有主二进制取自 `dist/`）→ 写确定性 zip 与 `.sha256` 到 `dist/release/`（`--out-dir` 可改，两次打包字节级一致）→ 解压后严格自验（哈希、条目白名单与禁止模式、`INSTALL.md` 必需内容、无明文 `MUSIC_U` 泄漏、用 `probe` 测解压出的插件与 VERSIONINFO、放一个 stray `AGENTS.md` 后确认 `nettest paths` 仍走 `%LOCALAPPDATA%\NetmusicVST`）。门禁：`public`（默认）遇任何非 `allowed` 资产**直接中文报错拒绝**（不静默剔除）；`--mode non-commercial-research` 要求清单至少含一个仅限非商业研究的资产，zip 名带 `-non-commercial-research` 后缀，`INSTALL.md`/Release Notes 顶部加醒目非商业横幅并点名受限资产，且随包带上受限资产声明的许可文件。当前公开包为 13 个文件（`INSTALL.md` + 完整 `Netmusic.vst3` bundle 含 2 个模型、`onnxruntime.dll` 与 8 个许可/来源文件）。`--release-notes` 只把渲染后的 Release Notes 输出到 stdout，不构建。
- 许可过滤由 `scripts/bundle-assets.mjs` 的 `selectLicensesForAssets` 统一决定（`build.mjs` 与 `package-release.mjs` 共用）：被活跃资产引用的许可必含、仅被排除资产引用的许可剔除、**没被任何资产引用的许可（如 VST3 SDK MIT）始终包含**、`nonCommercialOnly` 只在允许非商业时包含；`build.mjs` 还会校验活跃资产声明的每个许可都在有效集合内并清理 `licenses/` 里的多余文件。
- 发版自动化（`.github/workflows/release.yml`）：`push` tag `v*` 与手动 `workflow_dispatch`（可选 `mode`，tag 触发强制 `public`）触发；权限顶层只读、仅 release job 在 `refs/tags/v` 上获得 `contents: write`；所有 action 固定 40 位 commit SHA；只缓存工具链下载归档；构建 job 依次跑 `check-release-tag` → `bootstrap-toolchain` → `node scripts/build.mjs --test` → `package-release.mjs --skip-build`，再上传 zip 与 `.sha256` artifact；release job 复核 tag 与哈希、渲染 Release Notes 后用 `gh release create`（`--verify-tag`、`--notes-file`，不用 `--clobber`）发布。手动非 tag 触发只产出 artifact，不建 Release。本地静态校验用 `node scripts/check-release-workflow.mjs`。**诚实声明：workflow 与离线校验器已完成本地静态校验，但 GitHub Actions 尚未在 GitHub 远端实际运行过（首次运行需仓库所有者授权推送/tag 后触发）；本机公开构建 zip 已实测打包、确定性复跑与自验通过。**

## 从 Release zip 安装（普通用户）

1. 从发布页下载 `Netmusic-<版本>-win-x64.zip` 与同名的 `Netmusic-<版本>-win-x64.zip.sha256`（当前版本 `0.1.0`）。
2. 校验下载包（PowerShell，两个哈希应完全一致，不区分大小写）：

   ```powershell
   Get-FileHash .\Netmusic-0.1.0-win-x64.zip -Algorithm SHA256
   Get-Content .\Netmusic-0.1.0-win-x64.zip.sha256   # 形如 <sha256>  <文件名>
   ```

3. 解压后**整体复制外层的 `Netmusic.vst3` 文件夹**（连同其 `Contents\` 目录结构）到 VST3 插件目录，例如 `C:\Program Files\Common Files\VST3\Netmusic.vst3`（需管理员权限）或 FL Studio 的自定义 VST3 搜索路径对应的目录。**不能只拷内层的 `Contents\x86_64-win\Netmusic.vst3` 单个文件**：同目录的 `onnxruntime.dll` 与 `Contents\Resources` 里的模型、许可文件必须一起存在，否则模型推理会失效（退化为内置 DSP 估计）并缺少第三方许可文件。
4. 若使用 FL Studio 自定义 VST3 搜索路径，按下方「在 FL Studio 里加载」的关键步骤把该路径登记为 VST3 类型（注册表 `plugclass=7`、`selected=1`），再重新扫描。
5. 运行时数据（`config.json`、`cache\`、`logs\`）固定在 `%LOCALAPPDATA%\NetmusicVST`，**不会写进安装目录**；即使解压/安装目录的上级碰巧有 `AGENTS.md` 也不会改写位置。`config.json` 内是**明文** `MUSIC_U` / `__csrf`，请不要分享数据目录或把配置文件发给他人。设置抽屉的「运行时目录」会显示当前实际路径与模式提示。
6. 当前发布的二进制**未做代码签名**，Windows SmartScreen 可能提示「未知发布者」；请以上述 SHA256 校验为准，并只从官方发布页下载。
7. 许可：第三方组件与模型按各自许可分发，许可/来源原文位于 bundle 内 `Contents\Resources\licenses\`；**本项目自身未声明开源许可证（仓库无 LICENSE 文件，默认保留所有权利 All rights reserved）**。

## 在 FL Studio 里加载

FL Plugin Manager 添加自定义 VST3 搜索路径（一次性），然后重新扫描插件。开发时这个路径是 `<仓库路径>\dist`；安装/分发版则是**直接包含 `Netmusic.vst3` 文件夹的那个 VST3 目录**（例如 `C:\Program Files\Common Files\VST3` 或你解压后放置 `Netmusic.vst3` 的自定义目录的父目录）。

> **关键步骤**：FL 界面里添加的搜索路径默认被当作 VST2（注册表 `plugclass=0`，只扫 `.dll`），必须把该条目的 `plugclass` 改为 `7`（与 `C:\Program Files\Common Files\VST3\` 那条一致）并设 `selected=1`，否则扫不到 `Netmusic.vst3`：
>
> ```powershell
> # 注册表：HKCU\SOFTWARE\Image-Line\Shared\Plugin search paths\List\<n>\
> #   path = <仓库路径>\dist      plugclass = 7      selected = 1
> ```
>
> 扫描日志位于 FL 安装目录下的 `Support\Logs\PluginManager v<版本>.log`（本机为 `G:\FL25\setting\FL Studio\Support\Logs\PluginManager v1.8.1.5589.log`），插件记录写到 `...\Plugin database\Installed\Effects\VST3\Netmusic.fst`。重新扫描后新插件才会出现在插件列表里（先在 Plugin Manager 里点 Find more plugins）。

bundle 目录结构（**整个 `Netmusic.vst3` 文件夹必须一起移动/复制**，只拷内层 `Contents\x86_64-win\Netmusic.vst3` 会丢失同目录的 `onnxruntime.dll` 与 `Contents\Resources` 里的模型）：

```
dist\Netmusic.vst3\
  Contents\
    x86_64-win\Netmusic.vst3
    x86_64-win\onnxruntime.dll
    Resources\{beat_this_small0.onnx, keynet.onnx}
    Resources\licenses\{*.txt, *.md}
```

## 测试

统一测试命令（构建后依次跑三个宿主测试，全部通过才退出 0）：

```powershell
node scripts/build.mjs --test
```

等价的分步命令：

```powershell
build\probe.exe                     # 冒烟宿主：导出符号→工厂→类信息→createInstance→总线→接口→process 直通
build\nettest.exe selftest          # 后端命令行自检（解析/接口/配置/缓存/分析/模型运行库/并发卸载等）
build\editortest.exe                # 编辑器与原生 UI 宿主测试（需可交互桌面会话，会创建窗口）
```

- `build\nettest.exe <cmd>` 可用子命令：`parse`、`detail`、`url`、`fetch`、`paths [--module-dir <dir>]`、`config`、`clear-cache`、`cfgtest`、`analyzetest`、`onnxtest`、`rsa`、`aes`、`analyze <wav> [--force]`、`beatgen <out.wav> <bpm> <tonic> <major|minor> [seconds]`、`logmel`、`keycqt <wav> [dump.bin]`、`qr`、`qrkey`、`qrcheck`、`setcookie`、`selftest`（以不带参数运行的 usage 为准）。`paths` 以 `key=value` 多行输出 `moduleDir` / `repoRoot` / `fallback` / `mode`（`override` / `repo` / `installed`）/ `localAppData` / `defaultDataDir` / `dataDir` / `cacheDir` / `configPath`。
- `editortest.exe` 与 `nettest` 的隔离测试会自动使用临时数据目录（`NETMUSIC_DATA_DIR`）与测试模式（`NETMUSIC_EDITOR_TEST=1`），不改动真实 `.runtime/config.json` 与 `.runtime/cache`；`editortest` 结束后会断言真实配置哈希与缓存目录未变。
- 各自覆盖的 #20 断言：`nettest selftest` 内含 `CmdDataDirTest`（仓库 `dist` 构建 → `.runtime`；stray `AGENTS.md` 的安装目录、无标记目录、仓库 `build/` 测试宿主 → `%LOCALAPPDATA%\NetmusicVST`；`NETMUSIC_DATA_DIR` 覆盖与恢复）；`probe` 校验工厂版本与 `VERSION` 一致并用 `GetFileVersionInfo` 校验 `FileVersion`/`ProductVersion`/`ProductName`/`CompanyName`/`OriginalFilename`；打包自验（`package-release.mjs`）解压后在解压根目录放 stray `AGENTS.md` 仍断言安装版默认数据目录为 `%LOCALAPPDATA%\NetmusicVST`（不落入解压目录）并实测 `NETMUSIC_DATA_DIR` 覆盖生效。
- 发布链路自检：`node scripts/package-release.mjs --self-test`（打包门禁/许可筛选/确定性 zip/临时 repo 端到端打包与解压自验，28 条断言）、`node scripts/check-release-workflow.mjs --self-test`（工作流静态校验器自检，≥35 断言）、`node scripts/build.mjs --self-test`（87 断言，含 `VERSION`/COFF VERSIONINFO 与许可筛选）。
- 常用环境变量：

| 变量 | 作用 |
|---|---|
| `NETMUSIC_DATA_DIR` | 覆盖运行时数据目录（隔离测试用；生产同样生效，慎设） |
| `NETMUSIC_EDITOR_TEST=1` | 测试模式：启用测试钩子消息与 API 基址覆盖；生产不设时所有测试钩子被忽略 |
| `NETMUSIC_API_BASE` | 仅当测试模式开启且为 `http://` 回环地址时生效；生产与任意非回环地址一律忽略 |
| `NETMUSIC_BRIDGE_LOG` | 编辑器诊断日志输出路径（默认 `<数据目录>\logs\plugin.log`，开发构建即 `.runtime\logs\plugin.log`，安装版为 `%LOCALAPPDATA%\NetmusicVST\logs\plugin.log`） |
| `NETMUSIC_SNAPSHOT` | 首帧 PNG 快照输出路径（供 UI 回归查看） |
| `NETMUSIC_MODELS_DIR` | 模型目录覆盖（指向空目录可强制走 DSP 回退） |
| `NETMUSIC_ONNXRUNTIME_DLL` | `onnxruntime.dll` 路径覆盖 |
| `NETMUSIC_TOOLCHAIN_DIR` / `NETMUSIC_TOOLCHAIN_CACHE_DIR` | 引导脚本的工具链目录与下载缓存目录（默认缓存放 `$env:PI_SCRATCH_DIR\netmusic-toolchain-cache`） |

## 运行时数据与登录态安全

- 运行时数据目录按场景唯一确定（详见 ADR 0003 修订 / ADR 0011）：**开发构建**（模块位于 `<仓库>\dist\Netmusic.vst3\` 下且祖先目录含 `AGENTS.md`）用仓库根的 `.runtime/`（已 gitignore）；**安装/分发版**（Release zip 解压到任意目录、复制到 `C:\Program Files\Common Files\VST3`、FL 自定义搜索路径，即使上级碰巧有 stray `AGENTS.md`）固定用 `%LOCALAPPDATA%\NetmusicVST`；环境变量 `NETMUSIC_DATA_DIR` 非空时优先覆盖。
- 数据目录内容：`config.json`（**明文**保存登录态 `MUSIC_U` / `__csrf`，以及音质、字体、缩放字段）、`cache\<songId>\<歌手 - 标题> [<档位>].<ext>` 与同目录 `<音频文件名>.meta.txt`（`ext/quality/size/md5` 缓存元数据，缺失或不匹配即视为缓存未命中并重新下载）、分析旁挂缓存 `<音频文件名>.analysis.txt`（`version=4`、`source=model`、`models=<模型指纹>`，只在 BPM 与调性都来自模型时写入）、`logs\plugin.log`（编辑器诊断日志）。
- 插件 bundle / 安装目录**永不写入**运行时文件：`editortest` 结束前扫描 `dist/Netmusic.vst3` 断言无配置/缓存/日志残留，`package-release.mjs` 自验也断言解压目录在验证过程中不被写入。设置抽屉的「运行时目录」只读框显示当前路径，下方提示行按 `override` / `installed` / `repo` 给出中文说明，不可写时改用警示色（日志 `event=data-dir mode=... writable=0|1 warn=0|1 pathHex=... noteHex=...`，不记录明文路径）。仓库改名、移动会改变开发构建的数据位置，安装版不受影响。
- 登录态在磁盘上以**明文**保存（本机任何进程/备份均可读）；日志不会记录 Cookie 值（`editortest` 对全日志做明文与 hex 双重扫描断言）。`config.json` 损坏时会被备份为 `config.json.corrupt-<timestamp>` 并在界面提示，不会静默丢登录态。
- 「清理缓存」只删除 `<数据目录>/cache`（含音频、`.meta.txt` 与 `.analysis.txt`，删除前做路径归一与边界校验），保留 `config.json`。

## 音质档位、VIP 与试听限制

- 三个档位：无损 FLAC（优先，需黑胶 VIP）、320k MP3、128k MP3；始终保留网易云原格式，不转 WAV，缓存文件名带档位标签（`lossless` / `320k` / `128k` / `<N>k` / `<ext>-<N>k`），不同档位互不串档。
- 没有登录态或登录态无黑胶 VIP 时会自动降级（例如请求无损但服务端下发 320k MP3），界面明确标注「降级音质」并给出说明，不静默失败。
- VIP 曲目拿不到播放地址（code `-110`）时提示粘贴包含黑胶 VIP 权益的 `MUSIC_U`；服务端返回 `freeTrialInfo`（仅试听片段）时直接拦截，不下载、不缓存，也不把试听片段当成完整曲目展示。
- 扫码登录走旧版明文 `/api/login/qrcode/*` 通道（固定客户端身份串与 UA）；网易云风控按网络环境/会话指纹动态判定，真机扫码可能在手机确认后返回 `8821`（或 `-462`）。此时界面显示中文风控说明并提供「改用粘贴 Cookie」按钮（必要时自动滚动到可视位置并可一键聚焦 Cookie 输入框），可点「刷新二维码」重试。

## 模型与第三方许可

随包分发的第三方运行时与模型（许可证文件位于 bundle 内 `Contents\Resources\licenses\`，由 `scripts/bundle-assets.mjs` 单一声明驱动，缺失即构建报错）：

| 组件 | 文件 | 许可 |
|---|---|---|
| ONNX Runtime 1.22.0 | `Contents\x86_64-win\onnxruntime.dll` | MIT（附 `onnxruntime-LICENSE.txt` 与 `onnxruntime-ThirdPartyNotices.txt`） |
| Beat This! small0（BPM） | `Contents\Resources\beat_this_small0.onnx` | MIT（代码与权重，附 `beat-this-LICENSE.txt`） |
| VST3 SDK 3.8.1（头文件/桩） | 编入插件二进制 | MIT（附 `vst3sdk-LICENSE.txt`） |
| MusicalKeyCNN（调性） | `Contents\Resources\keynet.onnx` | MIT 声明（附 `musical-key-cnn-LICENSE.txt`、`musical-key-cnn-rs-LICENSE.txt`、`musical-key-cnn-rs-LICENSE-ROSA.txt`、`musical-key-cnn-rs-SOURCE.md`） |

- 两个随包模型与 ONNX Runtime 均允许公开与商业再分发（`scripts/bundle-assets.mjs` 中 `redistribution: 'allowed'`、`commercialUse: true`）；原 S-KEY 模型（权重仅限非商业研究）已淘汰，不再随包分发。MusicalKeyCNN 以 MIT 发布模型权重，但其训练数据含 GiantSteps MTG 与 Beatport EDM Key Dataset（标注 CC BY-SA 4.0）的许可 caveat 见 ADR 0010。
- 模型与运行库缺失、损坏或输入异常（过短/过静/形状不符/输出非有限等）时，BPM 与调性各自回退到内置 DSP 估计（自相关 + 对数正态先验；4096 点 FFT 峰值 chroma + Krumhansl-Kessler 相关），DSP 回退结果不写入模型缓存（缓存为 `version=4`、`source=model`、`models=beat-this-small0+musical-key-cnn-keynet`，指纹不符自动失效重算）。
- 工具链下载的组件以 `scripts/bootstrap-toolchain.mjs` 中固定的 URL/commit 与 sha256 为准（LLVM 23.1.7、xwin 0.10.0 / MSVC 14.44.17.14 / SDK 10.0.26100、VST3 SDK 3.8.1、ONNX Runtime 1.22.0、Beat This! small0 与 MusicalKeyCNN 两个模型及其许可快照）。
- 许可过滤（`scripts/bundle-assets.mjs` 的 `selectLicensesForAssets`）会被构建与打包共用：被活跃资产引用的许可必含、仅被排除资产引用的许可剔除、未被任何资产引用的许可（如 VST3 SDK MIT）始终包含。**本项目自身代码未声明开源许可证**（仓库无 LICENSE 文件，默认保留所有权利 All rights reserved）；第三方组件与模型分别遵循上述许可。

## 目录结构

```
CONTEXT.md            术语表
AGENTS.md             开发/代理约定（工具链、构建、测试、环境变量、模型许可）
README.md             本文件
docs/adr/             架构与范围决策（0001–0011；0011 为单一版本源、VERSIONINFO 与 Release 打包）
docs/frontend-design.md  原生前端设计规范
scripts/              bootstrap-toolchain.mjs（工具链引导）、build.mjs + build-lib.mjs（增量构建/资产复制）、
                      bundle-assets.mjs（随包运行时/模型/许可单一声明 + 许可筛选）、version.mjs、version-resource.mjs（COFF VERSIONINFO）、
                      package-release.mjs（可自验 Release 打包）、check-release-tag.mjs、check-release-workflow.mjs、
                      release-install-template.md / release-notes-template.md（INSTALL.md 与 Release Notes 模板）
.github/workflows/release.yml  GitHub Release 工作流（本地用 check-release-workflow.mjs 静态校验；远端尚未实际运行）
src/plugin/           插件 C++ 源码（netmusic、projectstate、ui/*、net/*）
tools/{probe,nettest,editortest,testwav}/  冒烟与测试宿主、合成测试音频
.toolchain/ .runtime/ dist/ build/  [gitignored] 工具链、运行时数据（.runtime 仅开发构建；安装版用 %LOCALAPPDATA%\NetmusicVST）、产物与中间文件
VERSION               单一版本源（纯文本，当前 0.1.0；发版 tag v<VERSION>）
1.js                  网易云接口参考实现（只读）
```
