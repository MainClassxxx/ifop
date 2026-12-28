#include "rs485receiver.h"
#include "serialportmanager.h"
#include "appconfig.h"
#include "apppaths.h"
#include "rs485protocol.h"
#include "vehiclegobals.h"
#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QSerialPort>
#include <QTextStream>
#include <QTimer>
#include <QtGlobal>
#include <cstdio>

namespace {
    constexpr qint32 kRs485Baud9600 = 9600;
    constexpr qint32 kRs485Baud19200 = 19200;
    constexpr int kDefaultGarbledBytes = 256;
    constexpr int kNonTuohuaSwitchFrameStreak = 2;
    constexpr int kMinNonTuohuaFrameBytes = 8;
    constexpr int kMaxNonTuohuaHoldBytes = 64;
    constexpr int kMaxBastongResyncHoldBytes = 128;

    int garbledThresholdBytes()
    {
        return kDefaultGarbledBytes;
    }

    /** 完整原始帧：stderr + 当日 rs485_rx 日志，不截断、不走 Queued */
    void logCompleteRawRs485Frame(const QByteArray &frame)
    {
        if (!AppConfig::instance().logRs485Enabled()) {
            return;
        }
        const QByteArray hex = frame.toHex(' ').toUpper();
        fprintf(stderr, "[RS485][RX] %dB %s\n", frame.size(), hex.constData());
        fflush(stderr);

        AppPaths::ensureDir(AppPaths::logsDir());
        const QDate canDay = VehicleGlobals::canDate();
        const QString dayKey =
            canDay.isValid() ? canDay.toString(QStringLiteral("yyyyMMdd"))
                             : QStringLiteral("pending");
        const QString path =
            AppPaths::joinPath(AppPaths::logsDir(),
                               QStringLiteral("rs485_rx_%1.log").arg(dayKey));
        QFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            QTextStream out(&file);
            const QDateTime canNow = VehicleGlobals::canDateTime();
            out << (canNow.isValid()
                        ? canNow.toString(QStringLiteral("yyyy-MM-dd hh:mm:ss.zzz"))
                        : QStringLiteral("----no-can-time----"))
                << " [RX] " << frame.size() << "B "
                << QString::fromLatin1(hex) << '\n';
        }
    }

} // namespace

Rs485Receiver::LinkMode Rs485Receiver::linkModeForProtocol(Rs485ProtocolMode mode)
{
    switch (mode) {
    case Rs485ProtocolMode::Tuohua:
        return LinkMode::Tuohua;
    case Rs485ProtocolMode::Bastong:
    default:
        return LinkMode::Bastong;
    }
}

Rs485Receiver::Rs485Receiver(SerialPortManager *serial, QObject *parent)
    : QObject(parent)
    , m_serial(serial)
    , m_linkMode(linkModeFromSerial())
{
    if (!m_serial) {
        return;
    }
    connect(m_serial, &SerialPortManager::readyRead, this, &Rs485Receiver::onSerialReadyRead);
    connect(m_serial, &SerialPortManager::errorOccurred, this, &Rs485Receiver::onSerialError);
}

void Rs485Receiver::syncLinkModeFromSerial()
{
    m_linkMode = linkModeFromSerial();
    if (m_linkMode == LinkMode::Tuohua) {
        Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode::Tuohua);
    } else if (m_linkMode == LinkMode::Bastong) {
        Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode::Bastong);
    }

    AppConfig::instance().ensureReady();
    m_baudLocked = AppConfig::instance().rs485BaudLocked();

    qDebug() << "[RS485] 链路同步 波特率" << m_serial->rs485BaudRate()
             << Rs485ProtocolRegistry::protocolLabel()
             << "linkMode" << static_cast<int>(m_linkMode)
             << "locked" << m_baudLocked;
}

Rs485Receiver::LinkMode Rs485Receiver::linkModeFromSerial() const
{
    if (!m_serial) {
        return LinkMode::AutoDetect;
    }
    SerialPortManager *serial = m_serial;
    if (serial->rs485BaudRate() == kRs485Baud19200) {
        return LinkMode::Tuohua;
    }
    if (serial->rs485BaudRate() == kRs485Baud9600) {
        return LinkMode::Bastong;
    }

    if (serial->rs485BaudRate() > 0) {
        return linkModeForProtocol(serial->rs485ProtocolMode());
    }

    AppConfig::instance().ensureReady();
    return linkModeForProtocol(AppConfig::instance().rs485ProtocolMode());
}

bool Rs485Receiver::shouldParseBastong() const
{
    if (!m_serial) {
        return false;
    }
    const qint32 baud = m_serial->rs485BaudRate();
    if (baud == kRs485Baud19200) {
        return false;
    }
    if (baud == kRs485Baud9600) {
        return true;
    }
    return m_linkMode != LinkMode::Tuohua;
}

bool Rs485Receiver::shouldParseTuohua() const
{
    const qint32 baud = m_serial->rs485BaudRate();
    if (baud == kRs485Baud19200) {
        return true;
    }
    if (baud == kRs485Baud9600) {
        return false;
    }
    return m_linkMode != LinkMode::Bastong;
}

bool Rs485Receiver::shouldTrackNonTuohuaFrames() const
{
    return m_serial->rs485BaudRate() == kRs485Baud19200 && !m_baudLocked;
}

void Rs485Receiver::noteNonTuohuaFrame(const QByteArray &sample)
{
    if (!shouldTrackNonTuohuaFrames()) {
        return;
    }

    ++m_nonTuohuaFrameStreak;
    qDebug() << "[RS485] 非拓华帧计数" << m_nonTuohuaFrameStreak << '/'
             << kNonTuohuaSwitchFrameStreak
             << sample.left(12).toHex(' ').toUpper();

    if (m_nonTuohuaFrameStreak < kNonTuohuaSwitchFrameStreak) {
        return;
    }

    if (activateBastongLink()) {
        m_nonTuohuaFrameStreak = 0;
    }
}

bool Rs485Receiver::consumeNonTuohuaFrame()
{
    if (m_rxBuffer.isEmpty() || static_cast<quint8>(m_rxBuffer.at(0)) == 0x7E) {
        return false;
    }

    if (static_cast<quint8>(m_rxBuffer.at(0)) == 0xA5) {
        QByteArray frame;
        if (!Rs485BastongProtocol::tryExtractFrame(m_rxBuffer, frame)) {
            return false;
        }
        noteNonTuohuaFrame(frame);
        return true;
    }

    const int next7E = m_rxBuffer.indexOf(char(0x7E), 1);
    if (next7E >= kMinNonTuohuaFrameBytes) {
        const QByteArray chunk = m_rxBuffer.left(next7E);
        noteNonTuohuaFrame(chunk);
        m_rxBuffer.remove(0, next7E);
        return true;
    }

    if (next7E < 0 && m_rxBuffer.size() >= kMaxNonTuohuaHoldBytes) {
        const QByteArray chunk = m_rxBuffer.left(kMaxNonTuohuaHoldBytes);
        noteNonTuohuaFrame(chunk);
        m_rxBuffer.remove(0, kMaxNonTuohuaHoldBytes);
        return true;
    }

    if (next7E > 0 && next7E < kMinNonTuohuaFrameBytes) {
        m_rxBuffer.remove(0, 1);
        return true;
    }

    return false;
}

void Rs485Receiver::resetRxPipelineAfterLinkSwitch()
{
    m_rxBuffer.clear();
    m_nonTuohuaFrameStreak = 0;
    m_garbledBytesSinceValid = 0;
    m_serial->drainRs485Input();
}

bool Rs485Receiver::discardLeadingGarbageForBastong()
{
    if (m_rxBuffer.isEmpty()) {
        return false;
    }

    const quint8 lead = static_cast<quint8>(m_rxBuffer.at(0));
    if (lead == 0xA5) {
        return false;
    }

    if (lead == 0x7E && m_rxBuffer.size() >= 9) {
        const int payloadLen = (static_cast<quint8>(m_rxBuffer.at(5)) << 8)
            | static_cast<quint8>(m_rxBuffer.at(6));
        const int frameLen = 9 + payloadLen;
        if (payloadLen >= 0 && payloadLen <= 512 && m_rxBuffer.size() >= frameLen
            && static_cast<quint8>(m_rxBuffer.at(frameLen - 1)) == 0x7F) {
            qDebug() << "[RS485] 9600 模式丢弃残留拓华帧" << frameLen << "B";
            m_rxBuffer.remove(0, frameLen);
            return true;
        }
    }

    const int nextBastongSync = m_rxBuffer.indexOf(QByteArray::fromHex("A55A"));
    if (nextBastongSync > 0) {
        qDebug() << "[RS485] 9600 模式跳过" << nextBastongSync << "B 对齐巴士通帧头";
        m_rxBuffer.remove(0, nextBastongSync);
        return true;
    }

    if (nextBastongSync < 0 && m_rxBuffer.size() >= kMaxBastongResyncHoldBytes) {
        const int drop = m_rxBuffer.size() - 1;
        qDebug() << "[RS485] 9600 模式未找到巴士通帧头，丢弃" << drop << "B";
        m_rxBuffer.remove(0, drop);
        return true;
    }

    if (lead != 0xA5) {
        m_rxBuffer.remove(0, 1);
        return true;
    }

    return false;
}

void Rs485Receiver::onSerialError(QSerialPort::SerialPortError error)
{
    if (error != QSerialPort::ResourceError) {
        return;
    }

    SerialPortManager *serial = m_serial;
    const QString port = serial->getPortName();
    const qint32 baud = serial->rs485BaudRate();
    if (port.isEmpty() || baud <= 0) {
        return;
    }

    qWarning() << "[RS485] 串口异常，2s 后重连" << port << baud;
    QTimer::singleShot(2000, this, [serial, port, baud]() {
        if (serial->isOpen()) {
            return;
        }
        if (serial->openRs485Port(port, baud, Rs485ProtocolRegistry::activeProtocolMode())) {
            qDebug() << "[RS485] 重连成功" << port;
        }
    });
}

void Rs485Receiver::onSerialReadyRead()
{
    const QByteArray chunk = m_serial->readAll();
    if (chunk.isEmpty()) {
        return;
    }

    // 不在此处 trafficLog：UART 常按 32B 分片到达，会把「半帧」刷到 Web/UI。
    // 完整帧在 processBastongFrames / processTuohuaFrames 抽出后再打 [RX]。
    emit rawDataReceived(chunk);
    m_rxBuffer.append(chunk);
    const bool sawValidFrame = processBuffer();
    maybeSwitchBaudForGarbled(chunk.size(), sawValidFrame);
}

bool Rs485Receiver::processBuffer()
{
    bool sawValidFrame = false;
    while (!m_rxBuffer.isEmpty()) {
        const quint8 lead = static_cast<quint8>(m_rxBuffer.at(0));
        if (lead == 0x7E) {
            if (!shouldParseTuohua()) {
                if (shouldParseBastong()) {
                    if (!discardLeadingGarbageForBastong()) {
                        break;
                    }
                    continue;
                }
                qDebug() << "[RS485] 忽略拓华帧 波特率"
                         << m_serial->rs485BaudRate();
                m_rxBuffer.remove(0, 1);
                continue;
            }
            bool local = false;
            if (!processTuohuaFrames(&local)) {
                break;
            }
            if (local) {
                sawValidFrame = true;
            }
            continue;
        }

        if (shouldTrackNonTuohuaFrames()) {
            if (!consumeNonTuohuaFrame()) {
                break;
            }
            continue;
        }

        if (lead == 0xA5 && shouldParseBastong()) {
            bool local = false;
            if (!processBastongFrames(&local)) {
                break;
            }
            if (local) {
                sawValidFrame = true;
            }
            continue;
        }

        if (shouldParseBastong()) {
            if (!discardLeadingGarbageForBastong()) {
                break;
            }
            continue;
        }

        m_rxBuffer.remove(0, 1);
    }
    return sawValidFrame;
}

bool Rs485Receiver::processBastongFrames(bool *sawValidFrameOut)
{
    bool sawValidFrame = false;
    if (m_rxBuffer.isEmpty() || static_cast<quint8>(m_rxBuffer.at(0)) != 0xA5) {
        if (sawValidFrameOut) {
            *sawValidFrameOut = false;
        }
        return false;
    }

    QByteArray frame;
    if (!Rs485BastongProtocol::tryExtractFrame(m_rxBuffer, frame)) {
        if (sawValidFrameOut) {
            *sawValidFrameOut = false;
        }
        return false;
    }

    sawValidFrame = true;
    m_nonTuohuaFrameStreak = 0;

    // 完整原始帧：立即打全量 hex（不截断），再解析
    logCompleteRawRs485Frame(frame);
    emit trafficLog(QStringLiteral("RX"), frame);

    lockBaudAfterCompleteFrame(frame);

    // 第 7 字节：01=上下行切换；02=站点（到了/下一站）；11=线路结束
    if (Rs485BastongProtocol::isStationFrame(frame)) {
        const auto station = Rs485BastongProtocol::parseStationFrame(frame);
        if (station.valid) {
            if (m_linkMode == LinkMode::AutoDetect) {
                m_linkMode = LinkMode::Bastong;
                Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode::Bastong);
            }
            const char *tag = "巴士通站点";
            if (station.kind == StationBroadcastKind::DirectionSwitch) {
                tag = "巴士通上下行切换";
            } else if (station.kind == StationBroadcastKind::Terminal) {
                tag = "巴士通线路结束";
            } else if (station.kind == StationBroadcastKind::NextStop) {
                tag = "巴士通下一站";
            } else if (station.kind == StationBroadcastKind::Arriving
                       || station.kind == StationBroadcastKind::Origin) {
                tag = "巴士通到站";
            }
            emitStation(station, tag);
        }
    }

    if (sawValidFrameOut) {
        *sawValidFrameOut = sawValidFrame;
    }
    return true;
}

bool Rs485Receiver::processTuohuaFrames(bool *sawValidFrameOut)
{
    bool sawValidFrame = false;
    if (m_rxBuffer.isEmpty() || static_cast<quint8>(m_rxBuffer.at(0)) != 0x7E) {
        if (sawValidFrameOut) {
            *sawValidFrameOut = false;
        }
        return false;
    }

    QByteArray frame;
    if (!Rs485TuohuaProtocol::tryExtractFrame(m_rxBuffer, frame)) {
        if (sawValidFrameOut) {
            *sawValidFrameOut = false;
        }
        return false;
    }

    sawValidFrame = true;
    m_nonTuohuaFrameStreak = 0;

    logCompleteRawRs485Frame(frame);
    emit trafficLog(QStringLiteral("RX"), frame);

    lockBaudAfterCompleteFrame(frame);

    qDebug() << "[RS485] 拓华帧"
             << Rs485TuohuaProtocol::debugFrameSummary(frame);

    if (Rs485TuohuaProtocol::isStatusFrame(frame)) {
        const auto station = Rs485TuohuaProtocol::parseStatusFrame(frame);
        if (station.valid) {
            if (m_linkMode == LinkMode::AutoDetect) {
                m_linkMode = LinkMode::Tuohua;
                Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode::Tuohua);
            }
            const char *tag = "拓华到站";
            if (station.kind == StationBroadcastKind::NextStop) {
                tag = "拓华下一站";
            } else if (station.kind == StationBroadcastKind::Origin) {
                tag = "拓华起点";
            } else if (station.kind == StationBroadcastKind::Terminal) {
                tag = station.stationNo == 0 ? "拓华线路结束" : "拓华终点站";
            }
            emitStation(station, tag);
        }
    }

    if (sawValidFrameOut) {
        *sawValidFrameOut = sawValidFrame;
    }
    return true;
}

void Rs485Receiver::emitStation(const Rs485ParsedStationInfo &station,
                            const char *protocolTag)
{
    const QString dir =
        (station.upDown & 1) ? QStringLiteral("下行") : QStringLiteral("上行");
    QString action;
    switch (station.kind) {
    case StationBroadcastKind::NextStop:
        action = QStringLiteral("发送客流");
        break;
    case StationBroadcastKind::Arriving:
    case StationBroadcastKind::Origin:
        action = QStringLiteral("开始统计与截图");
        break;
    case StationBroadcastKind::DirectionSwitch:
        action = QStringLiteral("上下行切换/换程");
        break;
    case StationBroadcastKind::Terminal:
        action = QStringLiteral("终点站/换程");
        break;
    default:
        action = QStringLiteral("已解析");
        break;
    }
    const QString line = station.stationNo > 0
        ? QStringLiteral("[RS485] %1 %2 站序%3 %4 | %5")
              .arg(QString::fromUtf8(protocolTag), dir)
              .arg(station.stationNo)
              .arg(station.announcement.isEmpty() ? QStringLiteral("-") : station.announcement,
                   action)
        : QStringLiteral("[RS485] %1 %2 | %3")
              .arg(QString::fromUtf8(protocolTag),
                   station.announcement.isEmpty() ? QStringLiteral("-") : station.announcement,
                   action);
    fprintf(stderr, "%s\n", qPrintable(line));
    fflush(stderr);
    qDebug().noquote() << line;
    emit bastongStationReceived(station);
}

void Rs485Receiver::persistLinkConfig()
{
    if (!m_serial) {
        return;
    }
    // 内存立即更新；YAML 走 DataIoWorker，避免 RX 线程同步写 eMMC 卡死收数
    AppConfig::instance().lockRs485Link(m_serial->rs485BaudRate(),
                                        Rs485ProtocolRegistry::activeProtocolMode());
}

void Rs485Receiver::lockBaudAfterCompleteFrame(const QByteArray &frame)
{
    if (m_baudLocked) {
        return;
    }

    SerialPortManager *serial = m_serial;
    const qint32 baud = serial->rs485BaudRate();

    if (baud == kRs485Baud19200 && Rs485TuohuaProtocol::isCompleteFrame(frame)) {
        m_linkMode = LinkMode::Tuohua;
        Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode::Tuohua);
        markValidLink();
        return;
    }

    if (baud == kRs485Baud9600 && Rs485BastongProtocol::isCompleteFrame(frame)) {
        m_linkMode = LinkMode::Bastong;
        Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode::Bastong);
        markValidLink();
    }
}

void Rs485Receiver::markValidLink()
{
    m_garbledBytesSinceValid = 0;
    m_nonTuohuaFrameStreak = 0;
    if (m_baudLocked) {
        return;
    }

    m_baudLocked = true;
    persistLinkConfig();
    fprintf(stderr, "[RS485] 锁定波特率 %d %s（已异步写 config.yaml）\n",
            static_cast<int>(m_serial->rs485BaudRate()),
            qPrintable(Rs485ProtocolRegistry::protocolLabel()));
    fflush(stderr);
}

void Rs485Receiver::maybeSwitchBaudForGarbled(int chunkSize, bool sawValidFrame)
{
    if (sawValidFrame || m_baudLocked || m_baudAutoSwitched) {
        return;
    }

    m_garbledBytesSinceValid += chunkSize;
    if (m_garbledBytesSinceValid < garbledThresholdBytes()) {
        return;
    }

    switchToAlternateBaud();
}

bool Rs485Receiver::switchToAlternateBaud()
{
    if (m_baudLocked || m_baudAutoSwitched) {
        return false;
    }

    SerialPortManager *serial = m_serial;
    const qint32 current = serial->rs485BaudRate();
    const qint32 next = (current == kRs485Baud19200) ? kRs485Baud9600 : kRs485Baud19200;

    qWarning() << "[RS485] 收到" << m_garbledBytesSinceValid
               << "字节仍无法解析有效帧（乱码），波特率" << current
               << "→" << next << "（仅切换一次）";

    const Rs485ProtocolMode protocol = (next == kRs485Baud19200)
        ? Rs485ProtocolMode::Tuohua
        : Rs485ProtocolMode::Bastong;

    if (!serial->openRs485Port(serial->getPortName(), next, protocol)) {
        return false;
    }

    m_linkMode = linkModeForProtocol(protocol);
    m_baudAutoSwitched = true;
    resetRxPipelineAfterLinkSwitch();
    syncLinkModeFromSerial();
    return true;
}

bool Rs485Receiver::activateBastongLink()
{
    if (m_baudLocked) {
        return false;
    }

    SerialPortManager *serial = m_serial;
    qWarning() << "[RS485] 连续" << kNonTuohuaSwitchFrameStreak
               << "帧非拓华，切换 9600 + 巴士通并锁定写入配置";

    if (!serial->openRs485Port(serial->getPortName(), kRs485Baud9600,
                           Rs485ProtocolMode::Bastong)) {
        return false;
    }

    m_linkMode = LinkMode::Bastong;
    Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode::Bastong);
    m_baudAutoSwitched = true;
    resetRxPipelineAfterLinkSwitch();
    markValidLink();
    return true;
}
