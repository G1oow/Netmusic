# 运行时数据（缓存音频/配置/登录态）放仓库内 `.runtime/`，Cookie 明文保存

<!-- status: accepted (amended by 0011 for distributed/installed bundles; installation method updated by 0012 and 0013) -->

## 原始决策（#01）——历史脉络

用户要求运行时数据也随仓库管理（便于直接查看/清理），因此插件不使用 `%LOCALAPPDATA%`：缓存音频、`config.json`、登录态全部落在仓库根的 `.runtime/`（`.runtime/` 写入 `.gitignore`，不入版本控制）。登录态（`MUSIC_U`）以明文写进 `config.json`——用户已知晓并接受「本机任何进程/备份可读」这一代价，换取可直接检查与手工编辑。设置页提供「清理缓存」按钮。

当时的后果（保留作历史记录）：

- 插件必须能在运行时定位仓库根：以模块自身路径（`dist/<Name>.vst3/Contents/x86_64-win/<Name>.vst3`）向上回溯到含仓库标记（`AGENTS.md`）的目录，再取其下 `.runtime/`；找不到标记则回退到 `%LOCALAPPDATA%\NetmusicVST\` 并在界面提示。
- 仓库改名/移动路径、或把 `.vst3` 复制到别处，都会改变运行时数据位置（回退时数据不会跟随）。
- 「清理缓存」只删 `.runtime/cache/`，保留 `config.json`（含登录态与音质设置）。
- 后续若加扫码登录，短期 token 同样写入 `config.json`。

**已被取代的部分**：上面「以向上找到 `AGENTS.md` 为唯一判据、否则回退」的规则（#20 / ADR 0011 收紧）。它把「解压/复制到任意目录、恰好该目录上级有 stray `AGENTS.md`」的安装版误判成开发构建，会把 `config.json`、`cache/`、`logs/` 写进用户的解压目录或插件 bundle 旁边。原决策中「开发构建的数据放仓库 `.runtime/`、Cookie 明文、清理缓存只删 `cache/`」的目的保留不变，其余部分以下节为准。

## 修订（#20 / ADR 0011）：分场景数据目录规则

数据目录按下列优先级唯一确定（实现：`src/plugin/net/runtime.cpp` 的 `ModuleDir` / `RepoRootForModuleDir` / `LocalAppDataDir` / `DefaultDataDirForModuleDir` / `DataDir` / `IsFallback` / `DataDirWritable` / `CacheDir` / `ConfigPath`）：

| 优先级 | 条件 | 数据目录 | `IsFallback()` | `mode`（设置抽屉 / `nettest paths`） |
|---|---|---|---|---|
| 1 | 环境变量 `NETMUSIC_DATA_DIR` 非空 | 该目录原样使用（隔离测试与自定义；**生产同样生效，慎设**） | — | `override` |
| 2 | 模块（`Netmusic.vst3`）位于 `<repo>/dist/Netmusic.vst3/...`，且 `<repo>` 含 `AGENTS.md`（自模块目录向上最多 12 层） | `<repo>/.runtime` | `false` | `repo` |
| 3 | 其它一切情况：安装器安装到标准或自定义 VST3 目录、Release bundle 被复制到任意目录（含 `C:\Program Files\Common Files\VST3`、FL 自定义搜索路径），甚至某个上级目录碰巧有 stray `AGENTS.md` 但模块不在其 `dist/Netmusic.vst3/` 下 | `%LOCALAPPDATA%\NetmusicVST` | `true` | `installed` |

- 第 2 档的判据是**两个条件同时成立**：某个祖先目录有 `AGENTS.md`，且模块相对该祖先的路径以 `dist/netmusic.vst3/` 开头（大小写不敏感、统一 `/` 分隔）。非 repo 模式下 `repoRoot` 为空。
- `%LOCALAPPDATA%\NetmusicVST` 由 `SHGetKnownFolderPath(FOLDERID_LocalAppData)` 取得 LocalAppData 后拼 `NetmusicVST`；只有该调用极端失败时才退到 `./NetmusicVST`。
- **插件 bundle（安装目录）永不写入** `config.json` / `cache` / `logs`：数据目录只可能是 `.runtime`、`%LOCALAPPDATA%\NetmusicVST` 或 `NETMUSIC_DATA_DIR`，与模块所在目录无关。`package-release.mjs` 自验会断言安装后的目录在验证过程中不被写入任何额外文件（不含 `config.json`/`cache`/`logs`）。
- 目录内容与旧决策一致：`config.json`（字段 `cookie` / `quality`（`lossless`|`exhigh`|`standard`）/ `font` / `zoom`；**明文**保存 `MUSIC_U` / `__csrf`；JSON 损坏时备份 `config.json.corrupt-<timestamp>` 并提示，不静默丢登录态）、`cache/<songId>/<歌手 - 标题> [<档位>].<ext>`（档位标签 `lossless` / `320k` / `128k` / `<N>k` / `<ext>-<N>k`）与同目录 `<音频文件名>.meta.txt`、`<音频文件名>.analysis.txt`（`version=5` + 模型指纹，见 ADR 0010）、`logs/plugin.log`（编辑器诊断日志，追加写入）。
- **可写性检测**：`DataDirWritable()` 创建目录后写入并删除 `.netmusic-write-test-<pid>.tmp`，失败即认为不可写。
- **设置抽屉提示**（`04  运行时目录` 只读等宽框 + 下方 `rDataNote`/`dataDirNote` 提示行）：只读框显示当前数据目录；提示行按场景给出中文说明并在不可写时用 `Pal::Danger`：
  - 不可写：`目录不可写：登录态、缓存与日志可能无法保存`（`warn=1`）
  - `override`：`由 NETMUSIC_DATA_DIR 指定（测试/自定义）`
  - `installed`：`安装版默认数据目录（含明文登录态，请勿分享）`
  - `repo`：`开发构建：仓库 .runtime 目录`
  - 初始化时写诊断日志 `event=data-dir mode=<override|installed|repo> writable=<0|1> warn=<0|1> pathHex=<十六进制> noteHex=<十六进制>`（路径与提示以 UTF-8 hex 记录，不直接落明文路径）。
- **清理缓存边界不变**：「清理缓存」只删 `<DataDir>/cache`——删除前对 `<DataDir>` 与 `cache` 的父目录做路径归一化与大小写折叠比较（`PathKeyForCompare`），父目录不等于 `DataDir()` 即报「缓存目录路径异常」并拒绝删除；`config.json` 始终保留。
- **可观测与测试**：`nettest paths [--module-dir <dir>]` 以 `key=value` 多行输出 `moduleDir` / `repoRoot` / `fallback` / `mode` / `localAppData` / `defaultDataDir` / `dataDir` / `cacheDir` / `configPath`；`nettest selftest` 内含 `CmdDataDirTest` 覆盖「repo `dist` 构建 → `.runtime`」「stray `AGENTS.md` 的安装目录 → LocalAppData」「无标记目录 → LocalAppData」「仓库 `build/`（测试宿主自身）→ LocalAppData」「`NETMUSIC_DATA_DIR` 覆盖与恢复」；`package-release.mjs` 自验在安装的 VST3 目录祖先放 stray `AGENTS.md` 后跑 `nettest paths --module-dir <安装出的 binDir>`，断言 `fallback=true`、`mode=installed`、`repoRoot` 为空、默认数据目录是 `%LOCALAPPDATA%\NetmusicVST` 而不是安装目录，并验证 `NETMUSIC_DATA_DIR` 覆盖依然生效。

## 后果

- 开发构建（模块在 `<repo>/dist/Netmusic.vst3/` 下）数据仍在仓库 `.runtime/`（`/.runtime/` 已 gitignore）；仓库改名/移动仍会改变开发构建的数据位置。
- 安装版/分发版（安装到标准或自定义 VST3 目录、复制 bundle 到 VST3 目录、FL 自定义搜索路径）数据固定在 `%LOCALAPPDATA%\NetmusicVST`，不随安装位置或上级目录里的 `AGENTS.md` 变化；插件 bundle 目录保持纯净。
- 登录态在两种模式下都以明文保存，安全警告（不要分享数据目录 / `config.json`）不变；日志不记录 Cookie 值。
- 分发打包、许可门禁与版本源的完整决策见 ADR 0011。
