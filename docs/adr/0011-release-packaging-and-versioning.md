# 单一版本源 `VERSION`、Windows VERSIONINFO 与可复现 Release 打包（#20）

<!-- status: accepted -->

> 状态：已接受。部分取代 ADR 0003 的数据目录规则（开发构建留在仓库 `.runtime/`，安装/分发版固定写 `%LOCALAPPDATA%\NetmusicVST`）；纠正 ADR 0002 中「LLVM 便携包提供 `llvm-rc`」的记述（当前固定的 LLVM 23.1.7 包内既无 `rc.exe` 也无 `llvm-rc`，VERSIONINFO 改由纯 Node 生成 COFF `.rsrc` 对象链接）。资产与许可清单继承 ADR 0008 / 0010。
>
> 后续修订（ADR 0012，部分取代本文第 5–7 节的分发形式）：发行产物改为自研原生安装器 `Netmusic-<版本>-win-x64-setup.exe`（`setup.exe` 解包安装、自定义安装目录、模型装入 `<安装目录>\model\`）及同名 `.sha256`，不再以 zip 作为发行产物。本文版本源 `VERSION`、VERSIONINFO COFF 生成、分场景数据目录、许可门禁与筛选、GitHub Actions 安全约束（pin、最小权限、tag 校验、禁 `Compress-Archive` 绕过、测试门禁）继续有效。
> 后续修订（ADR 0013，取代 ADR 0012 安装器部分）：发行安装器改由 Inno Setup 编译（`scripts/installer/netmusic.iss` + repo-local `.toolchain/inno/ISCC.exe`），模型收回插件 bundle `Contents\Resources`（不再有并列 `<安装目录>\model\`），安装器自身的 `VFT_APP` COFF VERSIONINFO 也随之废止（改由 ISCC `VersionInfo*` 指令写入；插件仍用本文的默认 `VFT_DLL` COFF VERSIONINFO）。本文其余规则（`VERSION` 单一来源、资产与许可清单及门禁、分场景数据目录、工作流安全约束）继续有效。下方 `v0.2.0` 远端记录发布的是 ADR 0012 的自研安装器，属历史事实；后续发行切到 ADR 0013 的 Inno 安装器。
> 状态更新（远端运行记录）：`v0.1.0` tag 流水线（run `53187108176`）已在 GitHub Actions 全绿跑通并公开发布 `Netmusic 0.1.0` zip；ADR 0012 的 `setup.exe` 工作流也已在 `v0.2.0` tag 流水线（run `53194520172`）全绿跑通并发布 `Netmusic 0.2.0` 的 `setup.exe` 与 `.sha256`（该次发布的是 ADR 0012 的自研安装器；后续发行已切换为 ADR 0013 的 Inno Setup 安装器）。
> 后续修订（ADR 0014，取代 ADR 0013 安装器框架部分）：发行安装器改由 NSIS 3.13 编译（`scripts/installer/netmusic.nsi` + repo-local `.toolchain/nsis/makensis.exe`），卸载器改为 `Uninstall.exe`（新卸载项 `Netmusic.VST3.G1oow`），支持旧 Inno 安装自动覆盖迁移、默认勾选登记 FL VST3 搜索路径与插件内检查更新下载校验拉起安装；本文 `VERSION` 单一来源、插件 VERSIONINFO、许可门禁、数据目录与 workflow 安全约束继续有效。

## 背景

issue #20 的目标是把「能构建」推进到「能分发」：

- 需要一个可下载、可自验的 Release 包（zip + sha256），而不是手工压缩 `dist/` 目录；包内不能夹带 `.runtime/`、日志、测试 exe 或仓库元数据。
- 版本号此前散落在 C++ 源码常量里，容易与 bundle/发布页不一致；需要单一版本源，并让 Windows 文件属性（`FileVersion` / `ProductVersion` / `ProductName` 等）自动跟随。
- 安装版把运行时数据（明文登录态、缓存、日志）写进用户解压目录或插件安装目录是明显缺陷：ADR 0003 的「向上找 `AGENTS.md`」判据在「任意目录解压、上级恰好有 stray `AGENTS.md`」时会误判。需要按模块位置分场景确定数据目录，并让插件 bundle 目录永远保持纯净。
- 随包资产包含模型权重，许可门禁必须可机器校验：被排除的资产不能被静默带进发布包，被剔除资产对应的许可也不能留在包里，而完全不引用资产的许可（如 VST3 SDK MIT）不应被误删。
- 需要一个可复现、权限最小化、带测试门禁的 GitHub Release 流程，且发版 tag 必须与版本号一致。

## 决策

### 1. 单一版本源 `VERSION`

- 仓库根新增纯文本文件 `VERSION`（当前 `0.1.0`），格式 `major.minor.patch`；`scripts/version.mjs` 负责解析与校验（非法内容中文报错）。
- `scripts/build.mjs` 每次构建生成 `build/generated/netmusic_version.h`：`NETMUSIC_VERSION_STRING`（宽字符串）、`NETMUSIC_VERSION_UTF8`、`NETMUSIC_VERSION_MAJOR` / `MINOR` / `PATCH` / `BUILD`、`NETMUSIC_PRODUCT_NAME`、`NETMUSIC_VENDOR_NAME`，并把 `/I build/generated` 加入编译 include。
- 消费方：`netmusicentry.cpp` 的工厂/类版本、`nativeui.cpp` 顶栏版本文案（`VST3 // <版本>`，窄窗退化为纯版本号）都取自该头文件；改版本只改 `VERSION`，不在源码硬编码。发版时 tag 固定为 `v<VERSION>`（当前 `v0.1.0`）。
- `tools/probe/probe.cpp` 断言工厂版本与 `VERSION` 一致，并用 `GetFileVersionInfo` 断言 `FileVersion` / `ProductVersion` / `ProductName` / `CompanyName` / `OriginalFilename` 正确。

### 2. Windows VERSIONINFO 资源（纯 Node 生成 COFF 对象）

- `.toolchain` 的 LLVM 23.1.7 便携包里没有 `rc.exe` / `llvm-rc`，且 `lld-link` 拒绝 `.res` 输入，因此传统「`.rc` → `.res` → 链接」路径不可用。
- `scripts/version-resource.mjs` 用纯 Node 生成一个最小 AMD64 COFF 对象：`.rsrc$01`（资源目录 root → type 16 `RT_VERSION` → name 1 → lang 1033，附 `IMAGE_REL_AMD64_ADDR32NB` 重定位）与 `.rsrc$02`（`VS_VERSIONINFO` UTF-16 数据，StringFileInfo `040904b0`）；`build.mjs` 将其写到 `build/generated/netmusic-version.obj` 并加入链接，`lld-link` 自动合并为 `.rsrc` 段并解析重定位。
- 字段：`FileVersion` / `ProductVersion` 等于 `VERSION`（数值四段 `[major, minor, patch, 0]`），`ProductName=Netmusic`、`CompanyName=G1oow`、`OriginalFilename=Netmusic.vst3`、`FileDescription=Netmusic VST3 plugin`、`LegalCopyright=Copyright (C) G1oow`。

### 3. 运行时数据目录分场景（详见 ADR 0003 修订）

- 优先级唯一确定：`NETMUSIC_DATA_DIR` 非空 → override；模块位于含 `AGENTS.md` 的 `<root>` 的 `dist/Netmusic.vst3/...` 下（向上 ≤12 层、大小写不敏感、相对路径以 `dist/netmusic.vst3/` 开头）→ `<root>/.runtime`（`repo` 模式，`IsFallback()=false`）；其它一切位置 → `%LOCALAPPDATA%\NetmusicVST`（`installed` 模式，`IsFallback()=true`）。
- **插件 bundle / 安装目录永不写** `config.json` / `cache` / `logs`；「清理缓存」只删 `<DataDir>/cache`（路径归一与边界校验）；`config.json` 明文保存 `MUSIC_U` / `__csrf`（损坏备份 `config.json.corrupt-<timestamp>`）；`DataDirWritable()` 以写删 `.netmusic-write-test-<pid>.tmp` 实测可写性。
- 设置抽屉显示只读数据目录框与下方提示行（不可写用 `Pal::Danger` 警示），初始化写诊断日志 `event=data-dir mode=<override|installed|repo> writable=<0|1> warn=<0|1> pathHex=.. noteHex=..`（路径与提示以 UTF-8 hex 记录，不落明文路径）。
- 测试：`nettest paths [--module-dir <dir>]` 输出 `key=value` 多行；`nettest selftest` 含 `CmdDataDirTest` 覆盖各场景数据目录推导；`package-release.mjs` 自验在解压根目录放 stray `AGENTS.md` 后验证数据目录规则，并断言 bundle / 解压目录不被写入运行时文件。

### 4. 许可过滤共享函数

- `scripts/bundle-assets.mjs` 导出 `selectLicensesForAssets(allAssets, activeAssets, licenseFiles, { allowNonCommercialOnly })`，由 `build.mjs` 与 `package-release.mjs` 共用：被活跃资产引用的许可必含；仅被排除资产引用的许可剔除；**不被任何资产引用的许可（如 VST3 SDK MIT）始终包含**；`nonCommercialOnly` 仅在允许非商业时包含。
- `build.mjs` 还校验活跃资产的每个声明许可都在有效许可集中（否则报错退出），并清理 `Contents/Resources/licenses/` 中不在有效集合内的文件。
- `--commercial`（或 `NETMUSIC_COMMERCIAL_BUILD=1`）保留为通用门禁：按 `redistribution === 'allowed'` 过滤资产并按上述规则过滤许可、清理残留。当前清单 3 个资产全部 `allowed`，因此 `--commercial` 目前不排除任何资产。
- 打包同样由 `scripts/bundle-assets.mjs` 清单驱动，**不绑定具体模型文件名**：新增/替换模型只需改清单，打包、许可门禁与自验自动跟随。

### 5. `scripts/package-release.mjs`：可分发自验 Release 包

CLI：

```
node scripts/package-release.mjs [--mode public|non-commercial-research] [--skip-build]
  [--repo-root <dir>] [--out-dir <dir>] [--stage-dir <dir>] [--manifest <file.json>]
  [--release-notes] [--self-test]
```

流程：清空并新建 `build/release-staging`（`--stage-dir` 可改）→ `planPackage` 许可门禁 → 默认跑 `node scripts/build.mjs`（`--skip-build` 跳过）→ 按白名单从 `.toolchain` 校验 sha256 + size 复制资产与许可（只有主二进制 `Netmusic.vst3` 取自 `dist/...`）+ 渲染 `INSTALL.md` → 写确定性 zip 与 `.sha256` 到 `dist/release/`（`--out-dir` 可改）→ `verifyPackage` 严格自验 → `finally` 总删除 staging。失败时删除本次产出的 zip / `.sha256` / `.tmp`。

门禁与模式：

- `forbidden` 资产任何模式都拒绝。
- `public`（默认）：遇任何非 `allowed` 资产**直接中文报错拒绝**（不是静默过滤），不留 staging 与产物。
- `non-commercial-research`：要求清单至少含一个 `non-commercial-research` 资产（否则提示改用 `public`）；zip 名带 `-non-commercial-research` 后缀；`INSTALL.md` 与 Release Notes 顶部有醒目「⚠️ 仅限非商业研究用途（NON-COMMERCIAL RESEARCH ONLY）」横幅并点名受限资产，且包含受限资产声明的许可文件。

zip 与哈希：纯 Node 实现，条目排序、正斜杠路径、UTF-8 名 flag `0x0800`、deflate level 9、固定 DOS 时间 `1980-01-01 00:00:00`，因此同一输入字节级确定（实测两次打包 sha256 一致）。`.sha256` 内容 `<小写hex>  <zip文件名>\n`（两个空格）。`FORBIDDEN_ZIP_PATTERNS` 禁掉 `.runtime` / `.git` / `.toolchain` / `.pi`、`config.json` / `AGENTS.md` / `VERSION` / `1.js`、`cache` / `logs`、`.meta.txt` / `.analysis.txt` / `.log` / `.pdb` / `.obj` / `.tmp` / `.part`、音频媒体扩展名与测试 exe 等。zip 名 `Netmusic-<版本>-win-x64.zip`（research 模式追加后缀），校验文件为 `<zip>.sha256`。

当前公开包精确内容（13 个文件）：`INSTALL.md`；`Netmusic.vst3/Contents/x86_64-win/{Netmusic.vst3, onnxruntime.dll}`；`Netmusic.vst3/Contents/Resources/{beat_this_small0.onnx, keynet.onnx}`；`Netmusic.vst3/Contents/Resources/licenses/` 下 8 个许可/来源文件（`onnxruntime-LICENSE.txt`、`onnxruntime-ThirdPartyNotices.txt`、`vst3sdk-LICENSE.txt`、`beat-this-LICENSE.txt`、`musical-key-cnn-LICENSE.txt`、`musical-key-cnn-rs-LICENSE.txt`、`musical-key-cnn-rs-LICENSE-ROSA.txt`、`musical-key-cnn-rs-SOURCE.md`）。

`verifyPackage` 自验：重读 zip 与 `.sha256` 比对哈希与文件名格式 → 条目路径安全（防 zip slip）与禁止模式 → 精确白名单与顶层项（仅 `Netmusic.vst3/` 与 `INSTALL.md`）→ 系统 `tar.exe -xf`（回退 PowerShell `Expand-Archive`）解压到全新系统临时目录 → 核对解压清单、主二进制与 `dist` 源 sha256 一致、每个资产 size + sha256 一致、许可集合与 sha256 精确一致 → `INSTALL.md` 必需内容检查（版本、外层 `Netmusic.vst3` 文件夹、`plugclass`、`MUSIC_U`、`8821`、`SmartScreen`、`未声明开源许可证` 等；research 模式另查非商业横幅与受限资产名）→ 文本文件扫描无 `MUSIC_U=<长 token>` 明文泄漏 → 用仓库 `build/probe.exe` 测**解压出的**插件（断言加载路径确为解压路径、VERSIONINFO 版本等于 `VERSION`）→ 在解压根目录放 stray `AGENTS.md` 后跑 `build/nettest.exe paths --module-dir <解压 binDir>`（去 env 覆盖）断言 `fallback=true`、`mode=installed`、`repoRoot` 为空、默认目录为 `%LOCALAPPDATA%\NetmusicVST` 且不在解压目录内，并验证 `NETMUSIC_DATA_DIR` 覆盖仍生效 → 删除该 `AGENTS.md` 并确认解压目录文件集合未变化 → 清理临时解压目录。

`--self-test`（28 断言）：版本/命名、合成清单门禁正反例、许可筛选、模板与横幅、zip 顺序无关确定性与 UTF-8 往返、禁止路径、`check-release-tag` 正反例；再在系统临时目录构造临时 repo（拷真实插件 / `probe` / `nettest` + 合成 `.toolchain` 文件与 `--manifest` JSON），跑 public 拒绝（验证无 staging / out 残留）与 research 端到端打包自验，检查 zip 内容、`INSTALL.md` 横幅、`.sha256`、`--release-notes`，最后清理临时目录。前置：已构建 `dist/Netmusic.vst3` 与 `build/{probe,nettest}.exe`。

`--release-notes` 只向 stdout 输出渲染后的 Release Notes（含许可表格与非商业横幅），不执行构建。

### 6. Tag 校验与 GitHub Actions

- `node scripts/check-release-tag.mjs <tag>` 校验 `<tag> === 'v' + VERSION`，不符中文报错并以退出码 1 结束。
- `.github/workflows/release.yml`：`name: Release`；触发 `push` tags `v*` 与 `workflow_dispatch`（input `mode`，choice `public` / `non-commercial-research`，默认 `public`；tag 触发强制 `public`）。权限顶层 `contents: read`；build job 只读；release job 仅 `refs/tags/v` 运行且 `contents: write`。运行环境 `windows-latest`（交互式桌面会话支持 UI 测试）、Node 24；`actions/checkout`、`setup-node`、`cache`、`upload-artifact`、`download-artifact` 全部固定 40 位 commit SHA。只缓存工具链下载归档缓存（不缓存 `build` / `dist` / 整个 `.toolchain`），每次跑 `bootstrap-toolchain.mjs` 幂等校验安装。
  - build job：tag 引用时先 `check-release-tag.mjs` → `bootstrap-toolchain.mjs` → `node scripts/build.mjs --test`（probe + nettest selftest + editortest）→ `package-release.mjs --skip-build --mode ...`（内置自验）→ 上传 `dist/release/*.zip` 与 `*.sha256` 为 workflow artifact（`if-no-files-found: error`，保留 7 天）。
  - release job（仅 tag）：下载 artifact 到 `dist/release`，再次跑 `check-release-tag.mjs`，并用 PowerShell 复核恰好 1 个 zip + 1 个 `.sha256` 且哈希匹配，渲染 UTF-8 无 BOM 的 `build/release-notes.md`（`Out-File -Encoding utf8NoBom`），用 `gh release create`（`GH_TOKEN: ${{ github.token }}`、`--verify-tag`、`--notes-file`）创建 GitHub Release，附 zip 与 `.sha256`；不使用 `--clobber`、不删旧 Release（同名已存在则失败退出）。手动非 tag 触发只产出 workflow artifact 供下载，不建 GitHub Release。
- `scripts/check-release-workflow.mjs`：纯 Node 零依赖的最小 YAML 块解析器 + 结构化校验（触发器与 `v*` 过滤、无 `pull_request_target`、顶层只读权限与 release job 权限/`if` 限制、action 必须为白名单 40 位 SHA pin、tag 校验前置与复核、cache 不含 `build` / `dist`、先 `build --test` 再 `package-release.mjs` 且禁止 `Compress-Archive` 绕门禁、upload 带 `.zip` 与 `.sha256`、`gh release create` 用 `--notes-file` / `GH_TOKEN` 且无 `--clobber` 等）。支持 `--file <path>` 与 `--self-test`（真实文件正向 + ≥15 类变异坏例 + 解析器边界用例，≥35 断言）。

### 7. 诚实声明与分发边界

- workflow 与离线校验器已完成本地静态校验，但 **GitHub Actions 尚未在远端实际运行过**：首次运行需要用户当次授权推送/tag 后触发。本机公开模式打包已实测成功，且两次打包 sha256 字节级一致。
- Release zip 内二进制**未做代码签名**，Windows SmartScreen 可能提示「未知发布者」；`INSTALL.md` 与 README 要求用户核对 SHA256。
- 项目仓库**没有 LICENSE 文件，项目自身代码未声明开源许可证**（默认保留所有权利 All rights reserved）；第三方组件与模型遵循 `Contents/Resources/licenses/` 中各自许可。在公开仓库分发由无开源许可证项目编译的二进制前，应由仓库权利人自行确认授权意愿——本文不替权利人做法律结论。

## 被否决的替代方案

- **手工 `Compress-Archive` 打包 `dist/`**：不校验白名单、不校验哈希、会连带 `.runtime/` 残留、测试 exe 或旧资产；没有确定性 zip、没有 `.sha256`、没有解压后自验。workflow 里也禁止用 `Compress-Archive` 绕过门禁。
- **`public` 模式静默剔除受限权重后照常发版**：用户会拿到与文档、许可声明不一致的包，并且受限资产被「悄悄去掉」后签名/版本含义不清。改为显式拒绝并给出中文指引（改用 `--mode non-commercial-research` 或从清单移除该资产）。
- **继续用「父目录有 `AGENTS.md`」判断数据目录**：安装版解压到任意目录时，若上级恰好存在 stray `AGENTS.md`，就会被误判成开发构建并把明文 `MUSIC_U`、缓存与日志写进用户目录。改为「祖先目录有 `AGENTS.md` 且模块相对路径以 `dist/netmusic.vst3/` 开头」的双条件判据。
- **引入 `rc.exe` / CMake**：本机无管理员权限、工具链必须 repo-local，LLVM 便携包不含 `rc.exe` / `llvm-rc`，`lld-link` 也不接受 `.res`；为一条版本资源引入 CMake + Windows SDK 资源编译器成本过高。纯 Node 生成 COFF `.rsrc` 对象既满足 ADR 0002 的 repo-local 约束，又免于额外工具。
- **第三方非 pin 的 GitHub Release action**（如 `softprops/action-gh-release` 之流）：无法审计其行为、可能静默覆盖已有 Release；改为 `gh` CLI + 固定 SHA pin 的官方 action，且不传 `--clobber`。
- **在 C++ 源码多处硬编码版本号**：与 `VERSION` 漂移风险高，且 `FileVersion` 需要另行维护；改为生成头文件 + 生成的 VERSIONINFO 对象，只改 `VERSION`。

## 后果

- 改版本只需改 `VERSION`，并打 tag `v<VERSION>`；构建脚本每次自动重生成版本头与 VERSIONINFO 对象，`probe` 与 `editortest` 会校验二者与 `VERSION` 一致。
- 旧模型/旧缓存的兼容策略不变：分析旁挂缓存仍为 `version=4` + `MODEL_FINGERPRINT`（`beat-this-small0+musical-key-cnn-keynet`）校验，本 ADR 不改变指纹与缓存版本；更换/新增资产时由 `bundle-assets.mjs` 清单驱动打包与许可过滤。
- 开发构建（模块在 `<repo>/dist/Netmusic.vst3/`）数据仍留仓库 `.runtime/` 便于查看与清理；安装版数据隔离到 `%LOCALAPPDATA%\NetmusicVST`，插件 bundle 目录保持纯净。
- `build/release-staging` 用完即删（失败路径也会清理），产物只有 `dist/release/Netmusic-<版本>-win-x64.zip` 与 `.sha256`。
- 未签名二进制 + 无项目 LICENSE 的分发边界持续存在：需要在发布页/`INSTALL.md`/README 明确披露；由仓库权利人决定公开分发的授权意愿。
- GitHub Actions 首次真实运行仍待用户授权推送/tag 触发验证；离线校验器（`check-release-workflow.mjs`）只能保证工作流文件的静态约定。
