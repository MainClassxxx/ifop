# ifop_module

RV1126B 端 **一体化客流主控程序**：**RS485 驱动计数与上报**、**CAN 入出站**、**RKNN 进程内推理**、**双路摄像头** 与 **WebSocket 远程控制台**。

---

## 架构

| 能力 | 实现 |
|------|------|
| RS485 | 拓华 `7E A0…7F`（19200）或巴士通 `A5 5A`（9600）；**驱动检测起停与客流 CAN 触发** |
| 整车状态 | `PassengerVehicleStateMachine`：行程/站点/换程/汇总 |
| CAN 入 | `PassengerCanIngress`：T-Box 时钟/车速/档位/转向灯/门态（**门态仅 Web 显示**） |
| CAN 出 | `PassengerCanProtocol`：站点客流汇总、OD 上报、运行状态心跳 `18F72487` |
| 配置 | `AppConfig` → `param/config.yaml` |
| 视觉 | `PassengerVisionCoordinator` + 前/后两个 `CameraTrackWorker` |
| 线程与服务 | `appmain.h/.cpp`：启动、双摄像头、CAN RX/TX、RS485 RX、日志/数据 IO、OD、WebSocket |
| 远程 | `WebRemoteServer` + `web/console.html`（端口见配置） |

---

## 目录与模块

```
ifop_module/
├── param/config.yaml.example      # 运行参数示例
├── param/count_geometry.yaml.example
├── model/head_int8_*.rknn         # RKNN 模型（编译时复制到 build 目录）
├── od_pp/od_pp                    # OD 后处理（编译时复制）
├── web/console.html               # WebSocket 远程控制台
├── appconfig.* / yamlparam.*      # 统一运行参数
├── appmain.h/.cpp              # 主入口及采集/CAN/RS485/IO/OD/WebSocket 线程与服务
├── passengerflowcontroller.*      # 薄编排
├── passengeringress.*             # RS485/CAN 协议入站
├── passengervehiclestatemachine.* # 整车状态机
├── passengercanprotocol.*         # CAN 协议与客流/OD 出站
├── passengervisioncoordinator.*   # RKNN + 摄像头
├── videooutputthread.*            # Web JPEG 推流
├── trafficdatastore.*             # 日志/截图/客流流水
└── docs/                          # 使用与联调文档
```

`appmain.cpp` 中主线程负责 Qt 事件循环与业务编排；前后摄像头各有一个
`CameraTrackWorker`，CAN RX/TX、RS485、数据 IO、OD 扫描和 WebSocket 分属独立线程。

---

## 业务要点

- **到了 / 起点**（巴士通 cmd02 / 拓华 cmd03 `byte[18]==1`）→ 开始 RKNN 计数与截图。
- **下一站**（巴士通 cmd02 / 拓华 cmd03 `byte[18]==2`）→ 汇总本站上/下车并发送 CAN（**零客流也发送**）。
- **终点站**（巴士通 cmd11 / 拓华 cmd04）→ 进入换程阶段；**到了**后开始换程计数；**下一站**时双报 CAN（先终点站下、再首站上，间隔 5 秒）。
- **下行终点站**客流先写入本地 `pending_downbound_terminal.json`，等到 **上行第一站出站** 再发；发成功后删除本地文件。不再做 5 分钟超时自动换程。
- **T-Box 时间门控**：收到 T-Box 时间且两帧间隔 ≤ `max_gap_ms` 后才允许发客流 CAN/OD。运行状态心跳见 **[docs/CAN_HEALTH.md](docs/CAN_HEALTH.md)**。

详细流程见 **[docs/PROJECT_USAGE.md](docs/PROJECT_USAGE.md)** §2。

---

## 配置

主配置文件：**`param/config.yaml`**（首次启动自动生成；示例见 `param/config.yaml.example`）。

| 分组 | 主要项 |
|------|--------|
| `general` | 数据保留天数 |
| `device` | RS485/CAN/摄像头节点 |
| `rs485` | 波特率、协议、`baud_locked` |
| `capture` | 帧率、后路启动延迟 |
| `tbox` | T-Box 时间帧最大间隔 |
| `inference` | 置信度、跳帧、模型文件名 |
| `web` | WebSocket 端口、状态广播间隔 |

检测框/计数线：**`param/count_geometry.yaml`**（Web 可调，首次启动自动生成）。

环境变量：`APP_CONFIG`（指定 YAML 路径）、`OD_PP_BIN`（指定 od_pp 可执行文件）。无本地窗口，仅 Web JPEG 推流。

RS485 波特率/协议锁定后写回 `param/config.yaml`。

---

## 编译与运行

```bash
export OPENCV_SYSROOT=/opt/sysroot   # 交叉编译必填，指向板端 rootfs（.pro 默认亦为此路径）
cd build/rv1126b_all-Debug
/opt/rv1126b_debian11_qt5.15.8/host/bin/qmake ../../ifop_module.pro
make -j$(nproc)
```

构建完成后输出目录含 `ifop_module`、`param/`、`model/`、`od_pp/`、`web/`。

```bash
cd build/rv1126b_all-Debug
sudo -E ./ifop_module
# 浏览器打开 web/console.html?host=<IP>&port=<web.port，默认8081>
```

文档：

- **[docs/TECH_STACK.md](docs/TECH_STACK.md)** — 主要技术栈
- **[docs/VEHICLE_FLOW.md](docs/VEHICLE_FLOW.md)** — 整车流程（上电→换程→双报 CAN）
- **[docs/PROJECT_USAGE.md](docs/PROJECT_USAGE.md)** — 使用、配置、模块
- **[docs/CAN_HEALTH.md](docs/CAN_HEALTH.md)** — 运行状态心跳 CAN 协议（图文）
- **[docs/RS485_CAN_TEST.md](docs/RS485_CAN_TEST.md)** — RS485/CAN 联调帧与验收
- **[docs/WEBSOCKET.md](docs/WEBSOCKET.md)** — WebSocket 协议

板端部署与辅助脚本见 **[scripts/README.txt](scripts/README.txt)**（`deploy-service.sh`、`can-init.sh` 等）。
