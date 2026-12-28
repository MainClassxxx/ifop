# 客流系统运行状态 CAN 协议

本文描述 `ifop_module` 如何用一条 **周期心跳帧** 向外报告四件事：

1. CAN 接口是否正常打开  
2. RS485 串口是否正常打开  
3. 前/后摄像头是否正常打开  
4. 程序是否还在运行  

与客流汇总、OD 上报无关；**不占用** `18F72187` / `18F72287` / `18F72387`，也 **不受 T-Box 时间门控**。

相关文档：[PROJECT_USAGE.md](./PROJECT_USAGE.md) · [RS485_CAN_TEST.md](./RS485_CAN_TEST.md) · [VEHICLE_FLOW.md](./VEHICLE_FLOW.md)

---

## 1. 在总线上看到什么

| 项 | 值 |
|----|----|
| CAN ID | **`0x18F72487`**（29 位扩展帧） |
| 波特率 | 经典 CAN **250 kbps**（与现有客流帧相同） |
| DLC | 8 |
| 周期 | **1 秒**一帧，不连发 |
| 源地址 | `0x87`（与前门汇总 `18F72187` 同一族） |
| 启动条件 | CAN **TX socket 打开成功**后即发 |
| T-Box 门控 | **不门控**（T-Box 离线时心跳仍发） |
| TX 日志 | 仅在 **标志变化** 或发送失败（10 s 节流）时写一行，避免 1 Hz 刷屏 |

对端建议：连续 **3 秒**收不到新的 `18F72487`（或 SEQ 不再递增）即判心跳丢失。

---

## 2. 数据从哪来

![运行状态汇聚到 CAN TX](./images/can_health_overview.svg)

| 标志 | 写入线程 | 置 1 条件 |
|------|----------|-----------|
| CAN TX | CAN TX | `CanTxManager::isOpen()` |
| CAN RX | CAN RX | `CanRxManager` socket 已连接 |
| 链路 UP | CAN TX（每秒刷新） | `can0` oper UP |
| RS485 | RS485 | `SerialPortManager::isOpen()` |
| 前摄 / 后摄 | 对应捕获线程 | GStreamer `VideoCapture` 打开成功 |
| APP_ALIVE | 组帧时恒 1 | 能发出本帧即视为进程仍在跑 |

实现：`systemhealth.h` 原子快照；`PassengerCanProtocol::sendHealthHeartbeat()` 组帧；`CanTxWorker` 上 1 Hz `QTimer`。

```mermaid
flowchart LR
  CAM[前后摄像头] --> SNAP[SystemHealth]
  RS[RS485 串口] --> SNAP
  RX[CAN RX socket] --> SNAP
  LINK[can0 链路] --> SNAP
  SNAP --> TX[CanTxWorker 1Hz]
  TX --> BUS["总线 18F72487"]
  BUS --> TBOX[T-Box / 分析仪]
```

---

## 3. 帧格式

![8 字节载荷与 Byte0 各位](./images/can_health_frame.svg)

### 3.1 字节总表

| 字节 | 内容 | 说明 |
|------|------|------|
| 0 | 设备标志 | 见下表，LSB = bit0 |
| 1 | 预留 | 填 0。以后可放「近期有站报 / 有画面」 |
| 2 | SEQ | 0–255 循环；发送成功后 +1 |
| 3–4 | UPTIME | 小端，进程已运行秒数，饱和 `0xFFFF` |
| 5 | FAULT | 当前最严重故障码 |
| 6–7 | 预留 | 填 0 |

### 3.2 Byte0

| Bit | 名称 | 1 的含义 |
|-----|------|----------|
| 0 | CAN_TX_OPEN | TX socket 已打开 |
| 1 | CAN_RX_OPEN | RX socket 已打开 |
| 2 | CAN_LINK_UP | `can0` 链路 UP |
| 3 | RS485_OPEN | 485 串口已打开 |
| 4 | CAM_FRONT | 前摄已打开 |
| 5 | CAM_REAR | 后摄已打开 |
| 6 | APP_ALIVE | 本帧发出即为 1 |
| 7 | ALL_OK | TX ∧ 链路 ∧ 485 ∧ 前摄 ∧ 后摄 |

RX 打开失败仍可发 TX，**不挡** `ALL_OK`，但 bit1 为 0、FAULT 可为 5。

第一期只报 **「打开是否成功」**，不报「近期有无站报 / 有无画面」。

### 3.3 FAULT

只报当前最严重一项，便于仪表一次显示；细节仍看 Byte0。

| 值 | 含义 | 优先级 |
|----|------|--------|
| 0 | 无故障（`ALL_OK=1`） | — |
| 1 | CAN TX 未打开或链路 DOWN | 最高 |
| 2 | RS485 未打开 | |
| 3 | 前摄未打开 | |
| 4 | 后摄未打开 | |
| 5 | 仅 CAN RX 未打开（TX 正常） | 最低 |

---

## 4. 对端怎么判这四项

![对端判定流程](./images/can_health_judge.svg)

| 目标 | 本机置 1 | 对端用法 |
|------|----------|----------|
| **1. CAN 打开** | TX socket 已连且链路 UP；另报 RX | **能收到本帧 = TX 通**。超时 = CAN 或进程不可用 |
| **2. 485 打开** | 串口 `isOpen()` | 看 bit3。不要求最近有站报 |
| **3. 摄像头打开** | 前/后各 1 bit | 看 bit4 / bit5。一路失败不影响另一路 |
| **4. 程序在跑** | 1 Hz 定时器还能发出本帧，SEQ 递增 | **3 秒收不到** = 进程退出、卡死，或 CAN 全挂 |

**限制：** SocketCAN 完全打不开时发不出心跳。对端只能看到超时，无法区分「CAN 坏了」还是「程序没起来」。板端仍靠 RunLed 闪烁和 Web 控制台区分。

| 对端观察到 | 结论 |
|------------|------|
| ≥3 秒无 `18F72487` | 程序未运行，或 CAN 完全不可用 |
| 周期收到，`ALL_OK=1`，SEQ 递增 | 四项均正常 |
| 收到，bit3=0 | 程序在跑、CAN 通，485 没打开 |
| 收到，bit4 或 bit5=0 | 对应摄像头没打开 |
| 收到，bit1=0 且 bit0=1 | 能发不能收 |
| SEQ 停住但 ID 仍出现 | 异常，按故障处理 |

---

## 5. 解码样例

![全部正常时的 candump 样例](./images/can_health_example.svg)

```text
18F72487  [8]  FF 00 2A 58 02 00 00 00
           |   |  |  |     |
           |   |  |  +-----+-- UPTIME = 0x0258 = 600 s
           |   |  +----------- SEQ = 42
           |   +-------------- 预留
           +------------------ Byte0 = 0xFF（全 1，ALL_OK）
                               Byte5 = 0x00（无故障）
```

其它常见 Byte0：

| Byte0 | bit7…0 | 含义 |
|-------|--------|------|
| `0xFF` | 1111 1111 | 全开（含 RX），`ALL_OK`，FAULT=0 |
| `0xFD` | 1111 1101 | 除 RX 外全开，`ALL_OK`，FAULT=5 |
| `0x47` | 0100 0111 | TX+RX+链路+APP，485 与摄像头未开，FAULT=2 |
| `0x4F` | 0100 1111 | 上面再加上 485，缺双摄，FAULT=3 |
| `0x5F` | 0101 1111 | 再加上前摄，缺后摄，FAULT=4 |

---

## 6. 与现有 CAN ID 的关系

| CAN ID | 方向 | 用途 | 本协议 |
|--------|------|------|--------|
| `18F72187` | TX | 前门客流汇总 | 不动 |
| `18F72287` | TX | 后门客流汇总 | 不动 |
| `18F72387` | TX | OD 完成 / PFS 状态 | **不复用**（语义不同） |
| **`18F72487`** | TX | **运行状态心跳** | 本帧 |
| `18F72C87` / `18F72D87` | TX | OD_INFO | 不动 |
| `18FF0F0F` 等 | RX | T-Box 时间 / 车速 / 门态 | 心跳不依赖这些帧 |

客流汇总与 OD 仍须 T-Box 在线才发送；心跳在 TX 打开后即发。

---

## 7. 联调

板端程序起来后，另开终端：

```bash
candump can0,18F72487:1FFFFFFF
```

正常时应约每秒一行。标志变化时，`data/logs/can_tx_*.log` / Web CAN TX 面板会出现类似：

```text
[CAN] 运行状态心跳 0x18F72487 1 Hz 已启动
[CAN] 运行状态 0x18f72487 flags=0xff fault=0 seq=12
```

验收：

- [ ] CAN TX 打开后 1 秒内出现第一帧 `18F72487`
- [ ] 周期约 1 s，SEQ 递增并回绕
- [ ] 拔掉或打不开 485 时 bit3=0、FAULT=2，心跳仍在
- [ ] 前摄打不开时 bit4=0，后摄不受影响
- [ ] 停掉 `ifop_module` 后，3 秒内对端判超时
- [ ] 不发 T-Box 时间帧时，心跳仍在（客流汇总仍被门控）
- [ ] `can_tx` 日志没有每秒一行的心跳刷屏

---

## 8. 源码入口

| 文件 | 职责 |
|------|------|
| `systemhealth.h/.cpp` | 原子快照、uptime、FAULT / Byte0 |
| `passengercanprotocol.h/.cpp` | `kHealthId`、组帧、`sendHealthHeartbeat()` |
| `caniothread.cpp` `CanTxWorker` | 1 Hz 定时器，TX 打开后启动 |
| `canmanager.cpp` | TX/RX 打开、关闭、重连时更新标志 |
| `serialportmanager.cpp` | 485 打开/关闭/出错时更新标志 |
| `cameratrackworker.cpp` | 捕获循环打开成功 / 退出时更新前、后摄标志 |
| `main.cpp` | `SystemHealth::markProcessStart()` |
