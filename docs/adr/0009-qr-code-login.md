# 扫码登录获取登录态（Cookie）

<!-- status: accepted -->

设置抽屉原先只支持手动粘贴 Cookie，需要用户从浏览器开发者工具里找 `MUSIC_U`，门槛高、易失效。现在新增「扫码登录」路径：插件内直接展示网易云音乐 App 可扫描的二维码，扫码确认后自动把响应 `Set-Cookie` 中的 `MUSIC_U` / `__csrf` 写入 `.runtime/config.json`（仍为明文，见 ADR 0003）。手动粘贴 Cookie 保留为备用/离线方式。

## 决策

- **接口：旧版明文 `/api/login/qrcode/*` 通道**（不是 weapi）：
  - `POST https://music.163.com/api/login/qrcode/unikey`，表单 `type=1` → `code=200` 时返回 `unikey`（UUID 形式）。
  - `POST https://music.163.com/api/login/qrcode/client/login`，表单 `key=<unikey>&type=1` → `800` 已过期、`801` 等待扫码、`802` 已扫码待确认、`803` 登录成功（Cookie 在响应头 `Set-Cookie`）。
  - **请求身份标识固定**：`Cookie: os=pc; appver=2.9.7`（不发送已保存的 `config.cookie` / `NMTID`），`User-Agent` 用 Chrome/125。
  - **为什么不用 weapi**：初版走 `/weapi/login/qrcode/*`（空 `csrf_token`），真机扫码后状态为 `801 → 802 → 8821`，确认瞬间被风控拦截、无法完成登录；社区对同类实现（`hxabcd/BetterPenNcm` #9）定位为 weapi 加密通道 + 空 `csrf_token` 易触发 8821，故改用明文 `/api/` + 旧客户端身份串。**实测记录**：改用明文通道后，部分网络/会话环境真机可从 `802` 走到 `803` 拿到 `MUSIC_U`；但风控按网络环境与会话指纹动态判定，部分网络环境在 `802` 手机确认后仍返回 `8821`（或取 key 阶段直接返回 `8821`），因此不能保证「改明文通道后真机必到 803」。原生 weapi 请求还曾因携带 `os=pc` 在取 key 时返回 `-462`。
  - `8821` / `-462` 与其它非预期 code 都转成中文错误文案；`FetchQrKey` / `CheckQrLogin` 除 HTTP 200 JSON `code` 外，也会在 HTTP 非 200（非取消）时尝试解析 body JSON 中的 `code`/`message`，识别 `8821` 与 `-462` 风控码。遇到 `8821` 或 `-462`（含取 key 失败与轮询阶段）时界面进入终态 `Error` 并置风控标记（`qrRiskControl`）：`8821` 标题为「触发风控验证（8821）」、`-462` 标题为「触发风控拦截（-462）」，均显示「改用粘贴 Cookie」按钮，用户可点击「刷新二维码」重试或点击降级入口粘贴 Cookie。
- **Cookie 提取**：`Http::Result` 新增 `rawHeaders`（`WINHTTP_QUERY_RAW_HEADERS_CRLF`），`Http::SetCookieValue()` 逐行解析 `Set-Cookie` 并取该行第一个 `<name>=<value>` 对（避免 `Expires` 里的逗号干扰）；`netease.cpp` 在 `803` 时取 `MUSIC_U` + `__csrf` 组装 `MUSIC_U=...; __csrf=...`，经 `Text::NormalizeCookie()` 归一化。响应体里的 `cookie` 字段作为兜底。Cookie 值不写入日志。
- **二维码生成**：仓库内自研 `src/plugin/net/qrcode.{h,cpp}`（字节模式、纠错等级 M、版本 5–8，最多 152 字节），不引入外部依赖、不调用联网图片服务。二维码内容为 `https://music.163.com/login?codekey=<unikey>`。实现包含 Reed-Solomon 纠错、8 种掩码的惩罚打分、对齐/时序/格式/版本信息、v8 双分组交织。
- **界面**：见 `docs/frontend-design.md` §4.6。设置抽屉 `01 登录态 Cookie` 标题行右侧新增次级按钮（`扫码登录` / `刷新二维码` / `获取中…`），下方按状态显示二维码（白底 + 4 模块静区 + `#0C0C0D` 深色模块，144 DIP 方框）与状态文案；状态为 Loading / Waiting(801) / Scanned(802) / Confirmed(803) / Expired(800) / Error。
  - 风控错误态（`Error` 且 `qrRiskControl`）在状态文案正下方绘制「改用粘贴 Cookie」按钮（`WQrCookieGuide` / `rQrCookieBtn`，高 30 DIP，仅在该风控态出现）；进入风控态完成布局重算后按 `rQrCookieBtn` 基准位置计算 `drawerScroll`（夹在 `[0, drawerScrollMax]`），使按钮完整落入抽屉可视区 `[header.bottom, H]`（小高度/高缩放下自动下滚露出按钮，常规高度仍为 0）。绘制按 `bodyClip`（`top=48`、`bottom=H`）裁剪；抽屉内所有次级按钮（保存/清缓存/扫码/引导）的命中测试统一要求点击坐标在 `[header.bottom, H]` 内且按钮可见矩形完整位于该区间内（与实际裁剪一致，部分被裁或落在窗口外的按钮不可点）。点击引导按钮调用 `FocusCookieFromGuide()`：滚动到 Cookie 输入框完整可见的位置并 `SetFocus(editCookie)`，记日志 `event=qr-cookie-guide focus=<0|1> visible=<0|1> scroll=<dip>`。
  - QR 块会增减抽屉高度：每次状态变化与抽屉开关都先 `layoutDirty = true` → `EnsureLayout()` → `UpdateChildren()`，避免 D2D 色块与原生 `EDIT`/`ComboBox` 子窗口错位；关闭抽屉时同时重置 QR 状态并重算布局，重开不残留空档。
  - 原生子控件（Cookie `EDIT`、关闭态 `ComboBox`、URL `EDIT`）收到 `WM_MOUSEWHEEL` 且抽屉打开时转发给抽屉滚动（展开的 ComboBox 仍优先滚列表），修复「焦点在子控件时滚轮滚不动」。
- **线程与生命周期**：点击按钮启动后台线程（先请求 unikey，成功后再每 2 秒轮询 `client/login`，轮询间隔经 `ctx->cancel.WaitCancelled(2000)` 可取消睡眠）。结果推入当前共享 `QrContext::pending` 队列并 `PostMessageW(hwnd, kMsgQr, 0, 0)` 唤醒 UI 线程，由 `DrainQrPending` 取出队列交给 `OnQrMessage`。关闭抽屉、重试、销毁 UI 均取消 `ctx->cancel` 并递增 `qrToken`：关闭与重试走 `StopQrThread(false)` 不在 UI 线程阻塞 join（已完成则 join，未结束则 detach，worker 只访问共享 `QrContext` 与原始 HWND 而不触碰 `Impl`）；销毁 `ShutdownCore` 调 `StopQrThread(true)` 有界等待 `1500 ms` 后未结束才 detach。`Expired` / `Confirmed` / `Error`（含二维码编码失败主动取消）后轮询线程均自行结束。确认成功（803）在 UI 线程校验非空 `MUSIC_U` 后写 `config.cookie`、保存 `config.json`、同步 Cookie 编辑框与顶栏登录状态。
- **日志**：`event=qr-start`、`event=qr-key ok=1 version=<v> size=<n>` / `ok=0 error=<err>` / `ok=0 risk=1 code=<code>`、`event=qr-status code=<800|801|802|803|错误码>`（仅在 code 变化时记录，避免每 2 秒刷屏）、`event=qr-login ok=1` / `ok=0`、`event=qr-error code=<code> detail=<错误文案>`（风控时为 `event=qr-error risk=1 code=<code>`，同一轮终态错误去重）、`event=qr-cookie-guide`、`event=qr-cancel`、`event=drawer-scroll y=<n> max=<n>`。**不记录 Cookie / MUSIC_U 值**。
- **状态转换与测试**：扫码状态变化统一经 UI 线程 `OnQrMessage`（真实轮询 `DrainQrPending` 与已注册 `kMsgQr` 负载同一入口）处理，统一执行 `qrToken` 代际令牌丢弃（拒绝 `token==0`、非当前代际、`Idle` 或终态 `Confirmed`/`Error` 后或抽屉关闭后的同代际消息）、取消检查、`layoutDirty → EnsureLayout → UpdateChildren` 与日志去重。去重粒度：`qr-status` 按 code 变化去重；终态 `Error` 一旦进入即拒绝本代际后续消息，因此 `qr-error` 与 `qr-login`（803 成功进入 `Confirmed`，803 缺有效 `MUSIC_U` 或落盘失败进入 `Error`）每代际至多记录一次；Key 阶段每代际只产生一条 Key 结果。二维码 URL 超 152 字节编码失败也进入 `Error` 终态并取消当前 worker（停止轮询）。`editortest` 已彻底移除 `kMsgQrTest`（`WM_APP+0x69`）、`kMsgQrStart`（`WM_APP+0x6B`）、`kMsgPreviewTrack`（`WM_APP+0x63`）与 `kMsgBeatTest`（`WM_APP+0x67`）分支及 `ApplyQrTestHook`，保留 T13 的 TestMode 门控 `kMsgQueueBeatResultTest`（`WM_APP+0x7E`）：它不注入曲目/音频路径、不写 Cookie 或文件，仅向当前 `beatToken` 队列投递一条 `bpm=97.5` 的 Analysis worker 消息用于 T13 `setState` 队列排序竞态测试（经评审确认不属于 T14 点名的四类假 Cookie/曲目/节拍路径注入后门，生产非测试门控下返回 0 且不产生日志）。扫码测试改为**真实鼠标点击**抽屉「扫码登录 / 刷新二维码」与「改用粘贴 Cookie」按钮驱动本地回环 HTTP 脚本化序列（含 HTTP 200 业务码与 HTTP 非 200 携带 8821/-462 JSON body），验证 803 写盘/回填/顶栏更新且全日志不含 Cookie 明文或 hex、8821 引导按钮点击聚焦与可视位置（含 `560×460 @150%` 小高度高缩放）、超长 unikey 编码失败终态不被后续 801 覆盖、`800` 过期与刷新重取、连续刷新两次并立即关闭重开只生效最新代际且无残留空隙，并检查已删消息 ID 在测试模式下也不改变曲目/QR/页面状态与磁盘配置、扫描插件二进制不含假 Cookie 与旧预览/节拍曲目字符串。

## 后果与已知局限

- 扫码确认依赖网易云风控判定，真实手机扫码在部分网络环境可走到 `803`，也可能在确认后返回 `8821`。自动化测试通过本地回环 HTTP 脚本化轮询响应覆盖完整 `801 → 802 → 803`（含多行 `Set-Cookie` 解析）、`801 → 802 → 8821` 降级引导与 `800` 过期重取，不再依赖写假 Cookie 的测试后门；真实 803 的 Cookie 以 `Set-Cookie` 响应头为准，并保留 JSON `cookie` 字段兜底。若真机返回 `8821`，用户可按界面提示点击「刷新二维码」重试，或点击「改用粘贴 Cookie」聚焦输入框手动粘贴。
- 风控由网易云服务端按网络环境/会话指纹判定，插件只能按参考实现对齐通道、身份串与 UA 并给出明确提示，无法绕过。
- 登录态仍以明文保存在 `.runtime/config.json`（ADR 0003），扫码登录不改变该约定。
- 二维码在屏幕上按 144 DIP 方框渲染，v5 时每个模块约 3.2 DIP（100% 缩放）；小窗口/低缩放下建议调大窗口或缩放再扫。
