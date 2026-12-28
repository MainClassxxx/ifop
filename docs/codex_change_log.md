# Codex Change Log

## 2026-06-24 13:09:24 - 完善实车 A5 5A RS485 站点帧解析

- 修改文件: `passengerflowprotocol.h`, `passengerflowprotocol.cpp`, `rs485receiver.cpp`, `passengerflowcontroller.cpp`
- 修改目的: 支持实车采集到的 `A5 5A lenLE ...` RS485 站点播报帧，解析上下行和站序号。
- 关键变更:
  - `PassengerFlowProtocol::tryExtractFrame` 支持按 `A5 5A` 帧头和小端总长度提取完整帧，兼容原 `AA 10 ... BB`。
  - 新增 `parseA5StationFrame`，识别 `05 01 02 ... 01 dir station` 站点帧。
  - `Rs485Receiver` 将 A5 站点帧转换成现有业务 payload: `[upDown, stationNo] + optional arriving/Origin`。
  - `PassengerFlowController::onRs485Raw` 跳过 A5 整包 raw 兼容解析，避免重复触发。
- 验证方式: 已执行 `make -j2`，本次修改文件完成编译并进入链接；最终失败在既有 post-link 模型文件自拷贝（源/目标同一路径），非本次改动导致。另用实车样本按同一字段规则验证，识别 52 条 A5 站点帧，可解析 `upDown` 与 `stationNo`。
- 回退建议: 恢复 `.codex_backups/20260624_130819/` 下同名文件。

## 2026-06-24 13:25:31 - CAN 开门后按穿线事件保存人头截图

- 修改文件: `trafficdatastore.h`, `trafficdatastore.cpp`, `passengerflowcontroller.h`, `passengerflowcontroller.cpp`
- 修改目的: 结合 485 站点帧与 CAN 前/后门开门状态，只在对应门打开后，模型目标穿过中线时保存识别框截图，并按新规则命名。
- 关键变更:
  - 485 首站/Origin 或首次站点 1 会创建一趟目录: `Line{U|D}{yyMMddHHmm}`。
  - 前/后门截图由 CAN 门状态门控，只有对应门打开时才计数并保存。
  - 截图裁剪改为严格按模型检测框裁剪，不再扩展框外区域。
  - 文件名改为 `{U|D|W}{站点3}_{N|F}{F|R}_{yyMMddHHmmss}_{id4Hex}.jpg`，去掉额外序号后缀。
  - 同一 track id 仍通过前/后门上/下车 id 集合去重，中线附近摆动不会重复保存同一方向截图。
- 验证方式: 已执行 `make -j2`，本次修改文件编译通过并进入链接；最终失败在既有 post-link 模型文件自拷贝（源/目标同一路径），非本次改动导致。
- 回退建议: 恢复 `.codex_backups/20260624_132426/` 下同名文件。

## 2026-06-24 13:37:10 - 落地 PFS CAN 协议 bit-level 构帧

- 修改文件: `passengercanprotocol.h`, `passengercanprotocol.cpp`
- 修改目的: 将之前整理的 CAN 协议在项目中实现，统一按 StartBit LSB 写入，补齐状态帧和 OD 帧构造接口。
- 关键变更:
  - 新增 `setBitsLe`/`boundedRaw`，前/后门汇总帧改为 bit-level 构造。
  - 保留当前工程约定：前门汇总 byte7(bit56..63) 放车内人数，后门为 0；原 Excel 中 Passenger_Num 与下车人数冲突已在代码注释说明。
  - 新增 `0x18F72387 PFS_Statue` 状态帧发送接口。
  - 新增 `0x18F72C87 OD_INFO1` 发送接口。
  - 修正 `0x18F72D87 OD_INFO2` 为协议 bit 布局，并保留旧接口兼容。
- 验证方式: 已执行 `make -j2`，`passengercanprotocol.cpp/h` 编译通过并进入链接；最终失败在既有 post-link 模型文件自拷贝（源/目标同一路径），非本次改动导致。
- 回退建议: 恢复 `.codex_backups/20260624_133602/` 下同名文件。


## 2026-06-24 13:45 RS485 波特率自动探测与持久化

- 备份目录：`.codex_backups/20260624_134511/`
- 修改文件：`serialportmanager.h`、`serialportmanager.cpp`、`rs485receiver.h`、`rs485receiver.cpp`、`apppaths.h`、`apppaths.cpp`
- 实现内容：
  - RS485 打开时优先读取 `PASSENGER_RS485_BAUD`，其次读取 `data/rs485_baud.txt`，否则默认 9600。
  - 接收层在累计收到 256 字节仍解析不到有效帧时，在 9600 和 19200 之间切换，清空旧缓冲重新组帧。
  - 首次解析到有效 RS485 帧后锁定当前波特率，并写入 `data/rs485_baud.txt`，下次开机直接使用该成功波特率。
  - 增加 `PASSENGER_RS485_AUTODETECT_BYTES` 环境变量用于调整乱码判定字节阈值。
- 验证：执行 `make -j2`，本次修改相关源码编译、moc、链接均通过；最终仍失败在既有 Makefile 资源复制步骤：`resources/rknn/yolov5s-640-640.rknn` 源和目标为同一文件。
- 回退建议：恢复 `.codex_backups/20260624_134511/` 下同名文件即可回到修改前的串口自适应状态。

## 2026-06-24 14:05 隐藏诊断功能重构与测试功能清理

- 备份目录：`.codex_backups/20260624_135629/`
- 删除旧测试内容：`cantestpanel.h/.cpp`、`videofiletestworker.h/.cpp`、`test/`、`rv1126b_rknn_infer.cpp`。
- 新增文件：`diagnosticspanel.h/.cpp`、`diagnosticvideoworker.h/.cpp`、`docs/PROJECT_USAGE.md`。
- 修改文件：`ifop_module.pro`、`main.cpp`、`mainwindow.h/.cpp`、`passengerflowcontroller.h/.cpp`、`apppaths.h/.cpp`、`m_main.cpp`、`README.md`、若干 RKNN 注释说明。
- 实现内容：
  - 默认业务界面移除公开 CAN 测试条和视频测试按钮。
  - 新建隐藏诊断面板，仅 `PASSENGER_DIAGNOSTICS=1` 或启动参数 `--diagnostics` 时显示。
  - 诊断面板提供 CAN 手动发送、周期发送、前/后门/关门快捷帧、本地诊断视频入口。
  - 将旧视频测试 worker 改为 `DiagnosticVideoWorker`，相关控制器接口改为诊断命名。
  - 修复 `onExportData()` 重复执行导出的问题。
  - 修复源码目录内构建时 `.rknn` 模型文件自拷贝导致 post-link 失败的问题。
  - 整理 `docs/PROJECT_USAGE.md`，记录启动、诊断、RS485/CAN、数据保存、环境变量、构建和回退方式。
- 验证：已执行 `/opt/rv1126b_debian11_qt5.15.8/host/bin/qmake ifop_module.pro` 与 `make -B -j2`，完整强制重建通过；仅剩既有 warning，无编译/链接错误。
- 回退建议：恢复 `.codex_backups/20260624_135629/` 下同名文件和目录后重新 qmake/make。

## 2026-06-24 14:07 主界面简洁美化

- 备份目录：`.codex_backups/20260624_140750/`
- 修改文件：`mainwindow.cpp`、`trackvideowidget.cpp`
- 实现内容：
  - 主窗口改为更简洁的深色主题，增加顶栏、车辆状态、视频区、日志区四级视觉层次。
  - 顶部标题改为“车载客流统计”，保留版本、推理后端和模型路径。
  - 按钮统一为主按钮/次按钮样式，减少默认 Qt 控件生硬感。
  - 站点、车门、车内人数改为清晰状态胶囊，开门状态用绿色强调。
  - 前后门视频组件改成卡片式布局，标题、门状态、画面和上下车统计更清晰。
  - 日志区统一深色等宽字体、圆角边框和细滚动条，仍保留 RS485/CAN/运行三栏。
- 验证：执行 `make -j2`，`mainwindow.cpp` 和 `trackvideowidget.cpp` 编译、链接、post-link 均通过。
- 回退建议：恢复 `.codex_backups/20260624_140750/` 下同名文件后重新 `make -j2`。

## 2026-06-24 14:19 网口网页远程控制台

- 备份目录：`.codex_backups/20260624_141918/`
- 新增文件：`webremoteserver.h`、`webremoteserver.cpp`
- 修改文件：`ifop_module.pro`、`m_main.h`、`m_main.cpp`、`vehicleuistatus.h`、`README.md`、`docs/PROJECT_USAGE.md`
- 实现内容：
  - 新增内置 HTTP 网页控制台，默认监听 `0.0.0.0:8080`，电脑网线直连开发板后访问 `http://开发板IP:8080`。
  - 页面实时展示站点编号、上下行、前后门状态、车内人数、RS485/CAN/运行日志。
  - 提供 `/api/status`、`/api/logs`、`/api/control?action=...` 接口，网页每秒刷新。
  - 默认只读；设置 `PASSENGER_WEB_CONTROL=1` 后允许网页按钮发送前门开、后门开、关门 CAN 控制帧。
  - 支持 `PASSENGER_WEB_PORT` 自定义端口，支持 `PASSENGER_WEB_DISABLE=1` 禁用网页服务。
  - 采用工程已有 Qt Network 的 `QTcpServer` 实现，没有引入 Crow/asio 额外交叉编译依赖。
  - 修复 `vehicleuistatus.h` 缺少 `<QMetaType>` 导致新增编译单元无法识别 `Q_DECLARE_METATYPE` 的问题。
- 验证：执行 `make -j2`，完整编译、moc、链接、post-link 均通过，生成 `ifop_module`。
- 回退建议：恢复 `.codex_backups/20260624_141918/` 下同名文件后重新 `qmake ifop_module.pro && make -j2`。

## 2026-06-25 16:22 网页改为 WebSocket 实时推送

- 备份目录：`.codex_backups/20260625_162222/`
- 修改文件：`webremoteserver.h`、`webremoteserver.cpp`、`ifop_module.pro`、`serialportmanager.cpp`
- 实现内容：
  - 新增 `QWebSocketServer`，网页状态和日志改为 WebSocket 实时推送，不再每秒轮询 `/api/status` 和 `/api/logs`。
  - 页面首次连接后由服务端推送全量 snapshot，后续仅接收 `status` 和 `log_append` 增量事件。
  - 默认 HTTP 仍监听 `PASSENGER_WEB_PORT`，WebSocket 默认监听 `PASSENGER_WEB_WS_PORT`，若未设置则自动使用 HTTP 端口 + 1。
  - 保留现有下载接口、视频流和控制接口，前端改为 websocket 事件驱动，不再 `setInterval` 刷新。
  - 补齐 `QT += websockets`，让交叉编译链路链接 `Qt5WebSockets`。
  - 修复 `serialportmanager.cpp` 中对不存在的 `Rs485ProtocolModeConfig::preferredBaudRate()` 的引用，统一回退到默认 9600。
- 验证：已执行 `/opt/rv1126b_debian11_qt5.15.8/host/bin/qmake ifop_module.pro && make -j2`，完整编译、moc、链接、post-link 均通过。
- 回退建议：恢复 `.codex_backups/20260625_162222/` 下同名文件后重新 `qmake ifop_module.pro && make -j2`。


## 2026-08-05：十二模块职责重构

根目录项目源码归并为 appmain、camerathread、canthread、odthread、logthread、screenshotthread、websocketthread、statemachinethread、rs485thread、config、ui、storage 十二对文件；保留双摄像头、CAN RX/TX、状态机、RS485、WebSocket、存储等独立线程和 latest-mailbox 语义。Web 日志通道拆分为 app、can_rx、can_tx、rs485_rx。
