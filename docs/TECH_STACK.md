# ifop_module 主要技术

RV1126B 车载一体化客流主控：双路摄像头人头检测与过线计数，由 RS485 站点命令驱动起停，经 CAN 上报客流/OD，通过 WebSocket 远程观察与配置。无本地窗口。

---

## 运行环境

| 项 | 说明 |
|----|------|
| 芯片 | Rockchip RV1126B（ARM，NPU） |
| 系统 | Linux（Debian 11 或 Buildroot） |
| 语言 / 标准 | C++17 |
| 构建 | qmake + make，交叉编译依赖板端 sysroot |
| 入口 | `QGuiApplication` + `QT_QPA_PLATFORM=offscreen`（无桌面、不链 libGL） |
| 部署 | `scripts/deploy-service.sh`：复制到 `/opt/ifop_module`，systemd 或 BusyBox SysV 开机自启 |

---

## Qt 5.15

工程 `QT = core gui network serialport serialbus concurrent websockets`。

| 模块 | 用途 |
|------|------|
| Core | 线程、定时器、信号槽、文件 IO、YAML 扁平解析 |
| Gui | `QImage` 帧缓冲、叠加绘制、JPEG 编码（无 Widgets 窗口） |
| SerialPort | RS485 UART（自动探测 9600/19200） |
| SerialBus | SocketCAN 收发（`QCanBusDevice`） |
| WebSockets | 远程控制台（明文 `ws://`，无 HTTP/TLS） |
| Network / Concurrent | JSON、异步下载打包 |

业务按线程拆分：主线程编排；前后摄像头各一套捕获+推理；CAN RX/TX、RS485、日志/截图 IO、OD 扫描、WebSocket 各自独立。帧与 JPEG 用 mailbox（只保留最新），避免 1080p 队列堆积。

---

## 视觉与推理

```
V4L2 摄像头 → GStreamer → OpenCV BGR → RKNN YOLO → ByteTrack → 过线计数 → JPEG 推流 / 截图
```

| 技术 | 用途 |
|------|------|
| **GStreamer + V4L2** | `v4l2src` 采集 NV12 1920×1080@30，转 BGR，`appsink drop=true` 只留最新帧 |
| **OpenCV 4.6** | `VideoCapture(CAP_GSTREAMER)`、色彩转换、letterbox resize、ByteTrack 用矩阵运算 |
| **RKNN Runtime** | `librknnrt.so` + `rknn_api.h`，进程内 NPU 推理；前后路各一份模型上下文 |
| **YOLO INT8** | 支持 YOLO11（六输出 DFL）/ YOLOv5 / YOLOv8；letterbox + NMS |
| **ByteTrack + Kalman** | 多目标跟踪（XYAH 卡尔曼、IoU 关联），给轨迹稳定 ID |
| **过线计数** | 检测框中心水平线穿越；几何在 `param/count_geometry.yaml`（Web 可调） |

模型文件：`model/head_int8_front.rknn`、`head_int8_rear.rknn`。

---

## 车载总线

| 接口 | 技术 | 用途 |
|------|------|------|
| RS485 | Qt SerialPort，8N1 | 拓华 `7E A0…7F`（19200）或巴士通 `A5 5A`（9600）；到站/下一站/终点站驱动计数与 CAN 上报 |
| CAN | Linux SocketCAN + Qt SerialBus，默认 250 kbps | 收 T-Box 时钟/车速/档位/转向灯/门态；发站点客流汇总与 OD 扩展帧 |

整车逻辑在 `PassengerVehicleStateMachine`：行程、站点、换程双报、T-Box 时间门控。下行终点站客流先落盘，等上行第一站出站再发。门态只上 Web 显示，不参与计数起停。

---

## 远程控制台与数据

| 技术 | 用途 |
|------|------|
| WebSocket JSON | 状态、日志、计数框配置、按日期下载 |
| 静态 HTML/CSS/JS | `web/console.html`，浏览器直连 `ws://IP:8081` |
| JPEG | `QImageWriter` 编码后经 WS 推双路预览 |
| YAML | 自研轻量解析器：`param/config.yaml`、`count_geometry.yaml` |
| 本地文件 | 趟次目录、人头截图、日志、客流流水；按天数清理 |
| **od_pp** | 外部可执行文件（`QProcess`），对趟次截图做 OD 后处理，结果再经 CAN 上报 |
| zip / tar | Web 导出行程截图压缩包 |
| sysfs LED | 运行指示灯（启动常亮 → 就绪后闪烁） |

---

## 技术关系（简图）

```
                    ┌─────────────┐
   RS485 站点命令 ──┤ 整车状态机   ├── CAN 客流 / OD
                    └──────┬──────┘
                           │ 起停检测
              ┌────────────┴────────────┐
              │  前/后 CameraTrackWorker │
              │  GStreamer → RKNN → BT  │
              └────────────┬────────────┘
                           │ JPEG / 状态 / 日志
                    ┌──────┴──────┐
                    │ WebSocket   │──── 浏览器 console.html
                    └─────────────┘
```

更细的业务与协议见 [PROJECT_USAGE.md](PROJECT_USAGE.md)、[VEHICLE_FLOW.md](VEHICLE_FLOW.md)、[WEBSOCKET.md](WEBSOCKET.md)。
