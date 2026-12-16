# 运行时数据（缓存音频/配置/登录态）放仓库内 `.runtime/`，Cookie 明文保存

<!-- status: accepted -->

用户要求运行时数据也随仓库管理（便于直接查看/清理），因此插件不使用 `%LOCALAPPDATA%`：缓存音频、`config.json`、登录态全部落在仓库根的 `.runtime/`（`.runtime/` 写入 `.gitignore`，不入版本控制）。登录态（`MUSIC_U`）以明文写进 `config.json`——用户已知晓并接受「本机任何进程/备份可读」这一代价，换取可直接检查与手工编辑。设置页提供「清理缓存」按钮。

## 后果

- 插件必须能在运行时定位仓库根：以模块自身路径（`dist/<Name>.vst3/Contents/x86_64-win/<Name>.vst3`）向上回溯到含仓库标记（`AGENTS.md`）的目录，再取其下 `.runtime/`；找不到标记则回退到 `%LOCALAPPDATA%\NetmusicVST\` 并在界面提示。
- 仓库改名/移动路径、或把 `.vst3` 复制到别处，都会改变运行时数据位置（回退时数据不会跟随）。
- 「清理缓存」只删 `.runtime/cache/`，保留 `config.json`（含登录态与音质设置）。
- 后续若加扫码登录，短期 token 同样写入 `config.json`。
