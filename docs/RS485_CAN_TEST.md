# RS485 / CAN 联调测试手册

用于向 `ifop_module` 发送 **RS485 站点帧** 与 **CAN 整车状态帧** 做联调。与当前代码对齐：**RS485 驱动计数与 CAN 上报**；CAN 门态 **仅 Web 显示**；**零客流也发 CAN**；终点站 **换程双报**（下行终点站先落盘，等上行第一站出站再发）。

观察方式：浏览器 `web/console.html?host=<板子IP>&port=<web.port>`（默认 **8081**，见 `param/config.yaml`）；日志见 `data/logs/app.log`、`data/logs/station_flow_*.log`。

---

## 1. 测试前准备

### 1.1 硬件

```
[USB-RS485 / 主机] ----A/B---- [RV1126B /dev/ttyS7]
[CAN 分析仪]       ----H/L---- [RV1126B can0 @ 250k]
```

- RS485：程序 **只接收**，需外部向板子发数据。
- CAN：经典 CAN 250 kbps；门状态等由程序 **RX**，客流汇总由程序 **TX**。
- **运行状态心跳** `18F72487`：TX 打开后 **1 Hz** 上报 CAN/485/摄像头/进程是否正常，**不受** T-Box 门控。见 [CAN_HEALTH.md](./CAN_HEALTH.md)。
- **T-Box 时间门控**：收到 `18FF0F0F` 时间帧且两帧间隔 ≤ `max_gap_ms`（默认 5s）才允许发送客流 CAN 与 OD；否则仅本地记录。
- **站点客流本地记录**：`data/logs/station_flow_YYYYMMDD.log`（保留 3 天），含上下车人数与 CAN 是否已发送。

### 1.2 板端准备

```bash
cd build/rv1126b_all-Debug
sudo -E ./ifop_module
sudo ./scripts/can-init.sh can0    # 或仓库内 scripts/can-init.sh
ls -l /dev/ttyS7
ip -details link show can0
sudo -E ./ifop_module
```

### 1.3 配置 param/config.yaml（推荐）

主配置：**`param/config.yaml`**（示例 `param/config.yaml.example`）。联调前可编辑 `rs485` 段：

**拓华（19200）：**

```yaml
rs485:
  baud_rate: 19200
  protocol: tuohua
  baud_locked: true
```

**巴士通（9600）：**

```yaml
rs485:
  baud_rate: 9600
  protocol: bastong
  baud_locked: true
```

**终点站超时**（巴士通 cmd11 后无「下一站」）：

```yaml
trip:
  terminal_next_stop_timeout_ms: 300000
```

也可用环境变量 `TERMINAL_NEXTSTOP_TIMEOUT_MS=300000` 覆盖。修改后 **重启程序**。

### 1.4 工具脚本（仓库 `tools/`）

| 脚本 | 用途 |
|------|------|
| `generate_protocol_test_frames.py` | 打印全部测试 hex |
| `rs485_send_trip.py` | USB-RS485 自动发完整行程 |
| `can_vehicle_test.sh` | `cansend` 发门/时间/车速等 |

```bash
python3 tools/generate_protocol_test_frames.py
python3 tools/rs485_send_trip.py tuohua /dev/ttyUSB0
sudo bash tools/can_vehicle_test.sh can0 full
```

---

## 2. RS485 协议摘要

| 协议 | 波特率 | 帧头 | 业务触发 |
|------|--------|------|----------|
| **拓华** | 19200 | `7E A0 … 7F` | cmd=`0x03`：byte18=`1` 且 byte22≠`1` → 到站；cmd=`0x04` 且 byte22≠`1`（或当前站序≠1）→ 终点站换程 |
| **巴士通** | 9600 | `A5 5A` | cmd=`0x02`：**到了/起点** → 开始检测；**下一站** → 发 CAN（**含 0 客流**）；cmd=`0x11` → 终点站/线路结束 |
| **巴士通换程** | 9600 | 同上 | cmd11 后 **到了** → 换程计数；**下一站** → **双报 CAN**（终点站下 → 5s → 首站上）；**下行终点站**先落盘，等上行第一站出站再发 |

巴士通中间站成对：**① 到了 → ② 下一站（发 CAN，不改站序）→ ③ 到了（更新站序）**。CAN 门 **仅 Web 显示**。

拓华无「下一站」；**下一 cmd03** 时汇总上一站（零客流也发 CAN）。**cmd04** 与巴士通 cmd11 相同：立即换程计数，**下一 cmd03** 触发双报 CAN。

**上下行：**

| 协议 | 上行 | 下行 |
|------|------|------|
| 拓华 byte10 | `0x01`（up=0） | `0x02`（up=1） |
| 巴士通 byte11 | `0x00` | `0x01` |

---

## 3. 拓华完整行程测试（19200）

### 3.1 场景说明

与 `AnnounceInfoPrc` 一致：**帧头 `7E A0`**，固定下标解析。

| 步骤 | 动作 | 预期 |
|------|------|------|
| T0 | 开机 | 默认站序 1（cmd03 的 byte22=1 **不解析**） |
| T1 | cmd03 站2 | 日志 `[站点] 到站 序 2 … 开始检测` |
| T2 | cmd03 站3 | 汇总站2；序 3，开始检测 |
| T3 | cmd04 线路结束 | `[RS485] 拓华 cmd04 线路结束`（当前序≠1 时） |

> 拓华无「下一站」帧；**下一 cmd03** 时汇总上一站。cmd04 不更新站序，仅结束线路。

### 3.2 测试命令帧（hex）

**cmd03 上行 站2（25 字节）：**

```text
7E A0 01 03 03 00 10 00 00 00 01 00 00 00 00 00 00 00 01 00 00 00 02 9A 7F
```

**cmd03 上行 站3：**

```text
7E A0 01 03 03 00 10 00 00 00 01 00 00 00 00 00 00 00 01 00 00 00 03 0D 7F
```

**cmd04 线路结束（17 字节）：**

```text
7E A0 01 04 03 00 08 00 00 00 00 00 00 00 00 A5 7F
```

**站1 cmd03（参考代码忽略，25 字节）：**

```text
7E A0 01 03 03 00 10 00 00 00 01 00 00 00 00 00 00 00 01 00 00 00 01 B4 7F
```

### 3.3 Python 发送

```python
import serial, time
PORT, BAUD = "/dev/ttyUSB0", 19200
FRAMES = [
    bytes.fromhex("7EA00103030010000000010000000000000001000000029A7F"),
    bytes.fromhex("7EA00103030010000000010000000000000001000000030D7F"),
    bytes.fromhex("7EA001040300080000000000000000A57F"),
]
ser = serial.Serial(PORT, BAUD)
for f in FRAMES:
    ser.write(f); print("TX", f.hex()); time.sleep(2)
ser.close()
```

---

## 4. 巴士通完整行程测试（9600）

### 4.1 场景说明

| 步骤 | 帧 | 预期 |
|------|-----|------|
| B1 | 站1 + 「到了」/「起点站」 | `[站点] … 序 1 … 开始检测`；新建趟次目录 |
| B2 | 站2 + 「下一站」 | **不**改站序；`发送客流`；`candump` 见 `18F72187` |
| B3 | 站2 + 「到了」 | 站点=2，开始检测 |
| B4 | 站3 + 「下一站」 | 汇总站2 客流 CAN |
| B5 | 站3 + 「到了」 | 站点=3，开始检测 |
| B6 | 站3 + 「下一站」 | 汇总站3 客流 CAN |
### 2.4 终点站换程（巴士通 cmd11）

| 步骤 | 帧 | 预期 |
|------|-----|------|
| B7 | **cmd=0x11**（byte12=终点站序，**≠1**） | 立即换程：`zdxh→1`、开始检测；下车→旧趟终点站，上车→预备新趟 |
| B8 | **下一站** | 双报 CAN：终点站下 → 首站上 |

cmd11 判定：`buffer[4..6]=05 01 11` 且 **Station_Num（byte12）≠ 1**；帧内无站序时回退用当前 `zdxh`。  
**不再**等待终点站「到了」才进入换程计数。

**零客流**：换程双报仍发 CAN。

程序 **不校验巴士通 CRC16**，末两字节可为 `00 00`；**必须** `len` 小端 = 实际帧长。

**零客流验收**：某站无人上下车时，「下一站」后仍应 `candump` 见 `18F72187`/`18F72287`，日志含 `零客流，仍发送 CAN`。

### 4.2 测试命令帧（hex）

**B1 起点 上行 站1（55 字节）：**

```text
A5 5A 37 00 05 01 02 00 00 A1 01 00 01 00 01 C6 F0 B5 E3 D5 BE 20 B5 BD C1 CB 00 57 65 20 61 72 72 69 76 69 6E 67 20 61 74 20 4F 72 69 67 69 6E 00 00 00
```

**B3 到站 上行 站2（64 字节）：**

```text
A5 5A 40 00 05 01 02 00 00 A2 01 00 02 00 01 C8 CB C3 F1 B9 E3 B3 A1 20 B5 BD C1 CB 00 57 65 20 61 72 72 69 76 69 6E 67 20 61 74 20 52 65 6E 6D 69 6E 20 53 71 75 61 72 65 00 00 00
```

**B4 到站 上行 站3（65 字节）：**

```text
A5 5A 41 00 05 01 02 00 00 A3 01 00 03 00 01 D6 D0 C9 BD B9 AB D4 B0 20 B5 BD C1 CB 00 57 65 20 61 72 72 69 76 69 6E 67 20 61 74 20 5A 68 6F 6E 67 73 68 61 6E 20 50 61 72 6B 00 00 00
```

**B2 下一站 站2（54 字节，发 CAN、不改当前站序）：**

```text
A5 5A 36 00 05 01 02 00 00 A5 01 00 02 00 01 CF C2 D2 BB D5 BE 20 C4 B3 C4 B3 C2 B7 00 4E 65 78 74 20 53 74 6F 70 20 69 73 20 53 6F 6D 65 20 52 6F 61 64 00 00 00
```

**B7 cmd11 线路结束（13 字节）：**

```text
A5 5A 0D 00 05 01 11 00 00 00 01 00 00
```

**锁定波特率用（心跳，不解析站点，13 字节）：**

```text
A5 5A 0D 00 05 01 00 00 00 01 00 00 00
```

### 4.3 一键发送

```bash
# 板端 param/config.yaml rs485: baud_rate=9600 protocol=bastong baud_locked=true
# 重启程序后，在 PC 上：
python3 tools/rs485_send_trip.py bastong /dev/ttyUSB0
```

---

## 5. CAN 车辆信息测试帧

程序在 `PassengerCanIngress` 中解析下列 **扩展帧**（`cansend` 写 ID 即可，>0x7FF 自动扩展帧）。

### 5.1 接收 ID 一览

| 报文 | CAN ID | 说明 |
|------|--------|------|
| T_Box 时间 | `18FF0F0F` | byte0–5：年(−2000) 月 日 时 分 秒 |
| TCO1 车速 | `0CFE6CEE` | byte6–7 小端，1/256 km/h |
| IPK 转向 | `180BEF28` | byte0 bit0=左 bit1=右 |
| DISPLAY 档位 | `181528EF` | byte0：0=P 1=R 2=N 3=D 4=M |
| IS 门状态 | `180AEF28` | byte0：前门 bit2–3，后门 bit4–5；`1`=开 |

### 5.2 门状态 byte0

| 状态 | byte0 | cansend 示例 |
|------|-------|----------------|
| 全关 | `00` | `cansend can0 180AEF28#0000000000000000` |
| 前门开 | `04` | `cansend can0 180AEF28#0400000000000000` |
| 后门开 | `10` | `cansend can0 180AEF28#1000000000000000` |
| 双门开 | `14` | `cansend can0 180AEF28#1400000000000000` |

预期：Web `frontDoorOpen` / `rearDoorOpen` 随 CAN 更新；**不再**触发检测或客流汇总。

### 5.3 时间 / 车速 / 转向 / 档位

```bash
# 2026-07-06 14:30:00
cansend can0 18FF0F0F#1A07060E1E000000

# 车速 30 km/h（raw=7680=0x1E00 → byte6-7 LE）
cansend can0 0CFE6CEE#0000000000001E00

# 左转向 → 关
cansend can0 180BEF28#0100000000000000
cansend can0 180BEF28#0000000000000000

# D 档
cansend can0 181528EF#0300000000000000
```

### 5.4 每站推荐 CAN 子序列（可选，仅时间/门态 UI）

巴士通每站 RS485 成对帧之间可发时间帧；门帧仅用于 Web 门态显示：

```bash
cansend can0 18FF0F0F#1A07060E1E000000   # 时间
cansend can0 180AEF28#0400000000000000   # 前门开（UI）
sleep 2
cansend can0 180AEF28#0000000000000000   # 全关（UI）
```

客流 CAN 由 **「下一站」RS485 帧**触发，不再依赖关门。

或使用脚本：

```bash
sudo bash tools/can_vehicle_test.sh can0 doors
```

### 5.5 程序发送帧（验收 candump）

「下一站」RS485 播报后程序 **TX**（扩展帧，默认各连发 6 次）：

| CAN ID | 含义 |
|--------|------|
| `18F72187` | 前门客流汇总 |
| `18F72287` | 后门客流汇总 |
| `18F72387` | PFS 状态（OD 完成） |
| `18F72487` | 运行状态心跳（1 Hz，不受 T-Box 门控） |
| `18F72C87` / `18F72D87` | OD 信息 |

```bash
candump can0,18F72187:1FFFFFFF,18F72287:1FFFFFFF
candump can0,18F72487:1FFFFFFF
```

运行状态帧的位定义、判定表与样例见 **[CAN_HEALTH.md](./CAN_HEALTH.md)**。

---

## 6. 联合完整流程（复制执行）

### 6.1 拓华 + CAN（最小联调）

```bash
# === 板端：param/config.yaml rs485: baud_rate=19200 protocol=tuohua ===
sudo -E ./ifop_module

# === CAN 终端 A ===
candump can0

# === CAN 终端 B ===
cansend can0 18FF0F0F#1A07060E1E000000

# === RS485：发站1 hex（§3.2 第一行）===
# 日志应出现「开始检测」

# === RS485：发站2 hex ===
# 应先汇总站1 CAN，再开始站2 检测

# === RS485：发站3 hex ===
```

### 6.2 巴士通 + CAN

```bash
# param/config.yaml rs485: baud_rate=9600 protocol=bastong baud_locked=true
# 重启程序
python3 tools/rs485_send_trip.py bastong /dev/ttyUSB0
# 按 §4.1：到了 → 下一站 → 到了 → …；终点站见 B7–B10
```

### 6.4 终点站换程联调（巴士通）

```bash
# 1. 持续发 T-Box 时间（间隔 ≤ max_gap_ms，默认 2s 即可）
while true; do cansend can0 18FF0F0F#1A07060E1E000000; sleep 2; done

# 2. 正常跑到终点站 cmd11
# 3. 发终点站「到了」→ 观察换程计数、预备新趟目录
# 4a. 发「下一站」→ candump 应见两批 18F72187/18F72287（先下后上，间隔 5s）
#     下行终点站：先落盘 pending_downbound_terminal.json，等上行第一站出站再发
# 4b. 已取消 5 分钟超时；不发「下一站」则不会自动上报
```

### 6.3 验收清单

**RS485**

- [ ] 正确协议下 3s 内 Web/日志出现 `[站点] …`
- [ ] 站1 出现 `[存储] 站序 1 起点，新建趟次目录`（巴士通）或拓华站1 建目录
- [ ] 巴士通「到了」后出现 `开始检测`
- [ ] 巴士通「下一站」帧 **不**改站序，且触发 `发送客流` / `18F72187`（含 0 客流）
- [ ] cmd11 出现 `线路结束` / `tripPhase=terminal`
- [ ] 终点站换程：双报 CAN（间隔 5s）；下行终点站先落盘，上行第一站出站再发；`station_flow_*.log` 有 `deferred`/`sent` 记录

**CAN**

- [ ] 门帧 1s 内更新 Web `frontDoorOpen` / `rearDoorOpen`（仅 Web 显示）
- [ ] 时间/车速/档位/转向日志正确
- [ ] 「下一站」RS485 后 `candump` 见 `18F72187` / `18F72287`
- [ ] 程序 **不向** `180AEF28` 发送门控

---

## 7. 源码索引（当前架构）

| 模块 | 文件 |
|------|------|
| RS485 接收与串口线程 | `appmain.h/.cpp` |
| RS485 协议 | `rs485thread.h/.cpp` |
| RS485/CAN 入站 | `canthread.h/.cpp` |
| CAN RX/TX 线程与管理 | `appmain.h/.cpp` |
| CAN 协议 | `canthread.cpp` |
| 整车状态机 | `statemachinethread.cpp` |
| 编排 | `statemachinethread.cpp` |

---

## 8. 常见问题

| 现象 | 处理 |
|------|------|
| RS485 无数据 | 查 `/dev/ttyS7`、A/B 线、`param/config.yaml` 的 `rs485` |
| 有计数无 CAN | T-Box 须在线（`max_gap_ms` 内收到时间帧）；查 `[tbox]` 与 `canTimeKnown` |
| 零客流无 CAN | 应仍发送；查 T-Box 门控与 `station_flow_*.log` |
| 终点站未双报 | 需 cmd11 + 到了 + 下一站；下行终点站还要等到上行第一站出站 |
| 拓华无 `[站点]` | 确认 tag04/05 均为 `0x02`；CRC 错仍可能解析（默认不严格） |
| 巴士通无 `[站点]` | cmd02 文本须含 GBK「到了」/「起点站」/「下一站」；或发 cmd11 结束线路 |
| CAN 门不变 | ID=`180AEF28`，byte0=`04`/`10`/`00` |
| 无汇总帧 | 巴士通：先发「到了」再发「下一站」；拓华：发下一站到站脉冲 |
| 网页无日志 | 用 `web/console.html?host=…&port=8081`，非 HTTP 8080 |

---

*业务说明见 [PROJECT_USAGE.md](./PROJECT_USAGE.md)、[VEHICLE_FLOW.md](./VEHICLE_FLOW.md)；WebSocket 协议见 [WEBSOCKET.md](./WEBSOCKET.md)。*
