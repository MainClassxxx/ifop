# WebSocket 远程控制台

本文档描述车载客流程序中 **WebSocket 远程控制台** 的实现与协议。程序**不提供 HTTP 服务**，状态、日志、视频、下载均通过 WebSocket 完成。前后门状态仅来自 CAN 接收解析，**不支持**网页或程序内模拟门开关。

## 1. 架构概览

```
┌─────────────────┐     vehicleStatusChanged      ┌──────────────────┐
│ Vehicle State   │ ─────────────────────────────►│                  │
│ Machine         │     webJpegReady              │  WebRemoteServer │
└─────────────────┘ ─────────────────────────────►│  (QWebSocketServer)
         ▲                                        │                  │
         │ bastongStationReceived                 └────────┬─────────┘
┌────────┴────────┐                                        │
│ Rs485Receiver   │                                        │ ws://IP:<web.port>
└─────────────────┘                                        ▼
┌─────────────────┐     appendCanLog                ┌──────────────┐
│ CanIoThread     │ ───────────────────────────────►│ web/console.html │
└─────────────────┘                                   │  (浏览器)    │
         ▲                                            └──────────────┘
         │ appendAppLog
┌────────┴────────┐
│ AppLogger /     │
│ m_main 日志转发 │
└─────────────────┘
```

| 组件 | 文件 | 职责 |
|------|------|------|
| 服务实现 | `websocketthread.h/.cpp` | WebSocket 监听、JSON 协议、视频编码、下载分片 |
| 浏览器客户端 | `web/linux/console.html`、`web/windows/console.html` | 连接 WS、渲染状态/日志/视频、发起同步与下载 |
| 下载辅助 | `websocketthread.h/.cpp` 中的 `WebDownloadHelper` | 按日期解析日志路径、打包行程截图 ZIP |
| 状态结构 | `config.h` | 站点、门、人数等 UI 状态 |
| 装配入口 | `appmain.cpp` 中的 `m_main` | 创建服务、连接信号、启动端口 |

## 2. 启动与配置

服务在 `m_main` 构造早期启动于独立线程，不等待 CAN、RS485、Flow 或模型初始化。端口与状态广播间隔来自 **`param/config.yaml`** 的 `web` 段：

```yaml
web:
  port: 8081
  status_broadcast_interval_ms: 200
```

```cpp
m_web->start(AppPaths::webSocketPort());  // 默认 8081
```

监听地址：`QHostAddress::Any`（IPv4/IPv6），模式：`QWebSocketServer::NonSecureMode`（明文 `ws://`，无 TLS）。

### 配置说明

| 项 | 默认值 | 说明 |
|------|--------|------|
| WebSocket 端口 | `8081` | `web.port`；也可用 `APP_CONFIG` 指定 YAML |
| 状态广播节流 | `200 ms` | `[web] statusBroadcastIntervalMs` |
| 双路 JPEG 宽度 | `320` | `appmain.cpp` 内 `webEncodeMaxWidth()` |
| 单路 JPEG 宽度 | `640` | 同上 |
| 双路帧率上限 | `15 fps` | 同上 |

完整运行参数见 **[PROJECT_USAGE.md](./PROJECT_USAGE.md)** §4。

### 启动示例

```bash
# 无头：8081 端口 WebSocket，仅 Web JPEG 推流
sudo -E ./ifop_module
```

启动成功后日志示例：

```text
[Web] WebSocket 服务: ws://<开发板IP>:8081/
[Web] 浏览器请打开项目中的 web/console.html，例如:
      file:///path/to/web/console.html?host=<开发板IP>&port=8081
```

## 3. 浏览器连接方式

**不能**在浏览器地址栏直接输入 `ws://` 打开页面。须用 HTML 页面内的 JavaScript 建立 WebSocket。

1. 打开 `web/console.html`（源码或 build 输出目录中的副本）。
2. URL 携带开发板 IP 与端口：

```text
file:///path/to/web/console.html?host=192.168.100.194&port=8081
```

连接地址：`ws://<host>:<port>/`

断线后 `web/console.html` 每 2 秒自动重连。

## 4. 消息类型总览

### 4.1 文本消息（JSON）

所有 JSON 消息均为 **Compact** 格式（无换行）。顶层字段 `type` 区分消息种类。

**服务端 → 客户端（推送）**

| type | 触发时机 | 说明 |
|------|----------|------|
| `snapshot` | 客户端连接 / 手动 refresh | 全量：status + logs + downloads |
| `status` | 车辆状态或上下车计数变化 | 仅 status 对象 |
| `log_append` | 新日志行 | 增量追加一条 |
| `download_start` | 下载开始 | 文件名、大小、分片数 |
| `download_chunk` | 下载进行中 | Base64 数据块 |
| `download_end` | 下载结束 | 成功或错误 |
| `control_result` | 客户端 control 请求的响应 | 仅单播给请求方 |

**客户端 → 服务端（请求）**

| type | 字段 | 说明 |
|------|------|------|
| `refresh` | — | 请求 snapshot |
| `control` | `action` | 执行控制动作 |
| `download` | `kind`, `date` | 请求文件下载 |
| `subscribe_video` | `front`, `rear` | 订阅前/后路视频 |

### 4.2 二进制消息（视频）

格式：`[1 字节角色][JPEG 数据]`

| 角色字节 | 含义 |
|----------|------|
| `0x00` | 前路摄像头 |
| `0x01` | 后路摄像头 |

JPEG 由 `QImageWriter` 编码，默认最大宽 640、质量 70。仅推送给已订阅对应路的客户端。

## 5. status 对象字段

`statusObject()` 由 `VehicleUiStatus` 与实时计数拼装，字段如下：

| 字段 | 类型 | 说明 |
|------|------|------|
| `ok` | bool | 固定 `true` |
| `time` | string | ISO 8601 当前时间 |
| `stationKnown` | bool | 是否已收到站点信息 |
| `station` | int | 站序 `zdxh` |
| `stationName` | string | 站名（若有） |
| `announcement` | string | 播报摘要，如「到站 序 2」 |
| `broadcastKind` | string | `arriving` / `next_stop` / `origin` / `terminal` / `unknown` |
| `rs485Protocol` | string | 当前 RS485 协议显示名，如「拓华 RS485」或「巴士通 RS485」；随波特率锁定后持久化，详见 [RS485 联调手册](./RS485_CAN_TEST.md) |
| `direction` | string | `上行` / `下行` / `等待` |
| `arriving` | bool | 是否处于到站状态 |
| `terminal` | bool | 是否终点站待处理 |
| `frontDoor` / `rearDoor` | string | `开启` / `关闭`（中文）；来自 CAN3 **IS** `0x180AEF28` |
| `frontDoorOpen` / `rearDoorOpen` | bool | 门状态布尔值；byte0 位域解析，见 [RS485/CAN 手册](./RS485_CAN_TEST.md) §4.2 |
| `totalPassengers` | int | 车内总人数 |
| `frontUp` / `frontDown` | int | 前路本站上/下车计数 |
| `rearUp` / `rearDown` | int | 后路本站上/下车计数 |
| `videoEnabled` | bool | 服务端是否开启视频功能 |
| `canSpeedKnown` | bool | 是否已收到 TCO1 车速 |
| `vehicleSpeedKmh` | number | 车速（km/h） |
| `turnLeft` / `turnRight` | bool | 左/右转向标志（IPK_switch） |
| `gearKnown` | bool | 是否已收到 DISPLAY 档位 |
| `gearRaw` | int | 档位原始 byte0 |
| `gearText` | string | 档位文本（P/R/N/D/M） |
| `canTimeKnown` | bool | 是否已收到 T_Box_Time |
| `canTimeText` | string | T-Box 时间，如 `2025-06-24 12:30:45` |
| `tripPhase` | string | 线路行程：`waiting` / `running` / `terminal` |
| `tripPhaseText` | string | 中文：`等待发车` / `运行中` / `已到终点` |
| `tripFolder` | string | 当前趟次目录名，如 `LineU2506241350` |

## 6. logs 对象

服务端内存中维护三路日志，每路最多 **300 行**（`kMaxLines`），超出删最旧行。

| channel（log_append） | 来源 |
|-----------------------|------|
| `app` | `PassengerFlowController::logMessage`、`AppLogger` |
| `can` | `CanIoThread::logMessage` |
| `rs485` | `Rs485Receiver::trafficLog`（RX hex） |

`snapshot.logs` 结构：

```json
{
  "ok": true,
  "app": ["...", "..."],
  "can": ["...", "..."],
  "rs485": ["...", "..."]
}
```

`log_append` 示例：

```json
{"type":"log_append","channel":"rs485","line":"[RX] 7E FF 01 ..."}
```

## 7. 下载协议

### 7.1 请求

```json
{"type":"download","kind":"rs485","date":"2026-06-26"}
```

| kind | 内容 |
|------|------|
| `app` | 按日过滤的运行日志 |
| `rs485` | 当日 RS485 原始日志 |
| `can` | 当日 CAN 日志 |
| `images` | 当日行程截图 ZIP |

`date` 格式：`YYYY-MM-DD`；省略时使用当天。

### 7.2 响应流程

1. **download_start** — 元数据

```json
{
  "type": "download_start",
  "ok": true,
  "filename": "rs485-2026-06-26.log",
  "contentType": "text/plain",
  "size": 123456,
  "totalChunks": 3
}
```

2. **download_chunk** — 分片（每片最大 48000 字节，Base64 编码）

```json
{"type":"download_chunk","index":0,"data":"<base64>"}
```

3. **download_end** — 结束

```json
{"type":"download_end","ok":true,"filename":"rs485-2026-06-26.log"}
```

失败时 `download_end` 含 `"ok": false` 与 `"error"` 说明。

`snapshot.downloads` 提供可选日期列表：

```json
{
  "ok": true,
  "dates": ["2026-06-24", "2026-06-25", "2026-06-26"],
  "retentionDays": 3,
  "today": "2026-06-26"
}
```

## 8. 客户端动作

客户端发送：

```json
{"type":"control","action":"refresh"}
```

服务端回复：

```json
{"type":"control_result","ok":true}
```

| action | 行为 |
|--------|------|
| `refresh` | 刷新业务状态并向所有客户端广播 snapshot |
| `clear_logs` | 清空服务端三路日志缓存并广播 snapshot |

> 门状态不可通过 WebSocket 下发；仅显示整车 CAN **IS** 帧解析结果。

## 9. 视频订阅

连接时若 `videoEnabled` 为 true，客户端默认订阅前、后路。

显式订阅：

```json
{"type":"subscribe_video","front":true,"rear":false}
```

服务端更新该连接的 `subscribeFront` / `subscribeRear` 标志；若已有缓存 JPEG，立即补发一帧。

视频来源：前后路 `CameraTrackWorker::laneFrameReady`（`SharedFrame` 共享帧）→
`VideoOutputWorker::webJpegReady` → `WebRemoteServer::postWebJpeg`。

`encodeJpegForWeb()` 在服务端单独缩放/压缩后再推送；无本地窗口，画面只走 Web JPEG。

优化：若无任何客户端订阅某路，跳过 JPEG 编码以降低 CPU 占用。

## 10. 连接生命周期

```
客户端 TCP 连接
    → onWebSocketConnected()
    → 加入 m_wsClients，默认视频订阅
    → sendSnapshot() 单播全量状态
    → 若有缓存 JPEG，单播最新视频帧

运行中
    → 状态变化：broadcastStatus() 广播所有客户端
    → 新日志：broadcastLogAppend() 广播
    → 视频帧：broadcastVideoFrame() 广播给订阅者
    → 文本请求：onWebSocketTextMessageReceived() 单播响应

断开
    → onWebSocketDisconnected()
    → 从 m_wsClients 移除，socket deleteLater()
```

多客户端互不影响；日志与状态为**广播**，下载与 control 结果为**单播**。

## 11. 信号连接（`appmain.cpp` 中的 `m_main`）

| 信号源 | 槽 |
|--------|-----|
| `PassengerVehicleStateMachine::vehicleStatusChanged` | `WebRemoteServer::setVehicleStatus` |
| `VideoOutputWorker::webJpegReady` | `WebRemoteServer::postWebJpeg` |
| `PassengerFlowController::logMessage` | `WebRemoteServer::appendAppLog` |
| `AppLogger::lineAppended` | `WebRemoteServer::appendAppLog` |
| `CanIoThread::logMessage` | `WebRemoteServer::appendCanLog` |
| `Rs485Receiver::trafficLog` | lambda → `appendRs485Log` |

`setFlowController()` 还会连接 `vehicleStatusChanged` 并在绑定时调用 `refreshVehicleStatusUi()` 推送初始状态。

## 12. 协议示例

### 连接后收到的 snapshot（节选）

```json
{
  "type": "snapshot",
  "videoEnabled": true,
  "status": {
    "ok": true,
    "time": "2026-06-26T15:30:00",
    "stationKnown": true,
    "station": 2,
    "announcement": "到站 序 2",
    "rs485Protocol": "拓华 RS485",
    "direction": "下行",
    "arriving": true,
    "frontDoor": "关闭",
    "rearDoor": "关闭",
    "totalPassengers": 12,
    "frontUp": 1,
    "frontDown": 0,
    "rearUp": 0,
    "rearDown": 1,
    "videoEnabled": true
  },
  "logs": { "ok": true, "app": [], "can": [], "rs485": [] },
  "downloads": { "ok": true, "dates": ["2026-06-26"], "retentionDays": 3, "today": "2026-06-26" }
}
```

### 手动刷新

客户端 → `{"type":"refresh"}`  
服务端 → 单播完整 `snapshot`（同连接时格式）

## 13. 安全说明

- 明文 WebSocket，无认证；仅限可信局域网使用。
- 门状态仅接收整车 CAN，WebSocket **不会**向 CAN 发送门开关帧。
- 生产环境建议防火墙限制 WebSocket 端口（默认 8081，见 `param/config.yaml`）访问范围。

## 14. 相关文件

| 路径 | 说明 |
|------|------|
| `appmain.h/.cpp` | WebSocket 服务、下载辅助、线程与启动装配 |
| `web/console.html` | 官方浏览器控制台 |
| `config.h` | 状态 DTO |
| `docs/PROJECT_USAGE.md` §10 | 快速使用说明 |
