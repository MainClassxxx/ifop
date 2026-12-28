# ifop_module 使用与维护文档

## 1. 项目定位

RV1126B 车载客流统计程序：**RS485 站点命令**驱动检测起停与 CAN 客流上报；**CAN 门态**仅用于 Web 显示；双路摄像头 + RKNN + ByteTrack 完成过线计数与截图。

默认无桌面，通过 WebSocket 控制台（`web/console.html`）观察状态与日志。

---

## 2. 整车业务流程

> **完整流程（上电 → 常规站 → 终点站换程 → 双报 CAN）见 [VEHICLE_FLOW.md](./VEHICLE_FLOW.md)。**  
> **运行状态心跳 CAN 见 [CAN_HEALTH.md](./CAN_HEALTH.md)。**

### 2.1 常规站间（巴士通）

```
到了 / 起点 (cmd02)  → 更新站序，开始前后路 RKNN 计数与截图
下一站 (cmd02)     → 停止计数，汇总本站上/下车，发 CAN（含 0 客流），重置计数器
```

- 每站 **「下一站」必发 CAN**，即使上下车均为 0。
- CAN 门开关 **不参与**计数起停。

### 2.2 常规站间（拓华）

```
cmd03 到站脉冲 (byte18=1, byte22≠1)  → 开始检测
下一 cmd03 到站                      → 先汇总上一站 CAN，再开始新站检测
```

- 无「下一站」帧；汇总时机为 **下一站到站**。
- 上一站零客流同样发送 CAN（强制汇总）。

### 2.3 新建趟次目录

- **巴士通**：站序 1「到了/起点」时 `beginTripSession`（本趟已存在且非终点站阶段则跳过）。
- **拓华**：站序 1 且 **上下行切换** 时建目录（见 `data/tuohua_trip_sxx.txt`）。
- 目录名：`data/images/Line{U|D}{yyMMddHHmm}/`。
- **首站下车**截图归档到 **上一趟**目录。

### 2.4 终点站换程

**巴士通 cmd11** / **拓华 cmd04**（Station_Num≠1）：

```
线路结束帧           → 立即重置为序 1 到站，换程计数（下→旧趟终点，上→新趟）
巴士通「下一站」     → 双报 CAN（先终点站下，再首站上）
拓华下一 cmd03 到站  → 双报 CAN，再进入该站检测
```

拓华 cmd04 线路结束逻辑与巴士通 cmd11 对齐；换程双报由 **下一 cmd03 到站** 触发（无「下一站」帧）。

### 2.5 T-Box 与 CAN 发送门控

| 条件 | 行为 |
|------|------|
| T-Box **离线**（超过 `max_gap_ms` 未收 `18FF0F0F`） | 本地记录 `deferred`/`skipped`，不发客流 CAN / OD；下行终点站文件保留，上线后补发。运行状态心跳 `18F72487` 仍发 |
| T-Box **在线**（已收到时间且两帧间隔 ≤ `max_gap_ms`） | 允许发客流 CAN 与 OD |

配置：`param/config.yaml` → `tbox.max_gap_ms`。

---

## 3. 主要模块

| 模块 | 职责 |
|------|------|
| `PassengerFlowController` | 薄编排 |
| `PassengerRs485Ingress` | RS485 → 状态机 |
| `PassengerCanIngress` | CAN 解析 → 状态机（门态 UI） |
| `PassengerVehicleStateMachine` | 行程/站点/换程/双报/汇总触发 |
| `PassengerCanProtocol` | CAN 收帧解析、站点汇总、OD 出站、运行状态心跳 |
| `SystemHealth` | CAN/485/摄像头打开标志（`18F72487`） |
| `PassengerVisionCoordinator` | RKNN + 摄像头 |
| `CameraTrackWorker` | 双路采集、推理、ByteTrack、计数、截图 |
| `AppConfig` | `param/config.yaml` 加载与持久化 |
| `TrafficDataStore` | 日志、截图、客流流水、过期清理 |
| `WebRemoteServer` | WebSocket 控制台 |

---

## 4. 运行参数配置（param/config.yaml）

路径：**`<app>/param/config.yaml`**。示例：**`param/config.yaml.example`**。首次启动若不存在会自动生成。

```yaml
general:
  data_retention_days: 3

device:
  rs485_device: ttyS7
  can_interface: can0
  camera_front: video11
  camera_rear: video14

rs485:
  baud_rate: 19200          # 9600 或 19200
  baud_locked: false        # 链路锁定后程序写 true
  protocol: tuohua          # tuohua 或 bastong

capture:
  fps: 15
  rear_camera_start_delay_ms: 2000

tbox:
  max_gap_ms: 5000

trip:
  terminal_next_stop_timeout_ms: 300000

inference:
  conf_threshold: 0.25
  frame_skip: 1
  warmup_ms: 800
  front_model: head_int8_front.rknn
  rear_model: head_int8_rear.rknn

web:
  port: 8081
  status_broadcast_interval_ms: 200

logging:
  can: true      # CAN RX/TX 日志（Web / data/logs/can_*.log）
  rs485: true    # RS485 原始/站点日志
  app: true      # 程序运行日志（AppLogger / app.log）
```

关闭某通道后对应 Web 面板与 `data/logs` 落盘均不再写入（`logging.app: false` 时仍保留 Fatal）。修改后需重启。

**环境变量覆盖：**

| 变量 | 说明 |
|------|------|
| `APP_CONFIG=/path/to/config.yaml` | 指定配置文件 |
| `TERMINAL_NEXTSTOP_TIMEOUT_MS` | 覆盖终点站超时（毫秒） |
| `OD_PP_BIN` | 指定 od_pp 可执行文件路径 |

修改 YAML 后 **重启程序** 生效。RS485 波特率/协议锁定后写回 `param/config.yaml`。

**计数几何**（Web 可调）保存在 **`param/count_geometry.yaml`**（示例 `param/count_geometry.yaml.example`）。

**RKNN 模型** 位于 **`model/`**（编译时从源码目录复制到 build 输出）。

**OD 后处理** 位于 **`od_pp/od_pp`**（编译时复制；可用 `OD_PP_BIN` 覆盖）。

---

## 5. 视频帧流水线

启动时按 `device.camera_front` / `camera_rear` 做 **子进程帧探测**（避免空节点污染 ISP）：前路先探，后路延迟 `rear_camera_start_delay_ms`（前路跳过时再多延迟 2s）；探测无有效帧则跳过该路、不建 worker。运行中打开失败或约 3s 内无有效帧则该路 worker 退出（无热插拔重试）。

双路采集目标帧率见 `[capture] fps`：

```
CameraTrackWorker ×2
  → 每路 RknnInferenceService + ByteTracker + PersonCounter
  → TrackOverlay 一次绘制
  → VideoOutputThread mailbox → Web JPEG 推流
```

---

## 6. 启动方式

```bash
cd build/rv1126b_all-Debug
sudo -E ./ifop_module
# 浏览器: web/console.html?host=<IP>&port=8081
```

无本地窗口，仅 Web JPEG 推流。

---

## 7. RS485 说明

| 波特率 | 协议 |
|--------|------|
| 19200 | 拓华（`7E A0`） |
| 9600 | 巴士通（`A5 5A`） |

配置优先读 `param/config.yaml` 的 `rs485` 段；未锁定前可自动 9600↔19200 探测。锁定后写入 YAML（`baud_locked: true`）。

联调帧与验收见 **[RS485_CAN_TEST.md](./RS485_CAN_TEST.md)**。

---

## 8. CAN 说明

- **RX**：T-Box 时间、车速、转向、档位、门态（`PassengerCanIngress`）。
- **TX**：站点汇总 `18F72187` / `18F72287`、OD 相关帧、运行状态心跳 `18F72487`（`PassengerCanProtocol`）。
- 客流汇总 / OD 发送前须 T-Box 在线（见 §2.5）；**心跳不受该门控**，见 [CAN_HEALTH.md](./CAN_HEALTH.md)。

---

## 9. 图片与数据

| 路径 | 说明 |
|------|------|
| `data/images/Line…/` | 趟次截图 |
| `data/inference/output/total_num.txt` | 车内累计人数 |
| `data/logs/app.log` | 运行日志 |
| `data/logs/station_flow_*.log` | 站点客流与 CAN 状态 |
| `data/logs/can_tx_*.log` / `rs485_*.log` | 原始通信日志 |
| `od_pp/od_results/` | OD 结果目录（与 od_pp 可执行文件同级） |

**截图规则**（RS485 计数会话激活期间）：

- 上车 (N) → 当前趟目录；终点站换程期间 → 预备 **新趟**目录（站序记 1）。
- 下车 (F) → 当前趟；首站 / 换程期间 → **上一趟**或旧趟目录。
- 命名：`{U|D}{站序3}_{N|F}{F|R}_{时间}_{ID}.jpg`

---

## 10. WebSocket 控制台

见 **[WEBSOCKET.md](./WEBSOCKET.md)**。端口与状态广播间隔见 `param/config.yaml` 的 `web` 段。

---

## 11. 构建

交叉编译前设置板端 sysroot（OpenCV、RKNN 头文件与链接路径）：

```bash
export OPENCV_SYSROOT=/opt/sysroot
/opt/rv1126b_debian11_qt5.15.8/host/bin/qmake ifop_module.pro
make -j$(nproc)
```

构建输出目录含可执行文件及 `param/`、`model/`、`od_pp/`、`web/`（含 `web/console.html`）。

RKNN 模型：`model/head_int8_front.rknn`、`head_int8_rear.rknn`。

---

## 12. 现场排查

| 现象 | 建议 |
|------|------|
| 无 RS485 站点日志 | 查 `/dev/ttyS7`、`param/config.yaml` 的 `rs485`、波特率锁定 |
| 无 CAN 汇总 | 查 T-Box 是否在线（`max_gap_ms` 内是否收到时间帧）；是否已发「下一站」/拓华下一 cmd03 |
| 零客流未发 CAN | 确认 T-Box 门控已就绪；日志应有「零客流，仍发送 CAN」 |
| 终点站未换程 | 需 cmd11/cmd01 + 到了 + 下一站；下行终点站还要等到上行第一站出站 |
| Web 无视频 | 浏览器订阅视频流；查 `[web] port` |
