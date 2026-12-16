# Netmusic UI 桥协议（WebView2 ↔ 插件宿主）

页面通过 `window.chrome.webview.postMessage(object)` 发送 JSON 对象；
宿主通过 `ICoreWebView2::PostWebMessageAsJson` 回发，页面用
`window.chrome.webview.addEventListener('message', e => e.data)` 接收（`e.data` 已是对象）。

- 页面加载地址：`https://netmusic.local/index.html`（虚拟主机映射到 `<bundle>\Contents\Resources\ui`；开发时可用环境变量 `NETMUSIC_UI_DIR` 覆盖目录）。
- 宿主发来的消息都以 `type` 字段区分；请求/响应类消息带递增 `id`（页面自行生成），响应原样带回 `id`。
- 所有文本为 UTF-8 JSON 字符串；路径是 Windows 绝对路径。

## 握手与设置

| 方向 | 消息 | 说明 |
|---|---|---|
| 页面 → 宿主 | `{ "type": "ready" }` | 页面脚本就绪（DOM 可用）后发送。宿主立即回发 `settings`。 |
| 页面 → 宿主 | `{ "type": "layout", "payload": { "width": 784, "height": 561, "minWidth": 560, "minHeight": 460, "dpr": 1 } }` | 页面应用设置后以及窗口尺寸变化（150ms 防抖）时上报布局尺寸；宿主记录 `event=layout width=.. height=..`（`editortest` 据此验证真实页面已渲染），无需响应。 |
| 宿主 → 页面 | `{ "type": "settings", "payload": { ... } }` | 见下方 Settings 结构。 |
| 页面 → 宿主 | `{ "type": "settingsAck", "ok": true, "payload": { "quality": "<echo>", "font": "<echo>", "fontCount": <payload.fonts.length> } }` | 页面应用设置后回执；宿主据此确认 JS↔native 往返（并写入 `NETMUSIC_BRIDGE_LOG`）。`quality`、`font` 需与收到的 settings 一致。 |
| 页面 → 宿主 | `{ "type": "getSettings", "id": 1 }` | 主动拉取设置。响应：`{ "type": "settingsResult", "id": 1, "payload": Settings }`。 |
| 页面 → 宿主 | `{ "type": "saveSettings", "id": 2, "payload": { "cookie": "...", "quality": "lossless", "font": "" } }` | `quality` ∈ `lossless` \| `exhigh` \| `standard`；`cookie` 会被规范化（接受完整 Cookie、单个 `MUSIC_U=...` 或裸 token）。响应：`{ "type": "saveSettingsResult", "id": 2, "ok": true, "quality": "lossless", "font": "", "message"?: "..." }`。写入 `.runtime\config.json`。 |
| 页面 → 宿主 | `{ "type": "getFonts", "id": 3 }` | 响应：`{ "type": "fontsResult", "id": 3, "payload": { "fonts": ["Arial", ...] } }`（已排序去重）。 |
| 页面 → 宿主 | `{ "type": "clearCache", "id": 4 }` | 清空 `.runtime\cache`（不动 config）。响应：`{ "type": "clearCacheResult", "id": 4, "ok": true, "removedFiles": N }`；下载进行中时 `ok:false, removedFiles:0, message`。 |

### Settings 结构

```json
{
  "cookie": "MUSIC_U=...; __csrf=...",
  "quality": "lossless",
  "font": "",
  "fonts": ["Arial", "..."],
  "version": "0.1.0",
  "dataDir": "F:\\Work File\\Netmusic\\.runtime",
  "cacheDir": "F:\\Work File\\Netmusic\\.runtime\\cache"
}
```

## 解析与下载

| 方向 | 消息 | 说明 |
|---|---|---|
| 页面 → 宿主 | `{ "type": "resolve", "id": 10, "payload": { "text": "<分享文案/链接>" } }` | 启动后台线程执行 解析→详情→取地址→下载（命中缓存不重复下载）。同一时间只允许一个任务，否则立即返回 `ok:false, errorKind:"busy"`。 |
| 宿主 → 页面 | `{ "type": "fetchEvent", "id": 10, "event": "stage", "stage": "parse" \| "detail" \| "url" \| "download" }` | 阶段变化。 |
| 宿主 → 页面 | `{ "type": "fetchEvent", "id": 10, "event": "progress", "got": <字节>, "total": <字节或0> }` | 下载进度（按 1% 节流；`total` 可能为 0）。 |
| 宿主 → 页面 | `{ "type": "fetchResult", "id": 10, ... }` | 最终结果，结构见下。 |
| 页面 → 宿主 | `{ "type": "cancel" }` | 请求取消当前下载；结果以 `fetchResult` 的 `errorKind:"cancel"` 返回。 |

### fetchResult 结构

```json
{
  "type": "fetchResult",
  "id": 10,
  "ok": true,
  "errorKind": "",
  "message": "",
  "filePath": "F:\\Work File\\Netmusic\\.runtime\\cache\\1333340512\\Friday Night Plans - Meet us in the park we used to play.mp3",
  "fileSize": 7764525,
  "cached": false,
  "downgraded": true,
  "qualityNote": "已获取 320k MP3（未设置登录态，无损需黑胶 VIP） · 7.4 MB",
  "track": {
    "id": 1333340512,
    "title": "Meet us in the park we used to play.",
    "artists": ["Friday Night Plans"],
    "artistsText": "Friday Night Plans",
    "album": "LOCATION - Los Angeles",
    "coverUrl": "https://p3.music.126.net/....jpg",
    "durationMs": 194053,
    "fee": 8
  },
  "url": { "br": 320002, "type": "mp3", "size": 7764525 }
}
```

- 失败时 `ok:false`，`errorKind` ∈ `parse` \| `vip` \| `api` \| `network` \| `download` \| `cancel` \| `busy`，`message` 为中文提示（VIP 曲目未登录：`该曲目需要黑胶 VIP 登录态（code -110）。请在设置中粘贴包含 MUSIC_U 的 Cookie 后重试。`）。
- 成功时 `filePath` 是 `.runtime\cache\<songId>\<歌手 - 标题>.<ext>` 的绝对路径（保留网易云原格式 flac/mp3）。
- `qualityNote` 是可展示的音质说明（如 `已获取 320k MP3（未设置登录态，无损需黑胶 VIP） · 7.4 MB`、`已命中缓存 · …`、`已下载 · …`）。

## 拖拽

| 方向 | 消息 | 说明 |
|---|---|---|
| 页面 → 宿主 | `{ "type": "beginDrag", "id": 20, "payload": { "path": "<filePath>" } }` | 在拖拽区按下鼠标（`pointerdown`/`mousedown`）时发送；宿主校验路径位于 `.runtime\cache\` 内，随后在 UI 线程调用 OLE `DoDragDrop`（`CF_HDROP`），阻塞直到放下或取消。 |
| 宿主 → 页面 | `{ "type": "dragResult", "id": 20, "ok": true, "effect": 1, "message": "" }` | 拖拽结束（`effect` 为 `DROPEFFECT_*` 位掩码；取消时 `ok:false, message:"拖拽已取消"`）。页面无需等待该结果即可恢复 UI，最好在收到后解锁拖拽区。 |

`beginDrag` 校验失败（文件不存在 / 不在缓存目录）时同样返回 `dragResult`，`ok:false` 并附中文 `message`。
