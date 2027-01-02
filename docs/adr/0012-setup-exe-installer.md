# 以原生 `setup.exe` 解包安装：自定义安装位置与 `./model` 模型目录

<!-- status: superseded by 0013 (historical record) -->

> 状态：**已被 ADR 0013 取代（历史记录）**。自研 `setup.exe` 安装器（`tools/setup/setup.cpp`）、PE overlay 容器、`.netmusic-install.json` 清单卸载、`/UNINSTALL` CLI 与并列 `<安装目录>\model\` 模型布局均已退役，改为 Inno Setup 安装器 + 模型收回 bundle `Contents\Resources`（见 ADR 0013）。以下正文按当时决策原样保留，仅供追溯。
>
> 原状态说明：已接受。部分取代 ADR 0011 中「Release 产物为 zip + `.sha256`、手动复制 bundle」的分发形式（版本源、VERSIONINFO 生成方式、许可门禁、分场景运行时数据目录、工作流安全 pin 等规则不变）；补充 ADR 0008 / 0010 的安装版模型位置（开发构建的 `dist` bundle 布局不变）。

## 背景

ADR 0011 落地的发行物是 `Netmusic-<版本>-win-x64.zip`：用户下载后需要手动解压、整体复制 `Netmusic.vst3` 文件夹到目标位置。用户明确要求改为 **`setup.exe` 安装方式解包安装**：

1. 允许用户自定义插件安装位置（而不是只能手动拷到固定 VST3 目录）。
2. 模型安装**静默跟随**插件安装目录下的 `./model` 子目录（没有单独的模型目录选择框或额外确认步骤，插件能自动从该位置加载模型）。
3. 延续既有硬约束：工具链与依赖只允许在仓库 `.toolchain/` 内、零外部安装器依赖（本机无管理员权限，也不能用 winget/VS 安装器装 Inno Setup / NSIS / WiX）；运行时数据目录规则不变（安装版仍写 `%LOCALAPPDATA%\NetmusicVST` 或 `NETMUSIC_DATA_DIR`，安装目录永不写 `config.json` / `cache` / `logs`）；资产与许可仍由 `scripts/bundle-assets.mjs` 单一清单驱动并经过许可门禁；未签名披露 SmartScreen；项目自身无 LICENSE，如实写未声明开源许可证。

## 决策

### 1. 自研原生 `setup.exe`（零第三方安装器依赖）

- 安装器源码在 `tools/setup/setup.cpp`（单文件 C++20，纯 Win32 + 系统组件，`/MT` 静态链接 CRT，`/SUBSYSTEM:WINDOWS`，无控制台黑窗，也不依赖 WebView2 / .NET / Python）。使用仓库已有的 `clang-cl` 与 `lld-link` 编译链接，`scripts/build-setup.mjs` 负责增量编译（`/showIncludes` + `argsHash` 依赖元数据、`.obj.tmp` 原子改名）并链接为 `build/setup-stub.exe`（裸 stub，无内嵌载荷）。
- 链接参数带 `/BREPRO`、不带 `/DEBUG` / `/PDB`，保证 stub 字节可复现。安装器带 VERSIONINFO 资源（`version-resource.mjs` 扩展 `buildVersionObject(parsed, vendor, options)` 支持 `fileType: 1`（`VFT_APP`）、`FileDescription` 与 `OriginalFilename=setup.exe` 等覆盖，默认参数保持插件原行为不变），版本仍来自唯一版本源 `VERSION`。
- 为什么不用 Inno Setup / NSIS / WiX：它们不在 `.toolchain/` 内，引入即违反「依赖与工具链只允许装在仓库目录内」与无管理员权限约束，且需额外下载未固定的外部二进制。自研安装器只用 Windows 自带 `cabinet.dll`（`compressapi.h` 的 XPRESS_HUFF 压缩）、`bcrypt.dll`（SHA-256）与 `ole32`/`shell32`（文件夹选择对话框），全部随 Windows 10+ 提供。

### 2. 自包含单文件容器（overlay + 逐文件 XPRESS_HUFF + 双层 SHA-256）

`setup.exe` 由打包器把 `stubBytes + payload + footer` 拼接生成（纯 PE 合法 overlay，Windows 加载器忽略 overlay）：

- **payload**（全小端）：
  - 8 字节 magic `NMSETUP1`、`u32` 格式版本 `1`、UTF-8 `version`（长度前缀，来自 `VERSION`）、UTF-8 `mode`（`public` / `non-commercial-research`）、`u32` `entryCount`。
  - 条目按相对目标路径 `relPath` 的 UTF-8 字节序严格递增排列（拒绝忽略大小写重复），每条记录 `relPathLen + relPath`、`method`（`4` = `COMPRESSION_FORMAT_XPRESS_HUFF`；`0` = 不压缩原样存储，压缩无收益或空文件时使用）、`uncompressedSize`（u64）、`compressedSize`（u64）、未压缩内容的 32 字节 `sha256` 与紧随的 `compressedSize` 字节数据。
  - 每个文件独立压缩成块，支持逐文件独立解压与哈希核对，且容器不含任何时间戳/随机字段 → **同一输入两次打包字节完全一致**（确定性）。
- **footer**（固定 56 字节，必须是文件最后 56 字节）：8 字节 magic `NMEND001`、`u64` `payloadOffset`、`u64` `payloadSize`、32 字节 `contentSha256`（对 `[0, payloadOffset + payloadSize)` 即 stub + 整个 payload 求 SHA-256）。
- 完整性规则：`payloadOffset + payloadSize == fileSize - 56`（严格连续，无间隙无尾巴）、`contentSha256` 匹配、所有长度字段读前检查边界、`method` 仅允许 `0`/`4`、单文件与总量上限（256 MiB / 512 MiB）。

### 3. 安装布局与「模型静默跟随 `./model`」

用户选择的 `<安装目录>`（`InstallDir`）是安装根目录，内部布局固定为：

```
<InstallDir>\
  Netmusic.vst3\
    Contents\
      x86_64-win\
        Netmusic.vst3          # 插件主二进制
        onnxruntime.dll        # 必须与插件二进制同目录（LoadLibraryExW 按模块目录加载）
      Resources\
        licenses\...           # 8 个第三方许可/来源文件（仍留 bundle 内满足许可随附）
  model\
    beat_this_small0.onnx      # 模型文件：由 planInstallLayout 映射 modelAssets 到 model/<name>
    keynet.onnx
  INSTALL.md                   # 安装与使用说明
  uninstall.exe                # 安装器自身副本（运行它即卸载）
  .netmusic-install.json       # 安装清单（version / mode / installDir / createdRoot / files / fileSha256）
```

- 模型映射在 `scripts/package-release.mjs` 的 `planInstallLayout(plan)` 完成：`plan.activeModelAssets` 映射到 `model/${a.name}`（**不**用 `bundleTarget` 的 `Contents/Resources/...`），`plan.activeRuntimeAssets` 映射到 `Netmusic.vst3/${a.bundleTarget}`。因此 `onnxruntime.dll` 仍紧贴插件二进制，而 `.onnx` 模型落在 `<InstallDir>\model\`。打包/许可门禁不绑定具体模型文件名（仍读 `bundle-assets.mjs` 清单）。
- 安装器本身对容器里的 `relPath` 是通用解包器（只按安全相对路径落盘并记录清单），模型进 `model\` 由打包映射与下方运行时查找共同保证。
- 开发构建 `dist/Netmusic.vst3` 与 `build/models` 布局完全不变（`build.mjs` 与 `bundle-assets.mjs` 的 `bundleTarget` 不改），只有 `package-release.mjs` 产出的 `setup.exe` 安装布局把模型放进 `<InstallDir>\model\`。

### 4. 运行时模型查找顺序（`Onnx::FindModel` / `FindModelInDir`）

`NETMUSIC_MODELS_DIR` 非空时**独占**只查 `<NETMUSIC_MODELS_DIR>\<fileName>`（禁用一切 bundled fallback，指向空目录仍可强制 DSP 回退，既有测试语义不变）。未设置该变量时按顺序查第一个存在的文件（返回 `lexically_normal` 路径）：

1. `<moduleDir>\..\..\..\model\<fileName>` —— 对 `<InstallDir>\Netmusic.vst3\Contents\x86_64-win\` 解析即 `<InstallDir>\model\<fileName>`。
2. `<moduleDir>\model\<fileName>` —— 模块旁扁平 `model` 兼容。
3. `<moduleDir>\..\Resources\<fileName>` —— 开发 bundle 的 `Contents\Resources`。
4. `<moduleDir>\models\<fileName>` —— `build\models` 测试目录。

因此用户正常在 FL 里把 `<InstallDir>` 添加为 VST3 搜索路径（`plugclass=7`、`selected=1`）时，插件自动从旁边的 `model\` 加载模型，无需环境变量或手动配置。若用户只把 `Netmusic.vst3` 文件夹单独搬走而丢下旁边的 `model\`，`model\` 会脱离相对位置——文档明确指引直接以 `<InstallDir>` 作为 VST3 搜索路径（不单独拷走 bundle 文件夹）。`onnxruntime.dll` 加载逻辑不变（仍在模块同目录，`NETMUSIC_ONNXRUNTIME_DLL` 可覆盖）。

### 5. 自定义安装位置、命令行与交互界面

- 默认安装目录：`%LOCALAPPDATA%\Programs\Netmusic`（当前用户可写，不需要管理员权限）。用户也可浏览/输入任意目录（例如 `D:\VST3\Netmusic`）。若选择 `C:\Program Files\...` 等系统保护目录，需要安装器具备写权限（如以管理员身份运行），安装失败时给出中文原因；运行时数据目录不受安装位置影响。
- 路径校验：拒绝空/相对无法解析路径、盘符根目录（如 `C:\`）与 Windows 系统目录，控制总路径长度；每条目 `relPath` 拒绝 `..` / `.` / 空段、反斜杠、盘符冒号、首尾斜杠、段尾点或空格、控制字符、Windows 保留设备名（`CON`/`PRN`/`AUX`/`NUL`/`COM1..9`/`LPT1..9`），并校验解析后完整路径仍在 `<InstallDir>` 内且中间目录非 reparse point。黑名单禁止打入 `config.json`、`AGENTS.md`、`cache`、`logs`、`.runtime`、`.analysis.txt`、`.meta.txt` 等运行时/仓库文件。
- 命令行参数（大小写不敏感）：
  - `/SILENT` 或 `/VERYSILENT`：静默模式（不弹窗、无 GUI，UTF-8 `key=value` 结果写 stdout/stderr，靠退出码判断成败）。
  - `/DIR=<路径>`（兼容 `/DIR <路径>`、`--dir=...`、带引号或不带引号）：指定安装/卸载目录。
  - `/UNINSTALL`：卸载模式（或直接运行 `<InstallDir>\uninstall.exe`，此时默认目录即其所在目录）。
  - 构建/诊断内部参数：`--pack --input-dir <dir> --manifest <json> --out <exe> [--stub <stub>]`、`--verify <exe>`、`--self-test`。未识别的参数直接报错退出。
- 退出码约定：成功 `0`；参数错误 `1`；载荷/哈希校验失败 `2`；落盘/提交失败 `3`；卸载无有效安装清单 `4`；卸载执行失败 `5`。

### 6. 事务式安装与严格防误删卸载

- **先验后写**：安装器先读取自身 exe、校验 `contentSha256` 与容器结构，并在内存中解压全部条目核对逐文件大小和 SHA-256——**任何哈希/结构不符在触碰目标目录前即失败（退出码 2）**。
- **暂存 + 备份回滚**：通过校验后写入 `<InstallDir>\.netmusic-setup-<pid>.tmp\` 暂存目录，逐文件写后复算 SHA-256；提交阶段在同一卷内先备份被覆盖的旧文件再原子移动新文件，manifest 最后替换；中途任何失败（如 FL Studio 占用导致 `ERROR_SHARING_VIOLATION`）立即还原全部旧文件、删除新文件与暂存目录（新建目录若已空也移除），返回退出码 3，不留半截安装。成功后按旧清单清理新包不再包含的旧文件，并用非递归 `RemoveDirectoryW` 清理变空的旧目录。RAII 保证任何路径都清理暂存目录。
- **覆盖安装**：已存在有效旧清单时继承其 `createdRoot`，避免把用户原有目录误标为安装器新建目录。
- **卸载防误删**：必须有可解析的 `.netmusic-install.json`，否则退出码 `4` 拒绝卸载（绝不盲删自定义目录树）。只 `DeleteFileW` 清单 `files` 中列出的文件（另删 manifest 自身）；目录清理一律用非递归 `RemoveDirectoryW`（非空即失败跳过），仅当 `createdRoot == true` 且 `<InstallDir>` 已空时才移除 `<InstallDir>`。因此用户在安装目录或 `model\` 里另放的文件永远不会被卸载删掉。运行时数据目录 `%LOCALAPPDATA%\NetmusicVST`（含明文 Cookie 与缓存）**不由卸载器删除**（用户可手动清理或在设置抽屉清理缓存）。
- 当运行的是 `<InstallDir>\uninstall.exe` 自身时，先删完其它清单文件与可删空目录，再复制自身到 `%TEMP%` 启动隐藏 `--finish-cleanup` 子进程等待原进程退出后删除原 `uninstall.exe` 并收尾空目录（临时副本自身通过分离的延迟 `cmd /c ... del` 删除并辅以 `MoveFileExW(..., MOVEFILE_DELAY_UNTIL_REBOOT)` 兜底清理），父进程立即以 0 退出。

### 7. 许可门禁、自验与 Release 工作流

- `package-release.mjs` 沿用 `planPackage` 许可门禁与 `selectLicenses`（`public` 拒绝任何非 `allowed` 资产；`non-commercial-research` 要求含非商业资产且名称追加 `-non-commercial-research` 后缀、界面/INSTALL.md/Release Notes 带醒目非商业横幅）。CLI 主用法不变（`--mode`、`--skip-build`、`--release-notes`、`--self-test` 等），`--skip-build` 只跳过完整插件构建，安装器 stub 始终经 `build-setup.mjs` 增量构建以保证最新。产物改名为：
  - `dist/release/Netmusic-<版本>-win-x64-setup.exe`（public）或 `...-non-commercial-research-setup.exe`
  - 同名 `.sha256`（`<64hex>  <文件名>\n`），不再把 `.zip` 作为发行产物。
- `verifyPackage` 自验（全部在系统临时目录进行并清理）：
  1. `.sha256` 格式与哈希核对；Node 端**独立二进制解析器**解析容器结构、白名单、逐条 `sha256`/`size` 声明、`contentSha256` 与连续性；C++ `--verify` 全量解压核对哈希。
  2. **真实子进程静默安装**到含中文与空格的自定义目录 `/SILENT /DIR=...`：核对顶层精确白名单（5 项）、逐文件 sha256（模型在 `model\` 且 `Contents\Resources` 下无 `.onnx`）、`uninstall.exe` 副本一致、manifest 正确、文本无 `MUSIC_U=<token>` 泄漏、`INSTALL.md` 必需说明齐全、research 横幅与受限资产点名。
  3. 用 `build/probe.exe` 测安装出的 `Netmusic.vst3`（模块路径与 VERSIONINFO 版本断言），并在 `probe` 前后断言安装目录零新增/零改动。
  4. 放 stray `AGENTS.md` 后用 `nettest paths --module-dir` 验证安装版数据目录仍为 `%LOCALAPPDATA%\NetmusicVST` 且 `NETMUSIC_DATA_DIR` 覆盖生效。
  5. **模型路径与真实推理验证**：临时把 `nettest.exe` 拷进安装 `binDir` 运行 `modelinstalltest --expect-model-dir <InstallDir>\model ...`（内部在 C++ 宽字符串层精确断言 `FindModel` 指向 `<InstallDir>\model\<name>` 并加载同目录 `onnxruntime.dll`；真实模型名齐全时加 `--analyze-dir` 跑 `Analysis::AnalyzeFile` 断言 `bpmFromModel && keyFromModel`），并用 `modelpath` 断言 `NETMUSIC_MODELS_DIR` 指向空目录时 `found=false`（独占覆盖）。测完删除临时 `nettest` 副本并确认安装目录恢复精确预期集合。
  6. **篡改拒绝**：复制并翻转 1 字节的安装器跑 `/SILENT` 必须非零退出且目标目录无残留文件。
  7. **卸载验证**：放用户额外文件后卸载，确认只删清单文件、用户文件与非空目录保留；干净安装（`createdRoot=true`）卸载后安装根目录消失；并实测 `<InstallDir>\uninstall.exe /SILENT` 自删路径（轮询确认 `uninstall.exe` 消失）。
- `.github/workflows/release.yml` 结构与安全约束不变（固定 action SHA pin、最小权限、`build.mjs --test` 在 CI `windows-latest` 上仍包含 `editortest`、禁 `Compress-Archive` 绕过、tag 与 `VERSION` 前置校验、release job `refs/tags/v*` + `contents: write` + `--verify-tag` 无 `--clobber`）；仅把上传 artifact、release job 文件计数/SHA256 复核与 `gh release create` 附件从 `.zip` 改为 `*-setup.exe` + `.sha256`。`scripts/check-release-workflow.mjs` 同步收紧为强制 `*-setup.exe`、拒绝 `.zip`、强制 `Get-FileHash` 复核并新增对应变异坏例。

## 被否决的替代方案

- **沿用 zip 或同时发布 zip + setup.exe**：用户已明确安装方式改为 `setup.exe` 解包；双产物会让发布页选择、CI 计数/哈希门禁与说明文档翻倍复杂，且 zip 仍诱导用户只拷内层 `.vst3` 单文件或漏拷模型。
- **引入 Inno Setup / NSIS / WiX**：违反 repo-local 工具链与无管理员权限约束；还增加外部未固定版本二进制下载与供应链风险。
- **把模型放进 `<InstallDir>\Netmusic.vst3\model\`（bundle 内）或 bundle `Contents\Resources` 不变**：用户明确要求模型跟随「插件安装目录下的 `./model` 子目录」，与 bundle 文件夹并列的 `<InstallDir>\model` 语义最直接，也避免把 bundle 目录与用户数据/外部目录混淆。
- **安装器自动改写 FL Studio 注册表搜索路径**：用户未要求代改宿主全局/私有配置；写注册表容易与 FL Plugin Manager 自身状态冲突。改为在界面完成提示、`INSTALL.md` 与 Release Notes 明确指引添加 `<InstallDir>` 并设 `plugclass=7`。
- **卸载时递归 `RemoveDirectory` 整棵 `<InstallDir>`**：用户可自定义安装目录（例如选到一个已放其它插件的目录），递归强删会误删用户数据；改为清单驱动单文件删除 + 非递归空目录清理 + `createdRoot` 保护。

## 后果

- 用户下载一个 `*-setup.exe` 即可图形或静默安装/卸载，安装位置自由指定，模型自动落到 `<安装目录>\model` 并被 `FindModel` 优先找到。
- 开发构建（`dist/Netmusic.vst3`、`build/`）与 `build.mjs` 行为不变；`NETMUSIC_MODELS_DIR` 覆盖与 DSP 回退语义不变；分析缓存 `version=4` 与模型指纹不变。
- 安装器与插件二进制均未签名，SmartScreen 提示仍在（文档与 Release Notes 披露并要求核对 `.sha256`）；项目自身无 LICENSE（默认保留所有权利）与 MusicalKeyCNN 训练数据 caveat 披露保持不变。
- 本地验证按用户要求**不运行 `editortest`**；CI `build.mjs --test` 保留 `editortest` 门禁（`v0.1.0` 远端流水线已实测通过）。本地实测通过的非 `editortest` 验证包括：`setup-stub.exe --self-test`（216 断言）、`build-setup.mjs --self-test`（28 断言，修正了「自测后真实 `build/obj/setup` 存在即误报」的断言隔离缺陷）、`package-release.mjs --self-test`（63 断言）、`check-release-workflow.mjs`（197 检查）与 `--self-test`（261 断言）、`build.mjs --self-test`（87 断言）、`bootstrap-toolchain.mjs --self-test`（159 断言）、`nettest selftest`、`probe`（改为宽字符 `wmain` + `LoadLibraryW` + UTF-8 路径输出，避免英文代码页 CI 上中文安装路径经 `LoadLibraryA` 变成 `?` 而失败）；真实 public `setup.exe` 两次完整打包 sha256 字节一致，并实测了 GUI `--dir` 预填、点击「安装」按钮安装到自定义目录、模型哈希核对与卸载零残留。
