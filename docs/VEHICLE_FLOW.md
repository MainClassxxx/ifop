# 整车业务流程说明

本文档描述 `ifop_module` 从 **上电启动** 到 **终点站换程分流与双报 CAN** 的完整业务逻辑，与当前代码实现对齐。

相关文档：

- [PROJECT_USAGE.md](./PROJECT_USAGE.md) — 配置、模块、构建
- [RS485_CAN_TEST.md](./RS485_CAN_TEST.md) — 联调帧与验收
- [CAN_HEALTH.md](./CAN_HEALTH.md) — 运行状态心跳 `18F72487`
- [WEBSOCKET.md](./WEBSOCKET.md) — 远程控制台

---

## 1. 总览

```
上电初始化
    → 常规站循环（RS485 驱动计数 / 单帧 CAN）
    → 终点站帧（巴士通 cmd11 / 拓华 cmd04）
    → 换程计数窗口（上下车分流 + 截图分流）
    → 双报 CAN + 正式切换新趟
    → 继续常规站循环
```

| 原则 | 说明 |
|------|------|
| RS485 驱动 | 检测起停、客流 CAN 触发均由 RS485 站点帧决定 |
| CAN 门态 | 仅 Web 显示，**不参与**计数与汇总 |
| T-Box 门控 | 收到 T-Box 时间且帧间隔 ≤ `max_gap_ms` 后才允许发 **客流汇总 / OD**；运行状态心跳 `18F72487` **不门控** |
| 零客流 | 常规站与换程双报均 **仍发 CAN** |

核心模块：`PassengerVehicleStateMachine`（状态机）、`CameraTrackWorker`（计数/截图）、`TrafficDataStore`（趟次目录/流水）、`PassengerCanProtocol`（CAN 出站）。

---

## 2. 上电 → 程序就绪

### 2.1 启动顺序

`PassengerFlowController::startInitializeAsync()`：

1. 加载 `param/config.yaml`
2. 挂载 RS485、CAN、WebSocket
3. 启动双路摄像头与 RKNN 推理线程
4. `loadTotalPassengersFromFile()` — 恢复 `total_num.txt` 车内人数
5. `initializeDefaultFirstStation()` — 默认站序与趟次目录

### 2.2 开机默认状态

| 项 | 默认值 |
|----|--------|
| 站序 `zdxh` | 1 |
| 上下行 `sxx` | 0（上行） |
| 趟次目录 | 新建 `data/images/LineU{yyMMddHHmm}/` |
| CAN | **不发** |
| 计数 | 等待 RS485「到了/cmd03」后才开始 |

日志示例：

```text
[存储] 开机默认站序 1，新建趟次目录 .../LineU2507091415
[站点] 开机默认初始化 序 1 | 上行（等待 RS485 可覆盖）
```

> 每次冷启动都会新建一趟（session 不持久化）。巴士通后续站序 1「到了」时，若本趟目录已存在则 **不再重复建目录**。

---

## 3. T-Box 时间与 CAN 发送门控

| 条件 | 行为 |
|------|------|
| 未收到 `18FF0F0F` 或两次时间帧间隔 > `max_gap_ms` | 本地记录 `skipped`/`deferred`，不发 CAN/OD |
| T-Box 在线 | 允许发客流 CAN 与 OD |

配置：`param/config.yaml` → `tbox.max_gap_ms`。

站点流水：`data/logs/station_flow_YYYYMMDD.log`（保留天数见 `[general] dataRetentionDays`）。

---

## 4. 常规站间流程

### 4.1 巴士通（9600，`A5 5A`）

| RS485 帧 | 行为 |
|----------|------|
| cmd02 **到了 / 起点** | 更新站序；`startCountingSession()`；RKNN 计数 + 截图 |
| cmd02 **下一站** | `stopCountingAndReport()`；**单帧** CAN 汇总当前站；重置计数器 |

要点：

- 「下一站」**不修改**当前站序，只汇总 **当前站** 客流。
- 站序 1「到了」时，若开机已建目录则 **跳过** `beginTripSession`。
- 即使上下车均为 0，仍发 CAN。

### 4.2 拓华（19200，`7E A0 … 7F`）

| RS485 帧 | 条件 | 行为 |
|----------|------|------|
| cmd03 到站 | `byte[18]==1` 且 `byte[22]!=1` | 开始检测；`zdxh=byte[22]`，`upordown=byte[10]-1` |
| 下一 cmd03 | 同上 | 先汇总 **上一站** CAN，再开始新站检测 |

要点：

- 无「下一站」帧；汇总时机 = **下一站到站脉冲**。
- 站序 1 且 **上下行切换** 时新建趟次目录（见 `tuohua_trip_sxx.txt`）。

### 4.3 常规站计数与截图

计数仅在 `inferSessionActive == true`（RS485 已触发检测会话）时进行：

- ByteTrack 过线 → `PersonCounter` 累计本站上/下车
- 穿过计数线 → 保存人头框 JPG 到当前趟目录

命名示例：`U002_NF_250513115905_0001.jpg`（上/下行 + 站序 + 方向 + 时间 + 跟踪 ID）。

---

## 5. 终点站判定

### 5.1 协议层

| 协议 | 触发 | 站序条件 |
|------|------|----------|
| **巴士通** | `buffer[4..6] = 05 01 11`（cmd11） | `byte[12] != 1`；为 0 时由状态机回退 |
| **拓华** | `buffer[0..1]=7E A0` 且 `buffer[3]=0x04` | 帧长≥23 时 `byte[22]!=1`；短帧由状态机回退 |

### 5.2 状态机层

```text
terminalZdxh = (帧内站序 != 0) ? 帧内站序 : 当前 m_zdxh
若 terminalZdxh == 1 → 忽略整帧
```

巴士通 cmd02 **不再**作为终点站判定，终点站 **专靠 cmd11**。

---

## 6. 终点站 → 换程计数（分流窗口）

收到有效终点站帧（巴士通 cmd11 / 拓华 cmd04）后：

```
① 若 cmd11/cmd04 前仍在计数 → 先 stopCountingAndReport 汇总「当前普通站」（单帧 CAN）
② beginTerminalTurnoverLocked()
     - zdxh → 1（重置为首站到站）
     - terminalTurnoverActive = true
     - prepareNextTripFolder()  ← 仅预备新趟，尚未正式切换
③ startCountingSession()  ← 进入换程计数窗口
```

### 6.1 分流规则（计数 + 截图）

| 方向 | 归属 | 截图目录 | 站序 |
|------|------|----------|------|
| **上车** | 新趟首站 | `boardTripRoot`（预备新趟） | 1 |
| **下车** | 旧趟终点站 | `alightTripRoot`（旧趟） | `turnoverTerminalZdxh` |

数据来源：双路 `CameraTrackWorker` 计数器 + `captureContext()` 目录分流；CAN 以 **计数器快照** 为准，不扫描目录文件数。

### 6.2 此阶段尚未发生

- **未** `commit` 新趟（正式切换在双报时）
- **未** 发换程双报 CAN（需等 §7 触发条件）

---

## 7. 双报 CAN（换程打包）

### 7.1 触发条件

| 协议 | 触发 |
|------|------|
| **巴士通** | 换程期间收到 **「下一站」**（cmd02） |
| **拓华** | 换程期间收到 **下一 cmd03 到站** |

### 7.2 双报内容与顺序

`beginTurnoverDualReport()` 将换程窗口计数拆成两帧：

| 顺序 | 站序 | 上下车 | 趟次 | CAN ID（示例） |
|------|------|--------|------|----------------|
| **帧 1** | 终点站 N | **仅下车** | 旧趟 | `18F72187` / `18F72287` |
| **帧 2** | 1 | **仅上车** | 新趟 | 同上 |

- 零客流：**两帧都发**
- 两帧间隔 **5 秒**
- **下行终点站**：先写入 `data/pending_downbound_terminal.json`，**不在下行换程时发送**；等到 **上行第一站出站** 再发帧 1，5 秒后发帧 2；发送成功后删除该文件
- **上行终点站**：换程「下一站」时立即按上表双报
- 已取消 5 分钟超时自动换程
- T-Box 未就绪：流水记 `skipped`/`deferred`，下行终点文件保留，上线后补发（见 §7.3）

### 7.3 双报时的目录切换

双报逻辑 **开始时** 即执行：

```text
commitPreparedNextTripFolder()  → 预备目录正式变为当前 session
m_terminalTurnoverActive = false
```

**与 CAN 是否发送成功无关**；失败时流水记 `failed`，无自动回滚旧趟。

### 7.4 双报完成后

1. `counterResetRequested` — 重置本站上/下车计数器
2. 更新 `total_num.txt`
3. **拓华**：若双报由 cmd03 触发 → `applyPostTurnoverArrivalIfPending()` 进入该站序并重新开始检测

---

## 8. 趟次目录生命周期

```text
上电
  └─ beginTripSession()           → 正式趟 A（sessionRoot）

常规站
  └─ 截图/计数在 A

终点站帧（cmd11 / cmd04）
  └─ prepareNextTripFolder()      → 预备趟 B（preparedNextTripRoot）
  └─ 换程计数：上→B，下→A

双报 CAN
  └─ commitPreparedNextTripFolder()
       sessionRoot = B
       previousSessionRoot = A
```

目录名：`Line{U|D}{yyMMddHHmm}`（U=上行，D=下行）。

---

## 9. 完整时间线示例

### 9.1 巴士通

| 时刻 | 事件 | 结果 |
|------|------|------|
| T0 | 上电 | 建 `LineU…`，zdxh=1，等待 RS485 |
| T1 | 站1 到了 | 开始检测 |
| T2 | 站2 下一站 | CAN 汇总站1；重置计数 |
| T3 | 站2 到了 | 开始检测 |
| … | … | … |
| Tn | 站N 到了 | 开始检测 |
| Tn+1 | **cmd11**（站序≠1） | 若正在计数先报站N；换程 zdxh→1；预备新趟；分流计数 |
| Tn+2 | **下一站** | 上行终点：立即双报（站N下 + 5s + 新趟序1上）。下行终点：先写入本地，等上行第一站出站再发 |
| Tn+3 | 站2 到了 | 新趟常规运行 |

### 9.2 拓华

| 时刻 | 事件 | 结果 |
|------|------|------|
| T0 | 上电 | 同巴士通 |
| T1 | cmd03 站2 | 开始检测 |
| T2 | cmd03 站3 | 汇总站2 CAN；开始站3 |
| … | … | … |
| Tn+1 | **cmd04** | 换程 zdxh→1；预备新趟；分流计数 |
| Tn+2 | **cmd03 站2** | 双报 CAN；commit 新趟；进入站2 检测 |

---

## 10. 数据与日志路径

| 类型 | 路径 |
|------|------|
| 趟次截图 | `data/images/Line…/` |
| 车内累计 | `data/inference/output/total_num.txt` |
| 站点客流流水 | `data/logs/station_flow_YYYYMMDD.log` |
| 运行日志 | `data/logs/app.log` |
| RS485/CAN 原始 | `data/logs/rs485_*.log`、`can_tx_*.log` |
| 运行配置 | `param/config.yaml` |
| 计数几何（Web 可调） | `param/count_geometry.yaml` |

---

## 11. 关键状态变量（调试参考）

| 变量 / 标志 | 含义 |
|-------------|------|
| `m_zdxh` | 当前站序 |
| `m_sxx` | 上下行（0=上，1=下） |
| `m_frontSession` / `m_rearSession` | 前/后路是否在计数 |
| `m_terminalTurnoverActive` | 换程计数窗口是否激活 |
| `m_turnoverTerminalZdxh` | 换程对应的终点站序 |
| `terminalTurnoverActive` + 截图 | `boardTripRoot` / `alightTripRoot` 分流 |
| `m_tboxTimeSendReady` | 是否允许发 CAN |
| `tripFolderName` | 当前趟次目录名 |

Web 控制台 `web/console.html` 可查看 `station`、`tripPhase`、`tripFolder`、门态、T-Box 收时等字段。

---

## 12. 常见问题

| 现象 | 可能原因 |
|------|----------|
| 上电就有目录但无 CAN | 正常；开机只建目录不发 CAN |
| 有计数无 CAN | T-Box 离线或未收到时间帧 |
| 换程后截图目录不对 | 查 `terminalTurnoverActive` 与 `[存储] …换程` 日志 |
| 双报只发一帧 | 第一站 CAN 失败会阻断第二帧；查 `[CAN] 换程终点站 CAN 发送失败` |
| 双报未发但已切新趟 | 设计如此：`commit` 在 CAN 之前；查 `station_flow` 的 `skipped`/`failed` |
| 拓华换程后站序不对 | 双报完成后应自动 `applyPostTurnoverArrival`；查对应日志 |

---

## 13. 源码索引

| 逻辑 | 文件 |
|------|------|
| 开机初始化 | `statemachinethread.cpp`、`statemachinethread.cpp` |
| RS485 解析（巴士通/拓华） | `rs485thread.cpp` |
| 状态机（常规/换程/双报） | `statemachinethread.cpp` |
| 双路计数与截图分流 | `appmain.cpp` 中的 `CameraTrackWorker` |
| 趟次目录 prepare/commit | `storage.cpp` |
| CAN 出站 | `passengercanprotocol.cpp`（客流汇总 / OD / 运行状态 `18F72487`） |
| T-Box 门控 | `statemachinethread.cpp`（`updateTboxTimeGateLocked`） |

---

*文档版本与代码同步；联调命令帧见 [RS485_CAN_TEST.md](./RS485_CAN_TEST.md)；运行状态心跳见 [CAN_HEALTH.md](./CAN_HEALTH.md)。*
