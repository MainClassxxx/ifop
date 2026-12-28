#include "canmanager.h"
#include "apppaths.h"
#include "passengercanprotocol.h"
#include "systemhealth.h"
#include <QCanBus>
#include <QCanBusDevice>
#include <QCanBusFrame>
#include <QDateTime>
#include <QDebug>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <cstdio>

namespace {
/** QCanBus 插件在部分板端非线程安全；RX/TX 并发 createDevice 会偶发 segfault */
QMutex &canBusCreateMutex()
{
    static QMutex mutex;
    return mutex;
}
} // namespace

bool CanLinkHelper::runIpCommand(const QStringList &args, QString *detail)
{
    QProcess proc;
    proc.start(QStringLiteral("ip"), args);
    if (!proc.waitForFinished(2000)) {
        if (detail) {
            *detail = QStringLiteral("ip %1 超时").arg(args.join(QLatin1Char(' ')));
        }
        return false;
    }
    const QString errOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    if (proc.exitCode() != 0) {
        if (detail) {
            *detail = errOut.isEmpty()
                          ? QStringLiteral("ip %1 失败 exit=%2")
                                .arg(args.join(QLatin1Char(' ')))
                                .arg(proc.exitCode())
                          : errOut;
        }
        return false;
    }
    return true;
}

QString CanLinkHelper::linkShowSummary(const QString &interfaceName)
{
    QProcess proc;
    proc.start(QStringLiteral("ip"), {QStringLiteral("-details"),
                                      QStringLiteral("link"),
                                      QStringLiteral("show"),
                                      interfaceName});
    if (!proc.waitForFinished(3000)) {
        return QString();
    }
    return QString::fromUtf8(proc.readAllStandardOutput());
}

bool CanLinkHelper::isInterfacePresent(const QString &interfaceName)
{
    const QString info = linkShowSummary(interfaceName);
    if (info.isEmpty()) {
        return false;
    }
    return !info.contains(QStringLiteral("does not exist"), Qt::CaseInsensitive);
}

bool CanLinkHelper::isInterfaceOperUp(const QString &interfaceName)
{
    const QString info = linkShowSummary(interfaceName);
    if (info.contains(QStringLiteral("state UP"), Qt::CaseInsensitive)
        || info.contains(QStringLiteral("<UP,"), Qt::CaseInsensitive)
        || info.contains(QStringLiteral(",UP,"), Qt::CaseInsensitive)
        || info.contains(QStringLiteral(",UP>"), Qt::CaseInsensitive)) {
        return true;
    }
    return info.contains(QStringLiteral("ERROR-ACTIVE"), Qt::CaseInsensitive);
}

bool CanLinkHelper::setupSocketCanLink(const QString &interfaceName, int bitrate, QString *detail)
{
    // 仅 CAN TX 线程调用；无跨线程互斥锁。
    if (!isInterfacePresent(interfaceName)) {
        if (detail) {
            *detail = QStringLiteral("接口 %1 不存在，请检查驱动/设备树").arg(interfaceName);
        }
        return false;
    }

    runIpCommand({QStringLiteral("link"), QStringLiteral("set"), interfaceName,
                  QStringLiteral("down")},
                 nullptr);

    const QString br = QString::number(bitrate);
    const QList<QStringList> modes = {
        {QStringLiteral("link"), QStringLiteral("set"), interfaceName,
         QStringLiteral("type"), QStringLiteral("can"), QStringLiteral("bitrate"), br,
         QStringLiteral("fd"), QStringLiteral("off")},
        {QStringLiteral("link"), QStringLiteral("set"), interfaceName,
         QStringLiteral("type"), QStringLiteral("can"), QStringLiteral("bitrate"), br,
         QStringLiteral("sample-point"), QStringLiteral("0.875"), QStringLiteral("fd"),
         QStringLiteral("off")},
        {QStringLiteral("link"), QStringLiteral("set"), interfaceName,
         QStringLiteral("type"), QStringLiteral("can"), QStringLiteral("bitrate"), br,
         QStringLiteral("dbitrate"), QStringLiteral("2000000"), QStringLiteral("fd"),
         QStringLiteral("on"), QStringLiteral("restart-ms"), QStringLiteral("100")},
    };

    QString lastDetail;
    for (const QStringList &typeArgs : modes) {
        QString modeDetail;
        if (!runIpCommand(typeArgs, &modeDetail)) {
            lastDetail = modeDetail;
            qWarning() << "[CAN] 模式失败:" << typeArgs.mid(6).join(QLatin1Char(' '))
                       << modeDetail;
            continue;
        }

        QString upDetail;
        if (runIpCommand({QStringLiteral("link"), QStringLiteral("set"), interfaceName,
                          QStringLiteral("up")},
                         &upDetail)
            && isInterfaceOperUp(interfaceName)) {
            qDebug() << "[CAN] link mode ok:"
                     << typeArgs.mid(6).join(QLatin1Char(' '));
            return true;
        }
        lastDetail = upDetail;
        runIpCommand({QStringLiteral("link"), QStringLiteral("set"), interfaceName,
                      QStringLiteral("down")},
                     nullptr);
    }

    if (detail) {
        *detail = lastDetail.isEmpty()
                      ? QStringLiteral("CAN FD 接口 up 失败，请 sudo scripts/can-init.sh")
                      : lastDetail;
    }
    return false;
}

bool CanLinkHelper::ensureLinkUp(const QString &interfaceName, int bitrate, QString *detail,
                                 QString *statusLine)
{
    if (isInterfaceOperUp(interfaceName)) {
        return true;
    }

    QString localDetail;
    if (!setupSocketCanLink(interfaceName, bitrate, &localDetail)) {
        if (detail) {
            *detail = localDetail;
        }
        return false;
    }

    if (statusLine) {
        *statusLine = QStringLiteral("CAN %1 已拉起 (UP) %2 kbps")
                          .arg(interfaceName)
                          .arg(bitrate / 1000);
    }
    return true;
}

CanRxManager::CanRxManager(QObject *parent)
    : QObject(parent)
{
}

CanRxManager::~CanRxManager()
{
    closeSocket();
}

bool CanRxManager::createAndConnectDevice()
{
    QString errorString;
    {
        QMutexLocker lock(&canBusCreateMutex());
        m_device = QCanBus::instance()->createDevice(QStringLiteral("socketcan"),
                                                     m_interfaceName,
                                                     &errorString);
    }
    if (!m_device) {
        m_lastError = errorString;
        return false;
    }

    connect(m_device, &QCanBusDevice::framesReceived,
            this, &CanRxManager::onFramesReceived);
    connect(m_device, &QCanBusDevice::errorOccurred,
            this, &CanRxManager::onError);

    if (!m_device->connectDevice()) {
        m_lastError = m_device->errorString();
        delete m_device;
        m_device = nullptr;
        return false;
    }

    return true;
}

bool CanRxManager::openSocket(const QString &interfaceName)
{
    closeSocket();
    m_interfaceName = interfaceName;

    fprintf(stderr, "[CAN] RX open %s …\n", qPrintable(interfaceName));
    fflush(stderr);
    if (!createAndConnectDevice()) {
        fprintf(stderr, "[CAN] RX open 失败: %s\n", qPrintable(m_lastError));
        fflush(stderr);
        SystemHealth::setCanRxOpen(false);
        emit errorOccurred(m_lastError);
        emit socketOpened(false, m_lastError);
        return false;
    }

    SystemHealth::setCanRxOpen(true);
    fprintf(stderr, "[CAN] RX socket 已连接: %s\n", qPrintable(interfaceName));
    fflush(stderr);
    emit logMessage(QStringLiteral("CAN RX socket 已连接: %1").arg(interfaceName));
    emit socketOpened(true, interfaceName);
    return true;
}

void CanRxManager::closeSocket()
{
    SystemHealth::setCanRxOpen(false);
    if (!m_device) {
        return;
    }
    if (m_device->state() == QCanBusDevice::ConnectedState) {
        m_device->disconnectDevice();
    }
    delete m_device;
    m_device = nullptr;
}

bool CanRxManager::reconnectSocket()
{
    closeSocket();
    if (!createAndConnectDevice()) {
        emit errorOccurred(m_lastError);
        return false;
    }
    SystemHealth::setCanRxOpen(true);
    emit logMessage(QStringLiteral("CAN RX socket 已重连: %1").arg(m_interfaceName));
    return true;
}

bool CanRxManager::isOpen() const
{
    return m_device && m_device->state() == QCanBusDevice::ConnectedState;
}

void CanRxManager::onFramesReceived()
{
    drainFrames();
}

void CanRxManager::drainFrames()
{
    if (!m_device) {
        return;
    }

    // 必须尽量抽干：只读一批就返回时，若总线随后空闲，Qt 可能不再发 framesReceived，
    // 表现为“只解析了一次”。
    constexpr int kYieldEvery = 128;
    int processed = 0;
    while (m_device->framesAvailable()) {
        const QCanBusFrame frame = m_device->readFrame();
        ++processed;
        if (frame.frameType() != QCanBusFrame::DataFrame) {
            if (processed >= kYieldEvery) {
                QMetaObject::invokeMethod(this, "drainFrames", Qt::QueuedConnection);
                return;
            }
            continue;
        }

        // 屏蔽 SocketCAN/Qt 可能带上的标志位，避免只匹配到第一帧
        const quint32 frameId = frame.frameId() & 0x1FFFFFFFu;
        if (!PassengerCanProtocol::isMonitoredVehicleRxId(frameId)) {
            if (processed >= kYieldEvery) {
                QMetaObject::invokeMethod(this, "drainFrames", Qt::QueuedConnection);
                return;
            }
            continue;
        }

        const QByteArray payload = frame.payload();
        ++m_rxMonitoredCount;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (m_lastRxLogMs == 0 || now - m_lastRxLogMs >= 1000) {
            m_lastRxLogMs = now;
            const QString line =
                QStringLiteral("[CAN RX id=0x%1 %2 (monitored=%3)]")
                    .arg(frameId, 0, 16)
                    .arg(QString::fromLatin1(payload.toHex(' ').toUpper()))
                    .arg(m_rxMonitoredCount);
            // 先打 stderr，避免后续 signal 链崩溃时看不到 RX 证据
            fprintf(stderr, "%s\n", qPrintable(line));
            fflush(stderr);
            emit logMessage(line);
        }
        emit frameReceived(frameId, payload, frame.hasExtendedFrameFormat());

        if (processed >= kYieldEvery) {
            QMetaObject::invokeMethod(this, "drainFrames", Qt::QueuedConnection);
            return;
        }
    }
}

void CanRxManager::onError(QCanBusDevice::CanBusError error)
{
    if (!m_device || error == QCanBusDevice::NoError) {
        return;
    }
    m_lastError = m_device->errorString();
    emit errorOccurred(m_lastError);
}

CanTxManager::CanTxManager(QObject *parent)
    : QObject(parent)
{
}

CanTxManager::~CanTxManager()
{
    closeSocket();
}

bool CanTxManager::createAndConnectDevice()
{
    QString errorString;
    {
        QMutexLocker lock(&canBusCreateMutex());
        m_device = QCanBus::instance()->createDevice(QStringLiteral("socketcan"),
                                                     m_interfaceName,
                                                     &errorString);
    }
    if (!m_device) {
        m_lastError = errorString;
        return false;
    }

    connect(m_device, &QCanBusDevice::errorOccurred,
            this, &CanTxManager::onError);

    if (!m_device->connectDevice()) {
        m_lastError = m_device->errorString();
        delete m_device;
        m_device = nullptr;
        return false;
    }

    return true;
}

bool CanTxManager::openSocket(const QString &interfaceName)
{
    closeSocket();
    m_interfaceName = interfaceName;

    if (!createAndConnectDevice()) {
        emit errorOccurred(m_lastError);
        emit socketOpened(false, m_lastError);
        return false;
    }

    SystemHealth::setCanTxOpen(true);
    emit logMessage(QStringLiteral("CAN TX socket 已连接: %1").arg(interfaceName));
    emit socketOpened(true, interfaceName);
    return true;
}

void CanTxManager::closeSocket()
{
    SystemHealth::setCanTxOpen(false);
    if (!m_device) {
        return;
    }
    if (m_device->state() == QCanBusDevice::ConnectedState) {
        m_device->disconnectDevice();
    }
    delete m_device;
    m_device = nullptr;
}

bool CanTxManager::reconnectSocket()
{
    closeSocket();
    if (!createAndConnectDevice()) {
        emit errorOccurred(m_lastError);
        return false;
    }
    SystemHealth::setCanTxOpen(true);
    emit logMessage(QStringLiteral("CAN TX socket 已重连: %1").arg(m_interfaceName));
    return true;
}

bool CanTxManager::isOpen() const
{
    return m_device && m_device->state() == QCanBusDevice::ConnectedState;
}

void CanTxManager::onError(QCanBusDevice::CanBusError error)
{
    if (!m_device || error == QCanBusDevice::NoError) {
        return;
    }
    m_lastError = m_device->errorString();
    emit errorOccurred(m_lastError);
}

bool CanTxManager::tryRecoverLinkAndReconnect()
{
    QString detail;
    QString statusLine;
    if (!CanLinkHelper::ensureLinkUp(m_interfaceName, m_bitrate, &detail, &statusLine)) {
        m_lastError = detail;
        SystemHealth::setCanLinkUp(false);
        return false;
    }
    SystemHealth::setCanLinkUp(true);
    if (!statusLine.isEmpty()) {
        emit logMessage(statusLine);
    }
    if (!reconnectSocket()) {
        return false;
    }
    emit linkRestored(m_interfaceName);
    return true;
}

bool CanTxManager::sendFrame(quint32 canId, const QByteArray &payload, bool extended,
                             bool emitError)
{
    // 仅 CAN TX 线程调用（postTripSummaryRequest / postOdResultFile / 心跳 Queued 入本线程）。
    if (!extended && payload.size() > 8) {
        m_lastError = QStringLiteral("经典 CAN 载荷超过 8 字节");
        if (emitError) {
            emit errorOccurred(m_lastError);
        }
        return false;
    }
    if (!m_device) {
        m_lastError = QStringLiteral("CAN TX 未打开");
        if (emitError) {
            emit errorOccurred(m_lastError);
        }
        return false;
    }

    auto tryWrite = [&]() -> bool {
        QCanBusFrame frame(canId, payload);
        frame.setExtendedFrameFormat(extended);
        return m_device->writeFrame(frame);
    };

    if (!tryWrite()) {
        m_lastError = m_device->errorString();

        const bool linkDown = m_lastError.contains(QStringLiteral("down"), Qt::CaseInsensitive)
            || m_lastError.contains(QStringLiteral("Network is down"), Qt::CaseInsensitive);

        if (linkDown) {
            qWarning() << "[CAN] TX 失败 (链路 DOWN)，尝试重新 up:" << m_lastError;
            if (tryRecoverLinkAndReconnect() && tryWrite()) {
                if (emitError) {
                    emit logMessage(QStringLiteral("CAN TX id=0x%1 data=%2 (恢复后)")
                                        .arg(canId, 0, 16)
                                        .arg(QString(payload.toHex(' ').toUpper())));
                }
                return true;
            }
            m_lastError = QStringLiteral("%1；拉起失败: %2。请执行: sudo ip link set %3 type can bitrate %4 && sudo ip link set %3 up")
                              .arg(m_device ? m_device->errorString() : QStringLiteral("unknown"),
                                   m_lastError,
                                   m_interfaceName)
                              .arg(m_bitrate);
        }

        if (emitError) {
            emit errorOccurred(m_lastError);
        }
        return false;
    }

    return true;
}
