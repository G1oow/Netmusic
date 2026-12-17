# 扫码登录获取登录态（Cookie）

<!-- status: accepted -->

设置抽屉原先只支持手动粘贴 Cookie，需要用户从浏览器开发者工具里找 `MUSIC_U`，门槛高、易失效。现在新增「扫码登录」路径：插件内直接展示网易云音乐 App 可扫描的二维码，扫码确认后自动把响应 `Set-Cookie` 中的 `MUSIC_U` / `__csrf` 写入 `.runtime/config.json`（仍为明文，见 ADR 0003）。手动粘贴 Cookie 保留为备用/离线方式。

## 决策

- **接口**（沿用 `weapi.cpp` 的 weapi 加密）：
  - `POST https://music.163.com/weapi/login/qrcode/unikey`，JSON `{"type":1}` → `code=200` 时返回 `unikey`（UUID 形式）。
  - `POST https://music.163.com/weapi/login/qrcode/client/login`，JSON `{"key":"<unikey>","type":1}` → `800` 已过期、`801` 等待扫码、`802` 已扫码待确认、`803` 登录成功（Cookie 在响应头 `Set-Cookie`）。
  - **QR 请求不带任何 Cookie 请求头**：实测这两个接口只要带上桌面端标记 `Cookie: os=pc` 就稳定返回风控 `code=-462`（检测到网络环境存在风险）；不带 `Cookie` 头时返回 200（取到 `unikey`，轮询返回 `801`）。`netease.cpp` 的 `QrHeaders()` 因此不发送 `config.cookie`，也避免旧登录态干扰新登录。
  - `-462` 与其它非预期 code 转成中文错误文案（含风控提示），界面显示为 `Error` 状态，并提示可稍后重试或改用粘贴 Cookie。
- **Cookie 提取**：`Http::Result` 新增 `rawHeaders`（`WINHTTP_QUERY_RAW_HEADERS_CRLF`），`Http::SetCookieValue()` 逐行解析 `Set-Cookie` 并取该行第一个 `<name>=<value>` 对（避免 `Expires` 里的逗号干扰）；`netease.cpp` 在 `803` 时取 `MUSIC_U` + `__csrf` 组装 `MUSIC_U=...; __csrf=...`，经 `Text::NormalizeCookie()` 归一化。响应体里的 `cookie` 字段作为兜底。Cookie 值不写入日志。
- **二维码生成**：仓库内自研 `src/plugin/net/qrcode.{h,cpp}`（字节模式、纠错等级 M、版本 5–8，最多 152 字节），不引入外部依赖、不调用联网图片服务。二维码内容为 `https://music.163.com/login?codekey=<unikey>`。实现包含 Reed-Solomon 纠错、8 种掩码的惩罚打分、对齐/时序/格式/版本信息、v8 双分组交织。
- **界面**：见 `docs/frontend-design.md` §4.6。设置抽屉 `01 登录态 Cookie` 标题行右侧新增次级按钮（`扫码登录` / `刷新二维码` / `获取中…`），下方按状态显示二维码（白底 + 4 模块静区 + `#0C0C0D` 深色模块，144 DIP 方框）与状态文案；状态为 Loading / Waiting(801) / Scanned(802) / Confirmed(803) / Expired(800) / Error。
- **线程与生命周期**：点击按钮启动后台线程 `qrThread`（先请求 unikey，再每 2 秒轮询 `client/login`，用 100 ms 切片睡眠以便及时退出）。结果经 `PostMessageW(kMsgQr)` 回 UI 线程，由 `qrToken` 丢弃过期消息；关闭抽屉、重试、销毁 UI 时取消并 join。确认成功（803）在 UI 线程写 `config.cookie`、保存 `config.json`、同步设置抽屉的 Cookie 编辑框与顶栏登录状态。`Expired` / `Confirmed` / `Error` 后轮询线程自行结束。
- **日志**：`event=qr-start`、`event=qr-key ok=1 version=<v> size=<n>` / `ok=0`、`event=qr-status code=<800|801|802|803|错误码>`（仅在 code 变化时记录，避免每 2 秒刷屏）、`event=qr-login ok=1` / `ok=0`、`event=qr-cancel`。**不记录 Cookie / MUSIC_U 值**。
- **测试**：`build\nettest.exe qrkey`（真实接口取 key）、`qrcheck <unikey>`（轮询，预期 `waiting`；不存在的 key 返回 `expired`）、`qr <text> [out.pgm]`（编码 + PGM 供外部解码器如 jsQR 校验）、`setcookie`（合成响应头解析回归）。`editortest` 新增 `kMsgQrTest`（`WM_APP+0x69`）钩子驱动等待/已扫码/过期/错误/确认场景，验证抽屉快照、二维码像素矩形（`event=qr-rect`），并用假 Cookie 验证 `.runtime/config.json` 持久化与 Cookie 编辑框回填（测试后恢复 `config.json` 原内容）。

## 后果与已知局限

- 扫码确认需要真实手机操作，自动化测试只覆盖到「803 后处理」（用钩子注入 Cookie）；真实 803 的 Cookie 以 `Set-Cookie` 响应头为准，并保留 JSON `cookie` 字段兜底。
- 风控（-462）由网易云服务端按网络环境判定，插件只能明确提示，无法绕过。
- 登录态仍以明文保存在 `.runtime/config.json`（ADR 0003），扫码登录不改变该约定。
- 二维码在屏幕上按 144 DIP 方框渲染，v5 时每个模块约 3.2 DIP（100% 缩放）；小窗口/低缩放下建议调大窗口或缩放再扫。
