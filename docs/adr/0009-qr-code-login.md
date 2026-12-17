# 扫码登录获取登录态（Cookie）

<!-- status: accepted -->

设置抽屉原先只支持手动粘贴 Cookie，需要用户从浏览器开发者工具里找 `MUSIC_U`，门槛高、易失效。现在新增「扫码登录」路径：插件内直接展示网易云音乐 App 可扫描的二维码，扫码确认后自动把响应 `Set-Cookie` 中的 `MUSIC_U` / `__csrf` 写入 `.runtime/config.json`（仍为明文，见 ADR 0003）。手动粘贴 Cookie 保留为备用/离线方式。

## 决策

- **接口：旧版明文 `/api/login/qrcode/*` 通道**（不是 weapi）：
  - `POST https://music.163.com/api/login/qrcode/unikey`，表单 `type=1` → `code=200` 时返回 `unikey`（UUID 形式）。
  - `POST https://music.163.com/api/login/qrcode/client/login`，表单 `key=<unikey>&type=1` → `800` 已过期、`801` 等待扫码、`802` 已扫码待确认、`803` 登录成功（Cookie 在响应头 `Set-Cookie`）。
  - **请求身份标识固定**：`Cookie: os=pc; appver=2.9.7`（不发送已保存的 `config.cookie` / `NMTID`），`User-Agent` 用 Chrome/125。
  - **为什么不用 weapi**：初版走 `/weapi/login/qrcode/*`（空 `csrf_token`），真机扫码后状态为 `801 → 802 → 8821`，确认瞬间被风控拦截、无法完成登录；社区对同类实现（`hxabcd/BetterPenNcm` #9 与真机复核）定位为 weapi 加密通道 + 空 `csrf_token` 触发 8821，改用明文 `/api/` + 旧 PC 客户端身份串后真机可走到 803。原生 weapi 请求还曾因携带 `os=pc` 在取 key 时返回 `-462`。
  - `8821` / `-462` 与其它非预期 code 都转成中文错误文案（`8821` 提示「网易云要求完成行为验证，请点击刷新二维码重试；或改用粘贴 Cookie」），界面显示为 `Error` 状态。
- **Cookie 提取**：`Http::Result` 新增 `rawHeaders`（`WINHTTP_QUERY_RAW_HEADERS_CRLF`），`Http::SetCookieValue()` 逐行解析 `Set-Cookie` 并取该行第一个 `<name>=<value>` 对（避免 `Expires` 里的逗号干扰）；`netease.cpp` 在 `803` 时取 `MUSIC_U` + `__csrf` 组装 `MUSIC_U=...; __csrf=...`，经 `Text::NormalizeCookie()` 归一化。响应体里的 `cookie` 字段作为兜底。Cookie 值不写入日志。
- **二维码生成**：仓库内自研 `src/plugin/net/qrcode.{h,cpp}`（字节模式、纠错等级 M、版本 5–8，最多 152 字节），不引入外部依赖、不调用联网图片服务。二维码内容为 `https://music.163.com/login?codekey=<unikey>`。实现包含 Reed-Solomon 纠错、8 种掩码的惩罚打分、对齐/时序/格式/版本信息、v8 双分组交织。
- **界面**：见 `docs/frontend-design.md` §4.6。设置抽屉 `01 登录态 Cookie` 标题行右侧新增次级按钮（`扫码登录` / `刷新二维码` / `获取中…`），下方按状态显示二维码（白底 + 4 模块静区 + `#0C0C0D` 深色模块，144 DIP 方框）与状态文案；状态为 Loading / Waiting(801) / Scanned(802) / Confirmed(803) / Expired(800) / Error。
  - QR 块会增减抽屉高度：每次状态变化与抽屉开关都先 `layoutDirty = true` → `EnsureLayout()` → `UpdateChildren()`，避免 D2D 色块与原生 `EDIT`/`ComboBox` 子窗口错位；关闭抽屉时同时重置 QR 状态并重算布局，重开不残留空档。
  - 原生子控件（Cookie `EDIT`、关闭态 `ComboBox`、URL `EDIT`）收到 `WM_MOUSEWHEEL` 且抽屉打开时转发给抽屉滚动（展开的 ComboBox 仍优先滚列表），修复「焦点在子控件时滚轮滚不动」。
- **线程与生命周期**：点击按钮启动后台线程 `qrThread`（先请求 unikey，再每 2 秒轮询 `client/login`，用 100 ms 切片睡眠以便及时退出）。结果经 `PostMessageW(kMsgQr)` 回 UI 线程，由 `qrToken` 丢弃过期消息；关闭抽屉、重试、销毁 UI 时取消并 join。确认成功（803）在 UI 线程写 `config.cookie`、保存 `config.json`、同步设置抽屉的 Cookie 编辑框与顶栏登录状态。`Expired` / `Confirmed` / `Error` 后轮询线程自行结束。
- **日志**：`event=qr-start`、`event=qr-key ok=1 version=<v> size=<n>` / `ok=0`、`event=qr-status code=<800|801|802|803|错误码>`（仅在 code 变化时记录，避免每 2 秒刷屏）、`event=qr-login ok=1` / `ok=0`、`event=qr-cancel`、`event=drawer-scroll y=<n> max=<n>`。**不记录 Cookie / MUSIC_U 值**。
- **测试**：`build\nettest.exe qrkey`（真实接口取 key）、`qrcheck <unikey>`（轮询，预期 `waiting`；不存在的 key 返回 `expired`）、`qr <text> [out.pgm]`（编码 + PGM 供外部解码器如 jsQR 校验）、`setcookie`（合成响应头解析回归）。`editortest` 新增 `kMsgQrTest`（`WM_APP+0x69`）钩子驱动等待/已扫码/过期/错误/确认场景，验证抽屉快照、二维码像素矩形（`event=qr-rect`）、原生子控件滚轮转发并随滚动移动、关闭重开后布局/快照与首次打开一致，并用假 Cookie 验证 `.runtime/config.json` 持久化与 Cookie 编辑框回填（测试后恢复 `config.json` 原内容）。

## 后果与已知局限

- 扫码确认需要真实手机操作，自动化测试只覆盖到「803 后处理」（用钩子注入 Cookie）；真实 803 的 Cookie 以 `Set-Cookie` 响应头为准，并保留 JSON `cookie` 字段兜底。若真机仍返回 `8821`，界面会提示完成行为验证并允许刷新二维码重试。
- 风控由网易云服务端按网络环境/会话指纹判定，插件只能按参考实现对齐通道、身份串与 UA 并给出明确提示，无法绕过。
- 登录态仍以明文保存在 `.runtime/config.json`（ADR 0003），扫码登录不改变该约定。
- 二维码在屏幕上按 144 DIP 方框渲染，v5 时每个模块约 3.2 DIP（100% 缩放）；小窗口/低缩放下建议调大窗口或缩放再扫。
