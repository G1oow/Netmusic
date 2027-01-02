# 以 Inno Setup 生成安装器并把模型收回 bundle `Contents\Resources`

<!-- status: accepted -->

> 状态：已接受。**取代 ADR 0012** 的自研 `setup.exe` 安装器（`tools/setup/setup.cpp`）、PE overlay 容器与双层 SHA-256、`.netmusic-install.json` 清单卸载、把模型外置到并列 `<安装目录>\model\` 的布局、`/UNINSTALL` 自研 CLI 与「同输入字节级确定」的安装器要求，以及 ADR 0012 对 ADR 0008 / 0010 安装版模型位置的修订。ADR 0011 的 `VERSION` 单一版本源、插件 COFF VERSIONINFO、资产与许可单一清单及门禁、分场景运行时数据目录、GitHub Actions 安全约束（action SHA pin、最小权限、tag 前置校验、禁 `Compress-Archive` 绕过、`build.mjs --test` 测试门禁）**全部继续有效**；ADR 0012 中「安装器由 `version-resource.mjs` 生成 `VFT_APP` COFF 对象」的描述随之废止（安装器自己的 VERSIONINFO 由 Inno 编译器按 `VersionInfo*` 指令写入，插件仍用默认 `VFT_DLL` COFF VERSIONINFO）。ADR 0003（修订）、0008 与 0010 中「安装版资源随 bundle 落在 `Contents\x86_64-win` / `Contents\Resources`」由本文恢复为准。

## 背景

ADR 0012 落地了自研原生 `setup.exe`：单文件 C++ 安装/卸载器内嵌自有二进制容器（`NMSETUP1` payload + 56 字节 footer），把模型装到与 `Netmusic.vst3` 并列的 `<安装目录>\model\`，用自己的 `.netmusic-install.json` 清单驱动卸载。

用户验收后明确指出：安装器的窗口界面、交互流程与卸载方式都不像常见安装器。希望改为**通用安装器体验**：

1. 常规的安装向导（欢迎页、安装前说明、选择目标位置、安装进度、完成），简体中文；
2. 支持**标准 VST3 目录**（默认 `C:\Program Files\Common Files\VST3`，装完 FL Studio 默认扫描即可发现；默认目录末级后由 Issue #22 改为 `Netmusic`，见第 8 节修订）同时保留自定义目录与**免管理员安装**；
3. 在 Windows「设置 → 应用 → 安装的应用」/ 控制面板里有卸载项，而不是只能手动运行安装目录里的卸载程序；
4. 插件 bundle 自包含（模型与运行库、许可都在 `Netmusic.vst3` 内），不再外置 `model\` 迫使额外配置搜索路径。

ADR 0012 当初否决 Inno Setup / NSIS / WiX 的理由是「它们不在 `.toolchain/` 内、本机无管理员权限，安装工具即违反 repo-local 工具链约束」。这一理由在「**把 Inno Setup 编译器便携解出到 `.toolchain/inno/`，只当构建期工具使用，而不是在系统里安装并长期依赖 Inno**」的方式下不再成立：安装器二进制本身从不进入系统目录，也不随发行包分发；系统层面只在一次性的解包步骤里短暂运行其自带安装程序（随后精确清理注册表痕迹），代价完全可控。

同时自研方案的真实代价在这次交付中暴露得相当清楚：

- `tools/setup/setup.cpp` 约 3600+ 行（149 KB）单文件 C++：自绘单窗口表单（文件夹浏览、进度、完成页）、自造二进制容器（逐文件 XPRESS_HUFF + 双层 SHA-256 + 连续性校验）、自造事务回滚与清单卸载协议、自造自删卸载器（`--finish-cleanup` 临时副本 + 延迟删除 + 重启后删除兜底）。
- 没有 Windows「应用和功能」卸载项，用户只能运行安装目录里的 `uninstall.exe`；卸载只能靠自研 `/UNINSTALL` 参数。
- 模型外置到 `<安装目录>\model\`，默认安装目录 `%LOCALAPPDATA%\Programs\Netmusic` 又不在 FL 默认扫描范围内，用户必须手工添加自定义搜索路径并把注册表 `plugclass` 从 `0` 改成 `7`、`selected=1` 才能扫到插件；模型位置与 VST3 搜索路径彼此牵制。
- 要同时维护「安装器构建（`build-setup.mjs` + `setup.cpp`）」与「打包 + Node 端独立容器解析器 + C++ `--verify` 自验」两套实现，且安装器 stub 的 VERSIONINFO 需要 `version-resource.mjs` 额外支持 `VFT_APP` 分支。

## 决策

### 1. 安装器改用 Inno Setup 6.7.4（repo-local 便携编译器）

- 编译器由 `scripts/bootstrap-toolchain.mjs` 安装到 `<toolchain>/inno`（默认仓库 `.toolchain/inno`，受 `NETMUSIC_TOOLCHAIN_DIR` 覆盖规则约束，与其它组件同一套 `<toolchain>` 根）。`COMPONENT_NAMES` 新增 `'inno'`，默认完整 bootstrap 与 CI 的 `node scripts/bootstrap-toolchain.mjs` 都会自动装它。
- 固定版本 `6.7.4`，全部经 `gh-proxy.org` 下载并做 sha256 校验：
  - 安装器包 `https://gh-proxy.org/https://github.com/jrsoftware/issrc/releases/download/is-6_7_4/innosetup-6.7.4.exe`，sha256 `a549929319f9120716677c685535ca4671e4b937b5fdc87e2585f32d8eb30e8c`，size `10604576`（与 GitHub release digest 一致，Authenticode 签名 Pyrsys B.V. 校验通过）。
  - 官方简体中文语言文件 `https://gh-proxy.org/https://raw.githubusercontent.com/jrsoftware/issrc/is-6_7_4/Files/Languages/Unofficial/ChineseSimplified.isl`，sha256 `7d544b9bb1d142cfa11f2e5d3cc8abe2e55f8e066c5124e3772675aa236e1278`，size `20905`，落在 `.toolchain/inno/Languages/ChineseSimplified.isl`。
- **不把 Inno 安装到系统目录**：安装器包下载进缓存、经 `.part` + sha256 校验后，在 `.toolchain` 同卷的 `_bootstrap_tmp_*` 暂存目录里以
  `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /CURRENTUSER /NOICONS /DIR=<stagedInno>`
  运行其自带安装器，把编译器文件解到暂存目录，再整目录原子落位到 `.toolchain/inno`。
- **注册表精确清理**：自带的静默解包会写 `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1` 并生成 `unins000.exe/.dat/.msg`。bootstrap 在收尾辅助函数里只删 `InstallLocation` 与本次 staged 目录匹配的那个键（不匹配就保留并记日志），删除 3 个卸载残留文件，写入标记 `.netmusic-inno-pins.json`；若测试前该键已存在，先用 `reg export` 备份、结束后 `reg import` 恢复。若恢复失败不会删除唯一备份，而是把备份复制到 `.toolchain`（失败再退到系统临时目录）并在报错中给出路径与手工恢复命令、使 bootstrap 非零退出；清理或恢复失败都绝不静默吞掉。
- 完成判定 `isInnoComplete` 校验 8 个非空关键文件（`ISCC.exe`、`Setup.e32`、`SetupLdr.e32`、`SetupLdr.e64`、`ISCmplr.dll`、`ISPP.dll`、`Default.isl`、`Languages/ChineseSimplified.isl`）与 marker 字段；幂等命中时日志 `[toolchain] Inno Setup already complete`。
- Inno 编译器与 ISL 语言文件**仅在构建期使用，不随发行包分发**；`node scripts/bootstrap-toolchain.mjs --self-test` 覆盖其 URL/sha256/组件清单与注册表收尾正反例断言（当前共 222 条断言，0 网络请求）。注：bootstrap CLI 目前只有 `--self-test` 一个参数，`components` 是 `bootstrap(options)` 的编程选项，没有 `--only`/`--components` 开关。

### 2. 安装模式、默认目录与自定义目录

- `scripts/installer/netmusic.iss` 是唯一安装器模板（被 `package-release.mjs` 读入、替换 `{{...}}` 占位符后写到系统临时目录编译，用完即删）。关键指令：固定 `AppId=Netmusic.VST3.G1oow`、`PrivilegesRequired=admin` + `PrivilegesRequiredOverridesAllowed=dialog commandline`、`UsePreviousPrivileges=no`、`UsePreviousAppDir=yes`、`DefaultDirName={code:GetDefaultDirName}`、`ArchitecturesAllowed/InstallIn64BitMode=x64compatible`、`DisableProgramGroupPage=yes`、`DisableStartupPrompt=yes`、`CloseApplications=yes`、`RestartApplications=no`、`Compression=lzma2` + `SolidCompression=yes`、`WizardStyle=modern`、`InfoBeforeFile`（中文安装前说明），只启用 `ChineseSimplified.isl` 一种语言（没有语言选择弹窗），无 `[Icons]` 开始菜单快捷方式。
- `[Code] GetDefaultDirName`：管理员（所有用户）模式默认 `ExpandConstant('{commoncf}\VST3\Netmusic')`，即 `C:\Program Files\Common Files\VST3\Netmusic`；当前用户免管理员模式默认 `ExpandConstant('{usercf}\VST3\Netmusic')`，即 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`（默认目录末级为 `Netmusic`，见第 8 节修订）。`/DIR=<目录>` 覆盖的是 `{app}`——**直接包含 `Netmusic.vst3` 文件夹的目录**（例如 `/DIR="D:\VST3"` 装完为 `D:\VST3\Netmusic.vst3\...` 与 `D:\VST3\INSTALL.md`；`/DIR=` 给出的目录原样使用，不追加 `Netmusic` 子目录）。
- 图形界面：启动时（GUI、非 `/ALLUSERS`、非 `/CURRENTUSER` 且未被记忆覆盖时）显示安装模式对话框让用户选「为所有用户（管理员）」或「仅当前用户（免管理员）」，默认管理员模式；随后是简体中文标准 Inno 向导页（欢迎 / 安装前信息 / 选择目标位置（可浏览或输入自定义目录）/ 安装进度 / 完成）。
- 默认管理员目录 `C:\Program Files\Common Files\VST3\Netmusic` 位于 FL 默认扫描的标准 VST3 目录 `C:\Program Files\Common Files\VST3` 之下，重扫即可（若该 FL 未递归扫描子目录，则把 `C:\Program Files\Common Files\VST3\Netmusic` 加为自定义搜索路径）；免管理员的 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic` 或自定义目录不在默认扫描内时，用户需在 FL Plugin Manager 添加「直接包含 `Netmusic.vst3` 文件夹的目录」为搜索路径（并照旧把该条目的 `plugclass` 改为 `7`、`selected=1` 后重扫）。**安装器仍不自动改写 FL 注册表搜索路径**（理由同 ADR 0012，且现在大多数用户用默认目录则完全不必改）。
- 静默命令（Inno 标准参数，退出码 `0` 为成功，不再输出自研的 `install=ok` 键值行）：
  - 管理员默认目录：`.\<setup>.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS`（装到 `C:\Program Files\Common Files\VST3\Netmusic`）
  - 当前用户免管理员默认目录：`.\<setup>.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER`
  - 自定义目录：`.\<setup>.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /DIR="D:\VST3"`
  - 静默卸载：`"<InstallDir>\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART`（或 `/SILENT`）
  - Inno 标准 `/LOG=<文件>` 可记录安装日志。

### 3. 自包含 bundle 布局与模型查找

安装后的目录布局：

```text
<InstallDir>（即直接包含 Netmusic.vst3 文件夹的目录，默认如 C:\Program Files\Common Files\VST3\Netmusic）\
  Netmusic.vst3\
    Contents\
      x86_64-win\Netmusic.vst3
      x86_64-win\onnxruntime.dll
      Resources\beat_this_small0.onnx
      Resources\keynet.onnx
      Resources\licenses\...（8 个许可/来源文件）
  INSTALL.md
  unins000.exe          # Inno 自带卸载程序（另有 unins000.dat / unins000.msg）
```

- **不再有**并列的 `<InstallDir>\model\`，**不再有** `.netmusic-install.json` 或自研 `uninstall.exe` 副本；整个 `Netmusic.vst3` bundle 自包含，模型、运行库与许可都随 bundle 一起移动（回到 ADR 0008 / 0010 的原始位置）。
- `scripts/package-release.mjs` 的 `planInstallLayout` 恢复「模型资产映射到 `Netmusic.vst3/<bundleTarget>`」并强制校验模型 `bundleTarget` 必须是 `Contents/Resources/<文件名>`，运行时资产映射到 `Netmusic.vst3/<bundleTarget>`，许可走 `selectLicensesForAssets`，另渲染 `INSTALL.md`。
- 插件模型查找代码 `src/plugin/net/onnxrt.cpp` **未改**：`NETMUSIC_MODELS_DIR` 非空时独占只查该目录；未设时依次查 `<module>\..\..\..\model`、`<module>\model`、`<module>\..\Resources`、`<module>\models`（返回 `lexically_normal` 路径）。新安装版模型在 `Contents\Resources`，命中第 3 项 `<module>\..\Resources`；前两项旧 `model` 回退仅为兼容旧安装保留，不删除。
- 开发构建 `dist/Netmusic.vst3`、`build/models` 与 `build.mjs` 行为不变。

### 4. 打包脚本契约（`scripts/package-release.mjs`）

- 用法：`node scripts/package-release.mjs [--mode public|non-commercial-research] [--skip-build] [--self-test] [--release-notes] [--repo-root <dir>] [--manifest <file.json>] [--out-dir <dir>] [--stage-dir <dir>]`。
- `--skip-build` 跳过 `node scripts/build.mjs` 插件构建，**直接**用 `dist/` 已有产物调 `.toolchain/inno/ISCC.exe` 编译安装器（不再有「仍构建安装器 stub」这一步）。`NETMUSIC_TOOLCHAIN_DIR` 可指定 Inno 所在 toolchain 根。
- **移除** `--stub-exe`、`--skip-setup-build`，以及自研 `--pack` / `--verify` 容器与 `build/setup-stub.exe`；未知参数/旧参数中文报错并以非零退出。
- 正常流程：先清空 `build/release-staging` → `planPackage` 许可门禁（拒绝时不创建 `outDir` 产物、staging 清空删除）→ 未 `--skip-build` 时跑 `node scripts/build.mjs` → `planInstallLayout` / `assembleStaging` 按白名单暂存并核对 sha256/size → 读 `scripts/installer/netmusic.iss` 模板替换生成最终 `.iss` 与安装前说明 `info-before.txt`（UTF-8 BOM）放系统临时目录 → 调 `<toolchain>/inno/ISCC.exe` 编译（LZMA2 solid、`WizardStyle=modern`）出单文件 Inno 安装器 → 写 `<hash>  <setupName>\n` 的 `.sha256` → 跑 `verifyPackage` → `finally` 删除 staging 与临时 `.iss` 目录；失败删除本次产出的安装器与 `.sha256`；顺带删除遗留的 `build/setup-stub.exe`。
- 产物名不变：`dist/release/Netmusic-<版本>-win-x64-setup.exe`（research 模式为 `...-non-commercial-research-setup.exe`）与同名 `.sha256`。
- 安装器**不再宣称字节级确定性**（Inno 内嵌时间戳等），改为「每次打包输出同名 `.sha256` 供下载核对」。插件自身的 `VERSION` 单一来源与 COFF VERSIONINFO 不变；安装器的文件属性由 ISCC 的 `VersionInfoVersion/TextVersion/ProductVersion/ProductName/Company/Description` 指令写入，版本数值仍来自同一 `VERSION`。

### 5. 卸载、应用和功能与安全

- Inno 自动注册卸载项 `Uninstall\Netmusic.VST3.G1oow_is1`（管理员安装写 HKLM，当前用户安装写 HKCU），在 Windows「设置 → 应用 → 安装的应用」与控制面板可见并可卸载；也可直接运行 `<InstallDir>\unins000.exe`。
- 卸载只删安装写入的文件及由它创建且已清空的目录，**保留**用户放进安装目录的额外文件与非空目录；**不删** `%LOCALAPPDATA%\NetmusicVST`（含明文 Cookie 与缓存）。
- Inno 安装自带完整性/哈希校验；文件被 FL 占用时按 Inno 默认机制处理（`CloseApplications=yes`，文档建议安装前关闭 FL Studio）。
- 运行时数据目录硬规则不变：安装版（无论装到默认目录 `C:\Program Files\Common Files\VST3\Netmusic`、自定义目录还是免管理员目录）固定 `%LOCALAPPDATA%\NetmusicVST`（或 `NETMUSIC_DATA_DIR` 覆盖）；仅仓库 `dist\Netmusic.vst3` 开发构建用仓库 `.runtime/`；安装目录永不写 `config.json`/`cache`/`logs`。
- 许可门禁不变：`public` 拒绝任何非 `allowed` 资产；`non-commercial-research` 要求含受限资产，并在文件名、`INSTALL.md`、Release Notes、安装前 `InfoBeforeFile` 中带非商业提示并点名受限资产；`selectLicensesForAssets` 规则不变。
- 仍未做代码签名（SmartScreen 提示与 Inno/自研无关，需购买证书签名才消除），继续在文档与 Release Notes 披露并核对 `.sha256`；项目自身无 LICENSE 如实披露。

### 6. 自验策略（`verifyPackage` 在每次真实打包时执行）

`node scripts/package-release.mjs --self-test` 是**纯离线自测**（当前 80 条断言，不联网、不调 ISCC、不做真实安装），覆盖许可门禁、布局映射、黑名单加固、模板与 Inno 脚本生成（含默认安装目录末级为 `Netmusic` 与 `/DIR=` 不追加子目录）、CLI 参数解析等。端到端安装自验在每次正常执行 `package-release.mjs` 打包时自动跑 `verifyPackage`：

1. 核对 `.sha256` 与产物 PE 头；备份（若有）HKCU `Netmusic.VST3.G1oow_is1` 卸载注册键；
2. `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /CURRENTUSER /DIR=<中文+空格临时目录> /LOG=<日志>` 真实静默安装并断言退出码 0；
3. 断言 HKCU 卸载注册项存在且卸载命令指向该 `unins000.exe`（验证「应用和功能」集成）；
4. 安装文件集合与 `layout.paths` 完全相等 + 逐文件 sha256 核对；确认无顶层 `model\`、无 `.netmusic-install.json`、无旧自研 `uninstall.exe`；`Contents\Resources` 内模型哈希正确；文本无 Cookie 明文泄漏，`INSTALL.md` 必需文案齐全（research 模式另有横幅与受限资产点名）；
5. `probe` 冒烟（隔离 `NETMUSIC_DATA_DIR`，加载路径与 VERSIONINFO 版本断言，`probe` 前后安装树零改动）；
6. 祖先放 stray `AGENTS.md` 跑 `nettest paths` 验证 `mode=installed` 与默认 `%LOCALAPPDATA%\NetmusicVST`、`NETMUSIC_DATA_DIR` 覆盖；
7. `modelpath` 精确断言模型解析到 `<InstallDir>\Netmusic.vst3\Contents\Resources\<name>`，且 `NETMUSIC_MODELS_DIR` 指向空目录时 `found=false`；拷临时 `nettest-modeltest.exe` 到模块目录跑 `modelinstalltest --expect-model-dir <...\Contents\Resources> --analyze-dir <临时目录>` 断言 `modelinstalltest=ok`（内部断言 `bpmFromModel && keyFromModel` 且加载同目录 `onnxruntime.dll`），删临时 exe 后核对安装树无残留；
8. 覆盖安装：预放用户文件，二次静默安装后安装文件哈希与用户文件均保持；
9. 篡改字节副本安装：测试多个确定性偏移的篡改副本，每一个都必须非零退出且零安装文件残留，且卸载注册表不残留悬空键；任一篡改副本 `exit 0` 安装成功或进程启动失败（`spawnSync.error`）立即判自验失败；
10. 放用户额外文件后用 `<InstallDir>\unins000.exe /VERYSILENT ...` 卸载，断言安装文件全删、注册表卸载项清除、用户额外文件保留。

`finally` 只清理指向本次 `verifyRoot` 的测试卸载注册键并恢复先前备份，然后删除 `verifyRoot`。

### 7. 远端与本地边界

- 本地 `dev` 分支已完成上述实现与本地全链路验证：一次完整 `package-release.mjs` 退出码 0，`0.2.0` 安装器约 14.97 MB（14,967,460 字节），压缩率优于旧 XPRESS_HUFF 容器。
- **尚未 `git push`**：GitHub Actions 远端 Inno 打包链路还未在远端实跑；`v0.2.0` 远端流水线（run `53194520172`）跑的是 ADR 0012 的旧自研安装器，该历史事实保留不变。workflow 结构未改（bootstrap、打包参数、`*-setup.exe` 与 `.sha256` 检查完全兼容），本地按用户要求不跑 `editortest.exe`，CI `build.mjs --test` 仍包含它。

### 8. 修订（Issue #22）：默认安装目录末级改为 `Netmusic`

- 问题：默认安装目录末级是 `VST3`（`C:\Program Files\Common Files\VST3` / `%LOCALAPPDATA%\Programs\Common\VST3`），安装目录本身不带产品名，与其它厂商的 VST3 混在同一个目录里，卸载/清理时难以辨认归属。
- 决策：`scripts/installer/netmusic.iss` 的 `GetDefaultDirName` 改为 `ExpandConstant('{commoncf}\VST3\Netmusic')` 与 `ExpandConstant('{usercf}\VST3\Netmusic')`，即默认安装目录为 `C:\Program Files\Common Files\VST3\Netmusic` 与 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`。末级目录名即产品名 `Netmusic`，父目录仍是 FL Studio 默认扫描的标准 VST3 目录；bundle 仍是 `<InstallDir>\Netmusic.vst3\Contents\...`，安装布局、`planInstallLayout`、`FindModel` 的 `<module>\..\Resources` 全部不变。
- `/DIR=<目录>` 语义不变：显式传入时 `{app}` 就是该目录（直接放 `Netmusic.vst3`），**不再追加 `Netmusic` 子目录**；`DestDir` 仍是 `{app}` 或 `{app}\Netmusic.vst3\...`。
- `UsePreviousAppDir=yes` 不变：默认目录只对全新安装（或此前未记住安装目录）生效，升级已安装过的版本时 Inno Setup 沿用上次记住的安装目录，不强制搬迁老用户的安装。
- 自测收紧：`package-release.mjs --self-test` 从「包含 `C:\Program Files\Common Files\VST3` 子串」改为断言完整新默认路径（`…\VST3\Netmusic` 与 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`）、`GetDefaultDirName` 的两个 `ExpandConstant` 字面量精确匹配、默认目录末级恰为 `Netmusic`、所有 `DestDir` 仍为 `{app}` 或 `{app}\Netmusic.vst3\...`（`/DIR=` 不追加子目录）；`verifyPackage` 对 `INSTALL.md` 的必需文案同步改为新默认路径。

## 被否决的替代方案

- **NSIS 3**：官方提供 zip 便携包，解出到 `.toolchain` 最方便，在音频插件圈也常见；但默认向导 UI 较旧、要做出体面的中文现代界面需要额外脚本与插件定制，许可（zlib/libpng）与脚本可维护性都不如 Inno 的现成 `WizardStyle=modern`。作为次选未采用。
- **WiX / MSI**：标准事务回滚与企业部署（GPO）能力强，但面向单个 VST3 插件偏重；WiX v4/v5 还需要 .NET SDK 进 `.toolchain`，构建链膨胀；模型放在 bundle 内用 MSI 表达同样不自然，且卸载语义对「用户往安装目录放文件」的宽容度不如 Inno。未采用。
- **沿用 ADR 0012 的自研安装器**：被用户明确否决——界面与卸载方式不像常见安装器，且需要长期维护 3600+ 行 C++ 表单/容器/事务/清单卸载协议以及两套打包自验实现。
- **MSIX / Velopack 等现代打包器**：MSIX 的版本化安装目录（`WindowsApps\<name>_<version>`）会破坏 DAW 对 VST3 路径稳定的假设，且模型查找依赖的 `..\Resources` 相对路径失效；Velopack 等自动更新框架面向独立应用，会改写安装目录与启动入口，不适合被宿主直接加载的 VST3 插件。均未采用。
- **让安装器自动改写 FL Studio 注册表搜索路径**：沿用 ADR 0012 的否决理由（不代改宿主私有配置）；新方案下默认管理员目录位于 FL 标准扫描路径（`C:\Program Files\Common Files\VST3`）之下，需要手工添加的只剩自定义目录与免管理员目录。

## 后果

- 用户得到标准安装体验：简体中文向导、可在「安装的应用」卸载、默认装到 FL 默认扫描的标准 VST3 目录下的 `Netmusic` 子目录；安装目录可以是该默认目录、免管理员用户目录或任意自定义目录。
- 管理员模式默认目录（`C:\Program Files\Common Files\VST3\Netmusic`）会触发 UAC 提权；不想提权的用户可在模式对话框（或 `/CURRENTUSER`）选「仅当前用户」，落到 `%LOCALAPPDATA%\Programs\Common\VST3\Netmusic`。
- 安装器产物**不再字节确定性**（Inno 内嵌时间戳等）；每次打包输出同名 `.sha256` 供核对，不再宣称「两次打包 sha256 一致」。
- Inno Setup 编译器作为受 URL + sha256 pin 保护的 **repo-local 构建工具**引入（`.toolchain/inno`），不随发行包分发，ISL 语言文件同样仅构建期使用；bootstrap 首次安装 Inno 时会在系统里短暂运行一次其自带安装程序（`/CURRENTUSER` 解到暂存目录）并精确清理它留下的 HKCU 卸载键与卸载残留文件。
- 旧的并列 `model\` 安装若用户未卸载，仍可能被 `FindModel` 的兼容回退找到；建议通过系统「应用和功能」卸载旧版或手动清理旧安装目录，避免两份模型并存。
- 未签名的 SmartScreen 提示不变；项目自身无 LICENSE 与 MusicalKeyCNN 训练数据 caveat 的披露不变。
- 自研 `tools/setup/setup.cpp`、`scripts/build-setup.mjs`、`build/setup-stub.exe`、`--stub-exe`/`--pack`/`--verify`、`.netmusic-install.json` 与 `/UNINSTALL` 一律移除，不再维护第二套安装/打包实现；`version-resource.mjs` 文件与代码保留（插件仍用其生成 COFF VERSIONINFO，只是安装器不再用它）。

## 验证记录

- `node scripts/bootstrap-toolchain.mjs --self-test`：222 条断言通过（0 网络请求）；真实 bootstrap 已验证 Inno 便携解包、注册表精确清理与 `.netmusic-inno-pins.json` 落位。
- `node scripts/package-release.mjs --self-test`：80 条断言通过（纯离线）。
- `node scripts/package-release.mjs`：完整打包 + `verifyPackage` 端到端自验通过（退出码 0，`0.2.0` 安装器约 14.97 MB，`.sha256` 与实测一致），覆盖上文第 6 节的 10 项检查（含中文+空格目录静默安装、卸载注册项、模型精确解析到 `Contents\Resources`、真实模型推理、覆盖安装、篡改拒绝与卸载保留用户文件）；旧参数 `--stub-exe` 与非商业门禁（无受限资产时 `--mode non-commercial-research`）均实测非零拒绝且不产生多余产物。
- `node scripts/build.mjs --self-test`（87 断言）与 `node scripts/build.mjs` 增量构建：均通过；构建出的 `build\probe.exe`（输出 `[probe] SUCCESS`）与 `build\nettest.exe selftest`（输出 `selftest=ok`）在隔离 `NETMUSIC_DATA_DIR` 下退出码均为 0（仅编译、未运行 `editortest`）。
- `node scripts/check-release-workflow.mjs`（197 检查）与 `--self-test`（261 断言）：均通过（workflow 文件本身未改）。
- 本地按用户要求**不运行 `editortest.exe`**；CI `build.mjs --test` 仍保留 `editortest` 门禁。远端 GitHub Actions 的 Inno 打包链路尚未实跑（见第 7 节）。
- 第 8 节（Issue #22 默认目录末级 `Netmusic`）落地后复跑：`node scripts/package-release.mjs --self-test`（80 断言，退出码 0）、`node scripts/build.mjs --self-test`（87 断言，退出码 0）、`node scripts/check-release-workflow.mjs`（197 检查，退出码 0）、`node scripts/build.mjs`（退出码 0，`probe` 输出 `[probe] SUCCESS`、`nettest selftest` 输出 `selftest=ok`）、`node scripts/package-release.mjs --skip-build`（ISCC 编译 + `verifyPackage` 真实临时目录安装自验，退出码 0）；默认目录行为只做静态/精确断言验证，未在无 `/DIR=` 情况下真实运行安装器，也未运行 `editortest.exe`。
