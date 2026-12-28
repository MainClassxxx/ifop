#include "appmain.h"
#include "appconfig.h"
#include "applogger.h"
#include "apppaths.h"
#include "caniothread.h"
#include "dataioworker.h"
#include "logthread.h"
#include "odppthread.h"
#include "odrunner.h"
#include "passengerflowcontroller.h"
#include "passengercanprotocol.h"
#include "passengervehiclestatemachine.h"
#include "rs485iothread.h"
#include "rs485receiver.h"
#include "runled.h"
#include "screenshotthread.h"
#include "storage.h"
#include "vehiclelogicthread.h"
#include "videooutputthread.h"
#include "webremoteserver.h"
#include <QDebug>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QMetaObject>
#include <QTimer>
#include <cstdio>

namespace {

void purgeExpiredTrafficData()
{
    TrafficDataStore::instance()->purgeExpiredData(AppPaths::dataRetentionDays());
    qDebug() << "[m_main] 已清理超过" << AppPaths::dataRetentionDays() << "天的 CAN/485/图片数据";
}

} // namespace

m_main::m_main(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<Rs485ParsedStationInfo>("Rs485ParsedStationInfo");
    qRegisterMetaType<VideoOutputThread *>("VideoOutputThread*");
    qRegisterMetaType<PassengerFlowController *>("PassengerFlowController*");

    // WebSocket 最先启动并独占事件线程，不能等待视频、IO 或推理初始化。
    AppConfig::instance().ensureReady();
    const quint16 webPort = AppPaths::webSocketPort();
    m_webThread = new QThread(this);
    m_webThread->setObjectName(QStringLiteral("WebSocketThread"));
    m_web = new WebRemoteServer();
    m_web->moveToThread(m_webThread);
    connect(m_webThread, &QThread::finished, m_web, &QObject::deleteLater);
    connect(m_web, &WebRemoteServer::logMessage, this, [](const QString &line) {
        AppLogger::info(line);
    });
    connect(m_webThread, &QThread::started, m_web, [this, webPort]() {
        if (!m_web->start(webPort)) {
            fprintf(stderr, "[Boot] WebSocket 端口 %u 启动失败\n",
                    static_cast<unsigned>(webPort));
        } else {
            fprintf(stderr, "[Boot] WebSocket 已监听 ws://0.0.0.0:%u/ (独立线程)\n",
                    static_cast<unsigned>(webPort));
        }
        fflush(stderr);
    });
    m_webThread->start();

    m_videoOutput = new VideoOutputThread(this);
    m_videoOutput->start();
    connectVideoStreams();
    m_screenshot = new ScreenshotThread(this);
    m_screenshot->start();
    m_logThread = LogThread::instance();
    if (AppLogger::instance()) {
        connect(AppLogger::instance(), &AppLogger::lineAppended, m_web,
                &WebRemoteServer::appendAppLog, Qt::UniqueConnection);
    }
    QMetaObject::invokeMethod(m_web, "setVideoOutput", Qt::QueuedConnection,
                              Q_ARG(VideoOutputThread *, m_videoOutput));

    m_vehicleLogic = new VehicleLogicThread(this);
    connect(m_vehicleLogic, &VehicleLogicThread::ready, this, &m_main::onVehicleLogicReady);
    m_vehicleLogic->start();

    timCleanup = new QTimer(this);
    timCleanup->setInterval(6 * 3600 * 1000);
    connect(timCleanup, &QTimer::timeout, this, []() { purgeExpiredTrafficData(); });
    QTimer::singleShot(5000, this, []() { purgeExpiredTrafficData(); });
    startOdPpPeriodicScan();
    timCleanup->start();

    qDebug() << "[m_main] 构造完成，子线程异步就绪中";
}

m_main::~m_main()
{
    if (RunLed *led = RunLed::instance()) {
        led->setOff();
    }
    if (timOdPpScan) {
        timOdPpScan->stop();
    }
    // 先停止双路摄像头和视频生产者，再停止 Web，避免 DirectConnection UAF。
    if (m_flow) {
        m_flow->stopVisionProducer();
    }
    if (m_videoOutput) {
        m_videoOutput->stop();
    }
    if (m_screenshot) {
        m_screenshot->stop();
    }
    if (m_webThread) {
        m_webThread->quit();
        m_webThread->wait(3000);
        m_web = nullptr;
    }
    if (m_odPp) {
        m_odPp->stop(5000);
    }
    if (m_rs485Io) {
        m_rs485Io->stop();
    }
    if (m_canIo) {
        m_canIo->stop();
    }
    if (m_vehicleLogic) {
        m_vehicleLogic->stop();
    }
    DataIoWorker::instance()->stop();
}

void m_main::webAppendAppLog(const QString &line)
{
    if (m_web) {
        QMetaObject::invokeMethod(m_web, "appendAppLog", Qt::QueuedConnection,
                                  Q_ARG(QString, line));
    }
}

void m_main::webAppendCanLog(const QString &line)
{
    if (m_web) {
        QMetaObject::invokeMethod(m_web, "appendAppLog", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("[CAN ERROR] %1").arg(line)));
    }
}

void m_main::webAppendRs485Log(const QString &line)
{
    if (m_web) {
        QMetaObject::invokeMethod(m_web, "appendRs485Log", Qt::QueuedConnection,
                                  Q_ARG(QString, line));
    }
}

void m_main::connectRs485TrafficLog()
{
    if (m_rs485TrafficLogConnected || !m_rs485Io) {
        return;
    }
    Rs485Receiver *rs485 = m_rs485Io->receiver();
    if (!rs485) {
        return;
    }
    m_rs485TrafficLogConnected = true;

    // 完整原始帧已在 RS485 线程写 stderr + rs485_rx_*.log；此处只推 Web/UI（Direct，不截断）。
    auto formatRs485HexLine = [](const QString &dir, const QByteArray &data) {
        return QStringLiteral("[%1] %2B %3")
            .arg(dir)
            .arg(data.size())
            .arg(QString::fromLatin1(data.toHex(' ').toUpper()));
    };
    connect(rs485, &Rs485Receiver::trafficLog, this,
            [this, formatRs485HexLine](const QString &dir, const QByteArray &data) {
                const QString line = formatRs485HexLine(dir, data);
                if (m_web) {
                    QMetaObject::invokeMethod(m_web, "appendRs485Log", Qt::QueuedConnection,
                                              Q_ARG(QString, line));
                }
            },
            Qt::DirectConnection);
}

void m_main::tryOpenRs485Port()
{
    if (m_rs485PortOpenRequested || !m_rs485Io || !m_rs485Ready) {
        return;
    }
    m_rs485PortOpenRequested = true;

    if (!m_rs485PortSignalConnected) {
        m_rs485PortSignalConnected = true;
        connect(m_rs485Io, &Rs485IoThread::portOpened, this,
                [this](bool ok, const QString &detail) {
                    if (ok) {
                        fprintf(stderr, "[Boot] RS485 端口就绪: %s\n", qPrintable(detail));
                    } else {
                        fprintf(stderr, "[Boot] RS485 打开失败: %s；2 秒后重试\n",
                                qPrintable(detail));
                        qWarning() << "[m_main] RS485 未打开:" << detail;
                        m_rs485PortOpenRequested = false;
                        QTimer::singleShot(2000, this, &m_main::tryOpenRs485Port);
                    }
                    fflush(stderr);
                },
                Qt::QueuedConnection);
    }

    const QString device = AppPaths::rs485Device();
    fprintf(stderr, "[Boot] 打开 RS485 %s\n", qPrintable(device));
    fflush(stderr);
    m_rs485Io->openPort(device);
    connectRs485TrafficLog();
}

void m_main::tryOpenCanInterface()
{
    if (m_canInterfaceOpenRequested || !m_canIo || !m_canReady) {
        return;
    }
    m_canInterfaceOpenRequested = true;

    connect(m_canIo, &CanIoThread::interfaceOpened, this,
            [this](bool ok, const QString &detail) {
                if (!ok) {
                    fprintf(stderr, "[Boot] CAN 打开失败: %s\n", qPrintable(detail));
                    fflush(stderr);
                    qWarning() << "[m_main] CAN 未打开:" << detail;
                    return;
                }
                fprintf(stderr, "[Boot] CAN 接口就绪: %s\n", qPrintable(detail));
                fflush(stderr);
                QTimer::singleShot(3000, this, [this]() {
                    if (m_flow && m_flow->tboxTimeSendReady()) {
                        resumePendingOdCanSends();
                    }
                });
            },
            Qt::QueuedConnection);

    const QString interfaceName = AppPaths::canInterface();
    fprintf(stderr, "[Boot] 打开 CAN %s\n", qPrintable(interfaceName));
    fflush(stderr);
    m_canIo->openInterface(interfaceName, CanLinkHelper::DefaultBitrate);
}

void m_main::connectFlowLogs()
{
    if (!m_flow || m_flowLogsConnected) {
        return;
    }
    m_flowLogsConnected = true;

    connectRs485TrafficLog();

    if (m_rs485Io) {
        connect(m_rs485Io, &Rs485IoThread::logMessage, m_flow,
                &PassengerFlowController::logMessage, Qt::QueuedConnection);
    }

    if (m_canIo) {
        connect(m_canIo, &CanIoThread::rxLogMessage, m_web, &WebRemoteServer::appendCanRxLog,
                Qt::QueuedConnection);
        connect(m_canIo, &CanIoThread::txLogMessage, m_web, &WebRemoteServer::appendCanTxLog,
                Qt::QueuedConnection);
        auto logCanErr = [this](const QString &err) {
            webAppendCanLog(QStringLiteral("[ERR] %1").arg(err));
        };
        connect(m_canIo, &CanIoThread::errorOccurred, this, logCanErr, Qt::QueuedConnection);
    }

    // 运行日志：不含 CAN/RS485 业务解析行（它们走独立面板）
    connect(m_flow, &PassengerFlowController::logMessage, this,
            [this](const QString &line) {
                if (line.startsWith(QStringLiteral("[站点]"))
                    || line.startsWith(QStringLiteral("[RS485]"))
                    || line.startsWith(QStringLiteral("[CAN] 已解析"))
                    || line.startsWith(QStringLiteral("[CAN RX"))) {
                    return;
                }
                if (m_web) {
                    QMetaObject::invokeMethod(m_web, "appendAppLog", Qt::QueuedConnection,
                                              Q_ARG(QString, line));
                }
            },
            Qt::UniqueConnection);

    // CAN 解析 → Web CAN 日志；RS485 站点解析 → Web RS485 日志
    if (m_vehicleLogic && m_vehicleLogic->stateMachine()) {
        auto *sm = m_vehicleLogic->stateMachine();
        connect(sm, &PassengerVehicleStateMachine::webCanLog, this,
                [this](const QString &line) {
                    if (m_web) {
                        QMetaObject::invokeMethod(m_web, "appendCanRxLog", Qt::QueuedConnection,
                                                  Q_ARG(QString, line));
                    }
                },
                Qt::QueuedConnection);
        connect(sm, &PassengerVehicleStateMachine::webRs485Log, this,
                [this](const QString &line) {
                    if (m_web) {
                        QMetaObject::invokeMethod(m_web, "appendRs485Log", Qt::QueuedConnection,
                                                  Q_ARG(QString, line));
                    }
                },
                Qt::QueuedConnection);
    }

    connect(m_flow, &PassengerFlowController::tboxTimeSendReadyChanged, this,
            [this](bool ready) {
                if (ready) {
                    resumePendingOdCanSends();
                }
            },
            Qt::UniqueConnection);
    if (AppLogger::instance()) {
        connect(AppLogger::instance(), &AppLogger::lineAppended, m_web,
                &WebRemoteServer::appendAppLog, Qt::UniqueConnection);
    }

    connect(m_flow, &PassengerFlowController::errorOccurred, this,
            [this](const QString &err) {
                webAppendAppLog(QStringLiteral("[ERR] %1").arg(err));
            },
            Qt::UniqueConnection);
}

void m_main::connectVideoStreams()
{
    if (!m_videoOutput || !m_web) {
        return;
    }

    // Web JPEG 只连一次
    if (!m_videoStreamsConnected) {
        m_videoStreamsConnected = true;

        // 前/后各自 Direct → Web mailbox，互不经过同一线程编码队列
        if (LaneVideoOutputThread *frontLane = m_videoOutput->frontLane()) {
            if (LaneVideoOutputWorker *worker = frontLane->worker()) {
                connect(worker, &LaneVideoOutputWorker::webJpegReady, m_web,
                        &WebRemoteServer::postWebJpeg, Qt::DirectConnection);
            } else {
                connect(frontLane, &LaneVideoOutputThread::webJpegReady, m_web,
                        &WebRemoteServer::postWebJpeg, Qt::DirectConnection);
            }
        }
        if (LaneVideoOutputThread *rearLane = m_videoOutput->rearLane()) {
            if (LaneVideoOutputWorker *worker = rearLane->worker()) {
                connect(worker, &LaneVideoOutputWorker::webJpegReady, m_web,
                        &WebRemoteServer::postWebJpeg, Qt::DirectConnection);
            } else {
                connect(rearLane, &LaneVideoOutputThread::webJpegReady, m_web,
                        &WebRemoteServer::postWebJpeg, Qt::DirectConnection);
            }
        }
    }
}

void m_main::onVehicleLogicReady()
{
    if (m_rs485Io || !m_vehicleLogic || !m_vehicleLogic->isReady()) {
        return;
    }

    // 状态机就绪即可向 Web 推状态，不等待 CAN/RS485/Flow/模型。
    if (!m_webStatusConnected && m_web && m_vehicleLogic->stateMachine()) {
        m_webStatusConnected = true;
        connect(m_vehicleLogic->stateMachine(),
                &PassengerVehicleStateMachine::vehicleStatusChanged, m_web,
                &WebRemoteServer::setVehicleStatus, Qt::DirectConnection);
        m_vehicleLogic->stateMachine()->notifyUiStatus(true);
    }

    m_rs485Io = new Rs485IoThread(m_vehicleLogic->stateMachine(), this);
    m_canIo = new CanIoThread(m_vehicleLogic->stateMachine(), this);
    connect(m_rs485Io, &Rs485IoThread::ready, this, &m_main::onIoModuleReady);
    connect(m_canIo, &CanIoThread::ready, this, &m_main::onIoModuleReady);
    m_rs485Io->start();
    m_canIo->start();
}

void m_main::onIoModuleReady()
{
    if (m_rs485Io && m_rs485Io->isReady()) {
        m_rs485Ready = true;
        // 不等 CAN/Flow：RS485 就绪立即开串口，避免“一直收不到”
        tryOpenRs485Port();
    }
    if (m_canIo && m_canIo->isReady()) {
        m_canReady = true;
        // CAN RX 不依赖 Flow/模型；worker 就绪后立即开接口。
        tryOpenCanInterface();
    }
    tryCreateFlowController();
}

void m_main::tryCreateFlowController()
{
    if (m_flow || !m_rs485Ready || !m_canReady || !m_vehicleLogic) {
        return;
    }

    m_flow = new PassengerFlowController(m_vehicleLogic->stateMachine(), m_canIo->protocol(), this);
    m_flow->setVideoOutput(m_videoOutput);
    connect(m_vehicleLogic->stateMachine(),
            &PassengerVehicleStateMachine::cropIdsResetRequested, m_screenshot,
            [screenshots = m_screenshot]() { screenshots->requestResetAll(); },
            Qt::DirectConnection);
    if (m_web) {
        QMetaObject::invokeMethod(m_web, "setFlowController", Qt::QueuedConnection,
                                  Q_ARG(PassengerFlowController *, m_flow));
        // WebSocket：DirectConnection 立刻组包发布（禁止 Queued 堆状态、禁止 Blocking 卡住 RX）
        if (!m_webStatusConnected && m_vehicleLogic->stateMachine()) {
            m_webStatusConnected = true;
            connect(m_vehicleLogic->stateMachine(),
                    &PassengerVehicleStateMachine::vehicleStatusChanged, m_web,
                    &WebRemoteServer::setVehicleStatus, Qt::DirectConnection);
        }
    }

    // Web 日志/状态接线
    connectFlowLogs();

    tryStartDeferred();
}

void m_main::tryStartDeferred()
{
    if (m_deferredStarted || !m_flow) {
        return;
    }
    m_deferredStarted = true;
    startDeferred();
}

void m_main::startDeferred()
{
    if (!m_flow) {
        return;
    }

    fprintf(stderr, "[Boot] startDeferred 开始\n");
    fflush(stderr);
    qDebug() << "[m_main] 开始异步初始化 IO / RKNN";

    connect(m_flow, &PassengerFlowController::engineReady, this, &m_main::onEngineReady,
            Qt::UniqueConnection);
    connect(m_flow, &PassengerFlowController::pipelineWorkersStarted, this,
            &m_main::onPipelineWorkersStarted, Qt::UniqueConnection);

    emit ready();
    m_flow->startInitializeAsync();

    qDebug() << "[m_main] 配置文件" << AppPaths::appConfigYamlPath();

    QTimer::singleShot(200, this, [this]() {
        fprintf(stderr, "[Boot] IO open 开始\n");
        fflush(stderr);
        tryOpenRs485Port(); // 若 onIoModuleReady 已开过则跳过
        tryOpenCanInterface(); // 若 onIoModuleReady 已开过则跳过
        fprintf(stderr, "[Boot] IO open 结束\n");
        fflush(stderr);
    });

    fprintf(stderr, "[Boot] startDeferred 结束\n");
    fflush(stderr);
}

void m_main::attachHeadless()
{
    if (m_headlessAttached) {
        connectVideoStreams();
        if (m_flow) {
            connectFlowLogs();
        }
        tryCreateFlowController();
        return;
    }
    m_headlessAttached = true;
    connectVideoStreams();
    if (m_flow) {
        connectFlowLogs();
    }
    tryCreateFlowController();
}

void m_main::onPipelineWorkersStarted()
{
    connectVideoStreams();
}

void m_main::onEngineReady(bool ok)
{
    m_flow->refreshVehicleStatusUi();

    if (ok) {
        webAppendAppLog(QStringLiteral("[客流] 视频与推理引擎就绪"));
    } else {
        webAppendAppLog(QStringLiteral("[客流] 视频已推流（推理模型未加载）"));
    }
}

void m_main::startOdPpPeriodicScan()
{
    m_odPp = new OdPpThread(this);
    connect(m_odPp, &OdPpThread::scanFinished, this,
            &m_main::onOdPpScanFinished, Qt::QueuedConnection);
    m_odPp->start();

    timOdPpScan = new QTimer(this);
    timOdPpScan->setInterval(60000);
    connect(timOdPpScan, &QTimer::timeout, this, &m_main::runOdPpScanAsync);
    QTimer::singleShot(10000, this, &m_main::runOdPpScanAsync);
    timOdPpScan->start();

    const QString startLine =
        QStringLiteral("[od_pp] 后台扫描已启动，间隔 60000 ms，约 10s 后首次扫描，跳过最新行程");
    AppLogger::info(startLine);
    webAppendAppLog(startLine);

    const QString exe = AppPaths::odPpExecutable();
    if (!QFileInfo::exists(exe)) {
        const QString miss =
            QStringLiteral("[od_pp] 可执行文件不存在: %1（请确认部署目录含 od_pp/od_pp）")
                .arg(exe);
        AppLogger::warn(miss);
        webAppendAppLog(miss);
    } else {
        QFile f(exe);
        if (!QFileInfo(exe).isExecutable()) {
            if (f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeGroup
                                 | QFileDevice::ExeOther)) {
                AppLogger::info(QStringLiteral("[od_pp] 已补执行权限: %1").arg(exe));
            } else {
                AppLogger::warn(QStringLiteral(
                    "[od_pp] 无执行权限且无法 chmod，请板端执行: chmod +x %1").arg(exe));
            }
        }
        const QString okLine = QStringLiteral("[od_pp] 可执行文件就绪: %1 (exec=%2)")
                                   .arg(exe)
                                   .arg(QFileInfo(exe).isExecutable() ? QStringLiteral("Y")
                                                                      : QStringLiteral("N"));
        AppLogger::info(okLine);
        webAppendAppLog(okLine);
    }
}

void m_main::resumePendingOdCanSends()
{
    if (!m_flow) {
        return;
    }
    const QStringList pending = OdCanSendRunner::listPendingTrips();
    if (pending.isEmpty()) {
        return;
    }
    AppLogger::info(QStringLiteral("[od_can] 续传待发送趟次 %1").arg(pending.join(QLatin1Char(' '))));
    for (const QString &folder : pending) {
        m_flow->sendOdResultsForTrip(folder);
    }
}

void m_main::runOdPpScanAsync()
{
    if (m_odPpScanRunning) {
        AppLogger::info(QStringLiteral("[od_pp] 上一轮扫描未结束，本轮跳过"));
        return;
    }
    if (!m_odPp || !m_odPp->isRunning()) {
        AppLogger::warn(QStringLiteral("[od_pp] 扫描线程未运行，无法启动本轮扫描"));
        return;
    }
    m_odPpScanRunning = true;
    AppLogger::info(QStringLiteral("[od_pp] 开始本轮扫描…"));
    m_odPp->scan();
}

void m_main::onOdPpScanFinished(const QString &skip, const QStringList &lines, int count,
                                const QStringList &odSuccessFolders)
{
    if (!skip.isEmpty()) {
        const QString skipLine = QStringLiteral("[od_pp] 跳过最新行程 %1").arg(skip);
        AppLogger::info(skipLine);
        webAppendAppLog(skipLine);
    } else {
        const QString noSkip = QStringLiteral("[od_pp] 无活跃行程可跳过（session 可能未就绪）");
        AppLogger::info(noSkip);
        webAppendAppLog(noSkip);
    }
    for (const QString &line : lines) {
        const QString full = QStringLiteral("[od_pp] %1").arg(line);
        AppLogger::info(full);
        webAppendAppLog(full);
    }
    if (count > 0) {
        const QString doneLine = QStringLiteral("[od_pp] 本轮完成 %1 个行程").arg(count);
        AppLogger::info(doneLine);
        webAppendAppLog(doneLine);
    } else if (lines.isEmpty()) {
        const QString idleLine =
            QStringLiteral("[od_pp] 本轮无待处理行程（无其它趟次目录或目录无截图）");
        AppLogger::info(idleLine);
        webAppendAppLog(idleLine);
    }
    if (m_flow) {
        for (const QString &folder : odSuccessFolders) {
            m_flow->sendOdResultsForTrip(folder);
        }
        for (const QString &folder : OdCanSendRunner::listPendingTrips()) {
            if (!odSuccessFolders.contains(folder)) {
                m_flow->sendOdResultsForTrip(folder);
            }
        }
    }
    m_odPpScanRunning = false;
}
