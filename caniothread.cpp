#include "caniothread.h"
#include "passengercanprotocol.h"
#include "passengercaningress.h"
#include "passengervehiclestatemachine.h"
#include "logthread.h"
#include "systemhealth.h"
#include <QFile>
#include <QMetaObject>
#include <QTimer>

CanRxWorker::CanRxWorker(PassengerVehicleStateMachine *stateMachine, QObject *parent)
    : QObject(parent)
    , m_stateMachine(stateMachine)
{
}

void CanRxWorker::setup()
{
    m_rx = new CanRxManager();
    m_ingress = new PassengerCanIngress(m_rx, m_stateMachine, this);
    m_ingress->attach();

    connect(m_rx, &CanRxManager::logMessage, this, &CanRxWorker::logMessage);
    connect(m_rx, &CanRxManager::errorOccurred, this, &CanRxWorker::errorOccurred);
    connect(m_rx, &CanRxManager::socketOpened, this, &CanRxWorker::socketOpened);
    connect(m_ingress, &PassengerCanIngress::logMessage, this, &CanRxWorker::logMessage);

    emit ready();
}

void CanRxWorker::shutdown()
{
    delete m_ingress;
    m_ingress = nullptr;
    if (m_rx) {
        m_rx->closeSocket();
    }
    delete m_rx;
    m_rx = nullptr;
}

void CanRxWorker::openSocket(const QString &interfaceName)
{
    if (!m_rx) {
        emit socketOpened(false, QStringLiteral("CAN RX 未就绪"));
        return;
    }
    m_rx->openSocket(interfaceName);
}

void CanRxWorker::reconnectSocket()
{
    if (m_rx) {
        m_rx->reconnectSocket();
    }
}

CanTxWorker::CanTxWorker(QObject *parent)
    : QObject(parent)
{
}

void CanTxWorker::setup()
{
    m_tx = new CanTxManager();
    m_proto = new PassengerCanProtocol(m_tx);

    connect(m_tx, &CanTxManager::logMessage, this, &CanTxWorker::logMessage);
    connect(m_tx, &CanTxManager::errorOccurred, this, &CanTxWorker::errorOccurred);
    connect(m_tx, &CanTxManager::socketOpened, this, &CanTxWorker::socketOpened);
    connect(m_tx, &CanTxManager::socketOpened, this, [this](bool ok, const QString &) {
        if (ok) {
            startHealthTimer();
        } else {
            stopHealthTimer();
        }
    });
    connect(m_tx, &CanTxManager::linkRestored, this, &CanTxWorker::linkRestored);
    connect(m_proto, &PassengerCanProtocol::logMessage, this, &CanTxWorker::logMessage);
    connect(m_proto, &PassengerCanProtocol::tripSummarySent, this, &CanTxWorker::tripSummarySent);

    m_healthTimer = new QTimer(this);
    m_healthTimer->setInterval(1000);
    connect(m_healthTimer, &QTimer::timeout, this, &CanTxWorker::onHealthTick);

    emit ready();
}

void CanTxWorker::shutdown()
{
    stopHealthTimer();
    if (m_tx) {
        m_tx->closeSocket();
    }
    delete m_proto;
    m_proto = nullptr;
    delete m_tx;
    m_tx = nullptr;
}

void CanTxWorker::startHealthTimer()
{
    if (!m_healthTimer) {
        return;
    }
    if (!m_healthTimer->isActive()) {
        emit logMessage(QStringLiteral("[CAN] 运行状态心跳 0x18F72487 1 Hz 已启动"));
        m_healthTimer->start();
    }
    onHealthTick();
}

void CanTxWorker::stopHealthTimer()
{
    if (m_healthTimer) {
        m_healthTimer->stop();
    }
}

void CanTxWorker::onHealthTick()
{
    if (m_tx) {
        SystemHealth::setCanTxOpen(m_tx->isOpen());
        if (!m_interfaceName.isEmpty()) {
            bool linkUp = false;
            QFile oper(QStringLiteral("/sys/class/net/%1/operstate").arg(m_interfaceName));
            if (oper.open(QIODevice::ReadOnly | QIODevice::Text)) {
                linkUp = oper.readAll().trimmed() == QByteArrayLiteral("up");
            } else {
                linkUp = CanLinkHelper::isInterfaceOperUp(m_interfaceName);
            }
            SystemHealth::setCanLinkUp(linkUp);
        }
    }
    if (!m_proto || !m_tx || !m_tx->isOpen()) {
        return;
    }
    m_proto->sendHealthHeartbeat();
}

void CanTxWorker::prepareLinkAndOpen(const QString &interfaceName, int bitrate)
{
    m_interfaceName = interfaceName;
    if (!m_tx) {
        emit linkPrepared(false, QStringLiteral("CAN TX 未就绪"), QString(), interfaceName,
                          bitrate);
        emit socketOpened(false, QStringLiteral("CAN TX 未就绪"));
        return;
    }

    QString linkDetail;
    QString statusLine;
    const bool linkOk =
        CanLinkHelper::ensureLinkUp(interfaceName, bitrate, &linkDetail, &statusLine);
    SystemHealth::setCanLinkUp(linkOk);
    emit linkPrepared(linkOk, linkDetail, statusLine, interfaceName, bitrate);
    if (!linkOk) {
        emit socketOpened(false, linkDetail);
        return;
    }

    m_tx->setInterfaceName(interfaceName);
    m_tx->setBitrate(bitrate);
    m_tx->openSocket(interfaceName);
}

void CanTxWorker::openSocket(const QString &interfaceName, int bitrate)
{
    m_interfaceName = interfaceName;
    if (!m_tx) {
        emit socketOpened(false, QStringLiteral("CAN TX 未就绪"));
        return;
    }
    m_tx->setInterfaceName(interfaceName);
    m_tx->setBitrate(bitrate);
    m_tx->openSocket(interfaceName);
}

void CanTxWorker::reconnectSocket()
{
    if (m_tx) {
        m_tx->reconnectSocket();
    }
}

CanIoThread::CanIoThread(PassengerVehicleStateMachine *stateMachine, QObject *parent)
    : QObject(parent)
    , m_stateMachine(stateMachine)
{
}

CanIoThread::~CanIoThread()
{
    stop();
}

CanRxManager *CanIoThread::canRxManager() const
{
    return m_rxWorker ? m_rxWorker->rxManager() : nullptr;
}

PassengerCanProtocol *CanIoThread::protocol() const
{
    return m_txWorker ? m_txWorker->protocol() : nullptr;
}

void CanIoThread::start()
{
    if (m_running) {
        return;
    }

    m_rxWorker = new CanRxWorker(m_stateMachine);
    m_txWorker = new CanTxWorker();

    m_rxWorker->moveToThread(&m_rxThread);
    m_txWorker->moveToThread(&m_txThread);

    connect(&m_rxThread, &QThread::finished, m_rxWorker, &QObject::deleteLater);
    connect(&m_txThread, &QThread::finished, m_txWorker, &QObject::deleteLater);

    connect(m_rxWorker, &CanRxWorker::ready, this, &CanIoThread::onWorkerReady);
    connect(m_txWorker, &CanTxWorker::ready, this, &CanIoThread::onWorkerReady);
    connect(m_rxWorker, &CanRxWorker::logMessage, this, &CanIoThread::logMessage);
    connect(m_txWorker, &CanTxWorker::logMessage, this, &CanIoThread::logMessage);
    connect(m_rxWorker, &CanRxWorker::logMessage, this, &CanIoThread::rxLogMessage);
    connect(m_txWorker, &CanTxWorker::logMessage, this, &CanIoThread::txLogMessage);
    connect(m_rxWorker, &CanRxWorker::logMessage, LogThread::instance(),
            &LogThread::appendCanRx, Qt::DirectConnection);
    connect(m_txWorker, &CanTxWorker::logMessage, LogThread::instance(),
            &LogThread::appendCanTx, Qt::DirectConnection);
    connect(m_rxWorker, &CanRxWorker::errorOccurred, this, &CanIoThread::errorOccurred);
    connect(m_txWorker, &CanTxWorker::errorOccurred, this, &CanIoThread::errorOccurred);
    connect(m_txWorker, &CanTxWorker::tripSummarySent, this, &CanIoThread::tripSummarySent);
    connect(m_rxWorker, &CanRxWorker::socketOpened, this, &CanIoThread::onRxSocketOpened);
    connect(m_txWorker, &CanTxWorker::socketOpened, this, &CanIoThread::onTxSocketOpened);
    connect(m_txWorker, &CanTxWorker::linkRestored, this, &CanIoThread::onTxLinkRestored);
    connect(m_txWorker, &CanTxWorker::linkPrepared, this, &CanIoThread::onLinkPrepared);

    m_running = true;
    m_rxWorkerReady = false;
    m_txWorkerReady = false;

    connect(&m_rxThread, &QThread::started, m_rxWorker, &CanRxWorker::setup,
            Qt::DirectConnection);
    connect(&m_txThread, &QThread::started, m_txWorker, &CanTxWorker::setup,
            Qt::DirectConnection);
    m_rxThread.start();
    m_txThread.start();
}

void CanIoThread::stop()
{
    if (!m_running) {
        return;
    }

    if (m_rxWorker) {
        QMetaObject::invokeMethod(m_rxWorker, "shutdown", Qt::QueuedConnection);
    }
    if (m_txWorker) {
        QMetaObject::invokeMethod(m_txWorker, "shutdown", Qt::QueuedConnection);
    }

    // wait() 仅在应用退出/析构 stop 路径使用。
    m_rxThread.quit();
    m_txThread.quit();
    m_rxThread.wait(5000);
    m_txThread.wait(5000);

    m_rxWorker = nullptr;
    m_txWorker = nullptr;
    m_running = false;
    m_ready = false;
    m_rxWorkerReady = false;
    m_txWorkerReady = false;
}

void CanIoThread::onWorkerReady()
{
    if (sender() == m_rxWorker) {
        m_rxWorkerReady = true;
    } else if (sender() == m_txWorker) {
        m_txWorkerReady = true;
    }
    tryEmitReady();
}

void CanIoThread::tryEmitReady()
{
    if (m_ready || !m_rxWorkerReady || !m_txWorkerReady) {
        return;
    }
    m_ready = true;
    emit ready();
}

void CanIoThread::openInterface(const QString &interfaceName, int bitrate)
{
    m_openInterfaceName = interfaceName;
    m_openBitrate = bitrate;
    m_rxSocketReported = false;
    m_txSocketReported = false;
    m_rxSocketOk = false;
    m_txSocketOk = false;
    m_lastLinkOk = false;
    m_rxOpenError.clear();
    m_txOpenError.clear();

    if (!m_rxWorker || !m_txWorker) {
        emit interfaceOpened(false, QStringLiteral("CAN worker 未就绪"));
        return;
    }

    // ip link 可能阻塞数秒，必须在 TX 线程执行，避免卡住主线程 WebSocket
    QMetaObject::invokeMethod(m_txWorker, "prepareLinkAndOpen", Qt::QueuedConnection,
                              Q_ARG(QString, interfaceName), Q_ARG(int, bitrate));
}

void CanIoThread::onLinkPrepared(bool ok, const QString &linkDetail, const QString &statusLine,
                                 const QString &interfaceName, int bitrate)
{
    Q_UNUSED(bitrate);
    Q_UNUSED(interfaceName);
    m_lastLinkOk = ok;
    if (!statusLine.isEmpty()) {
        emit logMessage(statusLine);
    }
    if (ok) {
        emit logMessage(QStringLiteral("CAN %1 UP @ %2 kbps")
                            .arg(m_openInterfaceName)
                            .arg(m_openBitrate / 1000));
        // 不在此处开 RX：与 TX openSocket 并发 createDevice 会在板端偶发 segfault。
        // RX 改由 onTxSocketOpened 串行启动。
    } else {
        emit logMessage(QStringLiteral("CAN 未就绪: %1 (需 root: sudo ip link set %2 up)")
                            .arg(linkDetail, m_openInterfaceName));
        emit errorOccurred(linkDetail);
        m_rxSocketReported = true;
        m_rxSocketOk = false;
        m_rxOpenError = linkDetail;
        tryFinishInterfaceOpen();
    }
}

void CanIoThread::onRxSocketOpened(bool ok, const QString &detail)
{
    m_rxSocketReported = true;
    m_rxSocketOk = ok;
    if (!ok) {
        m_rxOpenError = detail;
    }
    tryFinishInterfaceOpen();
}

void CanIoThread::onTxSocketOpened(bool ok, const QString &detail)
{
    m_txSocketReported = true;
    m_txSocketOk = ok;
    if (!ok) {
        m_txOpenError = detail;
        m_rxSocketReported = true;
        m_rxSocketOk = false;
        if (m_rxOpenError.isEmpty()) {
            m_rxOpenError = detail;
        }
        tryFinishInterfaceOpen();
        return;
    }

    // TX 就绪后再开 RX，避免双线程同时碰 QCanBus 插件
    if (m_lastLinkOk && m_rxWorker && !m_rxSocketReported) {
        QMetaObject::invokeMethod(m_rxWorker, "openSocket", Qt::QueuedConnection,
                                  Q_ARG(QString, m_openInterfaceName));
    } else if (!m_rxSocketReported) {
        m_rxSocketReported = true;
        m_rxSocketOk = false;
        m_rxOpenError = QStringLiteral("CAN link 未就绪，跳过 RX");
        tryFinishInterfaceOpen();
    }
}

void CanIoThread::tryFinishInterfaceOpen()
{
    if (!m_rxSocketReported || !m_txSocketReported) {
        return;
    }

    const bool ok = m_lastLinkOk && m_rxSocketOk && m_txSocketOk;
    QString detail = m_openInterfaceName;
    if (!ok) {
        if (!m_rxSocketOk) {
            detail = m_rxOpenError;
        } else if (!m_txSocketOk) {
            detail = m_txOpenError;
        }
    }

    if (ok) {
        emit logMessage(QStringLiteral("CAN 双 socket 就绪 (RX/TX 解耦): %1").arg(m_openInterfaceName));
    }

    emit interfaceOpened(ok, detail);
}

void CanIoThread::onTxLinkRestored(const QString &interfaceName)
{
    Q_UNUSED(interfaceName);
    if (m_rxWorker) {
        QMetaObject::invokeMethod(m_rxWorker, "reconnectSocket", Qt::QueuedConnection);
    }
}
