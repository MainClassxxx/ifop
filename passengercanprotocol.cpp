#include "passengercanprotocol.h"
#include "canmanager.h"
#include "odrunner.h"
#include "apppaths.h"
#include "systemhealth.h"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>
#include <QThread>
#include <QTimer>

namespace {

constexpr quint16 kJ1939SpeedNotAvailable = 0xFFFFu;
constexpr quint16 kJ1939SpeedMaxValid = 0xFAFFu;
/** 同一组 OD：od_info1→10ms→od_info2，连发次数及两次之间的间隔 */
constexpr int kOdPairRepeatTimes = 5;
constexpr int kOdInfo1ToInfo2IntervalMs = 10;
constexpr int kOdPairRepeatIntervalMs = 20;
/** 一组发完后，再隔这么久发下一组 */
constexpr int kOdPairGroupIntervalMs = 5000;
/** 站点客流汇总：前门+后门成对连发次数，以及对与对之间的间隔 */
constexpr int kTripSummaryRepeatTimes = 5;
constexpr int kTripSummaryIntervalMs = 20;

quint16 readLeU16(const QByteArray &payload, int offset)
{
    if (offset < 0 || offset + 1 >= payload.size()) {
        return 0;
    }
    return static_cast<quint8>(payload.at(offset))
        | (static_cast<quint16>(static_cast<quint8>(payload.at(offset + 1))) << 8);
}

} // namespace

bool PassengerCanProtocol::isMonitoredVehicleRxId(quint32 canId)
{
    switch (canId & 0x1FFFFFFFu) {
    case kTco1SpeedId:
    case kIpkSwitchId:
    case kDisplayGearId:
    case kDoorStateId:
    case kTimeId:
        return true;
    default:
        return false;
    }
}

bool PassengerCanProtocol::parseTco1Speed(const QByteArray &payload, double *speedKmhOut)
{
    if (payload.size() < 8 || !speedKmhOut) {
        return false;
    }

    const quint16 raw = readLeU16(payload, 6);
    if (raw >= kJ1939SpeedMaxValid && raw != kJ1939SpeedNotAvailable) {
        return false;
    }
    if (raw == kJ1939SpeedNotAvailable) {
        return false;
    }

    *speedKmhOut = static_cast<double>(raw) / 256.0;
    return true;
}

bool PassengerCanProtocol::parseIpkTurnSignals(const QByteArray &payload, bool *leftOut,
                                               bool *rightOut)
{
    if (payload.isEmpty()) {
        return false;
    }

    const quint8 flags = static_cast<quint8>(payload.at(0));
    if (leftOut) {
        *leftOut = (flags & 0x01) != 0;
    }
    if (rightOut) {
        *rightOut = (flags & 0x02) != 0;
    }
    return true;
}

bool PassengerCanProtocol::parseDisplayGear(const QByteArray &payload, quint8 *gearRawOut)
{
    if (payload.isEmpty() || !gearRawOut) {
        return false;
    }

    *gearRawOut = static_cast<quint8>(payload.at(0));
    return true;
}

QString PassengerCanProtocol::gearTextFromRaw(quint8 raw)
{
    switch (raw) {
    case 0:
        return QStringLiteral("P");
    case 1:
        return QStringLiteral("R");
    case 2:
        return QStringLiteral("N");
    case 3:
        return QStringLiteral("D");
    case 4:
        return QStringLiteral("M");
    default:
        return QStringLiteral("0x%1").arg(raw, 2, 16, QChar('0'));
    }
}

PassengerCanProtocol::ParsedDoorState
PassengerCanProtocol::parseDoorState(const QByteArray &payload)
{
    ParsedDoorState result;
    if (payload.isEmpty()) {
        return result;
    }

    const quint8 b0 = static_cast<quint8>(payload.at(0));
    result.frontState = (b0 & 0x0C) >> 2;
    result.rearState = (b0 & 0x30) >> 4;
    result.valid = true;
    return result;
}

PassengerCanProtocol::ParsedTBoxTime
PassengerCanProtocol::parseTBoxTime(const QByteArray &payload)
{
    ParsedTBoxTime result;
    if (payload.size() < 6) {
        return result;
    }

    result.year = 2000 + static_cast<quint8>(payload.at(0));
    result.month = static_cast<quint8>(payload.at(1));
    result.day = static_cast<quint8>(payload.at(2));
    result.hour = static_cast<quint8>(payload.at(3));
    result.minute = static_cast<quint8>(payload.at(4));
    result.second = static_cast<quint8>(payload.at(5));
    result.valid = true;
    return result;
}

QString PassengerCanProtocol::formatTBoxTime(const ParsedTBoxTime &time)
{
    if (!time.valid) {
        return QString();
    }
    return QStringLiteral("%1-%2-%3 %4:%5:%6")
        .arg(time.year, 4, 10, QChar('0'))
        .arg(time.month, 2, 10, QChar('0'))
        .arg(time.day, 2, 10, QChar('0'))
        .arg(time.hour, 2, 10, QChar('0'))
        .arg(time.minute, 2, 10, QChar('0'))
        .arg(time.second, 2, 10, QChar('0'));
}

void PassengerCanProtocol::setBitsLe(QByteArray *payload, int startBit, int bitLen,
                                     quint32 rawValue)
{
    if (!payload || payload->size() < 8 || startBit < 0 || bitLen <= 0 || startBit + bitLen > 64) {
        return;
    }

    for (int i = 0; i < bitLen; ++i) {
        const int absoluteBit = startBit + i;
        const int byteIndex = absoluteBit / 8;
        const int bitIndex = absoluteBit % 8;
        quint8 byte = static_cast<quint8>(payload->at(byteIndex));
        if ((rawValue >> i) & 0x01u) {
            byte = static_cast<quint8>(byte | (1u << bitIndex));
        } else {
            byte = static_cast<quint8>(byte & ~(1u << bitIndex));
        }
        (*payload)[byteIndex] = static_cast<char>(byte);
    }
}

quint32 PassengerCanProtocol::boundedRaw(int value, quint32 maxValue)
{
    if (value <= 0) {
        return 0;
    }
    const quint32 raw = static_cast<quint32>(value);
    return raw > maxValue ? maxValue : raw;
}

bool parseOdByteList(const QString &inside, QByteArray *out)
{
    if (!out) {
        return false;
    }
    out->clear();
    for (const QString &part :
         inside.split(QLatin1Char(','),
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
                      Qt::SkipEmptyParts
#else
                      QString::SkipEmptyParts
#endif
                      )) {
        bool ok = false;
        const int value = part.trimmed().toInt(&ok);
        if (!ok || value < 0 || value > 255) {
            return false;
        }
        out->append(static_cast<char>(value & 0xff));
    }
    return out->size() == 8;
}

QList<PassengerCanProtocol::OdResultPair>
PassengerCanProtocol::parseOdResultFile(const QString &path, QString *errorOut)
{
    QList<OdResultPair> pairs;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法打开 %1").arg(path);
        }
        return pairs;
    }

    static const QRegularExpression lineRe(
        QStringLiteral(R"(^od_info([12]):\s*\[([0-9,\s]+)\]\s*$)"));

    OdResultPair pending;
    bool hasInfo1 = false;

    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty()) {
            continue;
        }
        const QRegularExpressionMatch match = lineRe.match(line);
        if (!match.hasMatch()) {
            continue;
        }
        const int which = match.captured(1).toInt();
        QByteArray payload;
        if (!parseOdByteList(match.captured(2), &payload)) {
            if (errorOut) {
                *errorOut = QStringLiteral("无效 OD 字节行: %1").arg(line);
            }
            return {};
        }
        if (which == 1) {
            if (hasInfo1 && !pending.info2.isEmpty()) {
                pairs.append(pending);
            }
            pending = OdResultPair{};
            pending.info1 = payload;
            hasInfo1 = true;
            pending.info2.clear();
        } else if (which == 2 && hasInfo1) {
            pending.info2 = payload;
            pairs.append(pending);
            pending = OdResultPair{};
            hasInfo1 = false;
        }
    }

    if (pairs.isEmpty() && errorOut) {
        *errorOut = QStringLiteral("未解析到 OD 帧: %1").arg(path);
    }
    return pairs;
}

QByteArray PassengerCanProtocol::packDoorSummary(int totalIn, int totalOut, int passengerNum,
                                                 int oH, int oM, int oS,
                                                 int cH, int cM, int cS) const
{
    QByteArray d(8, 0);
    setBitsLe(&d, 0, 7, boundedRaw(m_zdxh, 0x7f));
    setBitsLe(&d, 7, 1, m_sxx & 0x01u);
    setBitsLe(&d, 8, 5, boundedRaw(oH, 23));
    setBitsLe(&d, 13, 6, boundedRaw(oM, 59));
    setBitsLe(&d, 19, 6, boundedRaw(oS, 59));
    setBitsLe(&d, 25, 7, boundedRaw(totalIn, 0x7f));
    setBitsLe(&d, 32, 5, boundedRaw(cH, 23));
    setBitsLe(&d, 37, 6, boundedRaw(cM, 59));
    setBitsLe(&d, 43, 6, boundedRaw(cS, 59));
    setBitsLe(&d, 49, 7, boundedRaw(totalOut, 0x7f));

    // 原始 Excel 中 Passenger_Num 与下车人数 bit49..55 冲突；当前项目沿用工程约定，
    // 将车内人数放在 byte7(bit56..63)，前门帧有效，后门帧传 0。
    setBitsLe(&d, 56, 8, boundedRaw(passengerNum, 0xff));
    return d;
}

PassengerCanProtocol::PassengerCanProtocol(CanTxManager *can, QObject *parent)
    : QObject(parent)
    , m_can(can)
{
}

bool PassengerCanProtocol::sendExtendedRepeated(quint32 canId, const QByteArray &payload, int times,
                                                const QString &tag)
{
    if (!m_can) {
        return false;
    }
    for (int i = 0; i < times; ++i) {
        if (!m_can->sendFrame(canId, payload, true)) {
            return false;
        }
        Q_UNUSED(tag);
        QThread::msleep(10);
    }
    return true;
}

bool PassengerCanProtocol::sendFrontRearPairRepeated(const QByteArray &front,
                                                     const QByteArray &rear, int times,
                                                     int intervalMs)
{
    if (!m_can || times <= 0) {
        return false;
    }
    for (int i = 0; i < times; ++i) {
        if (!m_can->sendFrame(kFrontSummaryId, front, true)) {
            return false;
        }
        if (!m_can->sendFrame(kRearSummaryId, rear, true)) {
            return false;
        }
        if (i + 1 < times && intervalMs > 0) {
            QThread::msleep(intervalMs);
        }
    }
    return true;
}

void PassengerCanProtocol::postTripSummaryRequest(TripSummaryRequest request)
{
    setStationInfo(request.sxx, request.zdxh);
    const bool ok = sendTripSummary(request.frontUp, request.frontDown, request.rearUp,
                                    request.rearDown, request.totalNum, request.foH, request.foM,
                                    request.foS, request.fcH, request.fcM, request.fcS, request.roH,
                                    request.roM, request.roS, request.rcH, request.rcM,
                                    request.rcS);
    emit tripSummarySent(ok);
}

void PassengerCanProtocol::postOdResultFile(const QString &tripFolderName, const QString &path,
                                            int repeatEach)
{
    sendOdResultFile(tripFolderName, path, repeatEach);
}

bool PassengerCanProtocol::sendOneOdPair(const OdResultPair &pair, int repeatEach)
{
    Q_UNUSED(repeatEach);
    if (!m_can || pair.info1.size() != 8 || pair.info2.size() != 8) {
        return false;
    }
    for (int i = 0; i < kOdPairRepeatTimes; ++i) {
        if (!m_can->sendFrame(kOdInfo1Id, pair.info1, true)) {
            return false;
        }
        QThread::msleep(kOdInfo1ToInfo2IntervalMs);
        if (!m_can->sendFrame(kOdInfo2Id, pair.info2, true)) {
            return false;
        }
        if (i + 1 < kOdPairRepeatTimes) {
            QThread::msleep(kOdPairRepeatIntervalMs);
        }
    }
    return true;
}

bool PassengerCanProtocol::sendOdTransferComplete(int totalPairs, int repeatEach)
{
    QByteArray d(8, 0);
    setBitsLe(&d, 0, 2, 1); // PFS Normal
    setBitsLe(&d, 56, 8, boundedRaw(totalPairs, 0xff));
    return sendExtendedRepeated(kPfsStatusId, d, repeatEach, QStringLiteral("od_can_complete"));
}

bool PassengerCanProtocol::sendHealthHeartbeat()
{
    if (!m_can) {
        return false;
    }

    const SystemHealth::Flags flags = SystemHealth::snapshot();
    const quint8 byte0 = flags.byte0();
    const quint8 fault = flags.faultCode();
    const quint16 uptime = SystemHealth::uptimeSeconds();

    QByteArray d(8, 0);
    setBitsLe(&d, 0, 8, byte0);
    setBitsLe(&d, 16, 8, m_healthSeq);
    setBitsLe(&d, 24, 16, uptime);
    setBitsLe(&d, 40, 8, fault);

    const quint8 seq = m_healthSeq;
    const bool ok = m_can->sendFrame(kHealthId, d, true, false);
    if (ok) {
        ++m_healthSeq;
        if (!m_healthByte0Known || byte0 != m_lastHealthByte0) {
            m_healthByte0Known = true;
            m_lastHealthByte0 = byte0;
            emit logMessage(QStringLiteral("[CAN] 运行状态 0x%1 flags=0x%2 fault=%3 seq=%4")
                                .arg(kHealthId, 0, 16)
                                .arg(byte0, 2, 16, QLatin1Char('0'))
                                .arg(fault)
                                .arg(static_cast<int>(seq)));
        }
        return true;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_lastHealthFailLogMs == 0 || now - m_lastHealthFailLogMs >= 10000) {
        m_lastHealthFailLogMs = now;
        emit logMessage(QStringLiteral("[CAN] 运行状态心跳发送失败"));
    }
    return false;
}

bool PassengerCanProtocol::sendTripSummary(int frontUp, int frontDown, int rearUp, int rearDown,
                                           int totalNum,
                                           int foH, int foM, int foS, int fcH, int fcM, int fcS,
                                           int roH, int roM, int roS, int rcH, int rcM, int rcS)
{
    const QByteArray front = packDoorSummary(frontUp, frontDown, qAbs(totalNum),
                                             foH, foM, foS, fcH, fcM, fcS);
    const QByteArray rear = packDoorSummary(rearUp, rearDown, 0,
                                            roH, roM, roS, rcH, rcM, rcS);
    const bool ok = sendFrontRearPairRepeated(front, rear, kTripSummaryRepeatTimes,
                                              kTripSummaryIntervalMs);
    if (ok) {
        emit logMessage(QStringLiteral("[CAN] 客流汇总 前 up=%1 down=%2 | 后 up=%3 down=%4 | total=%5")
                            .arg(frontUp)
                            .arg(frontDown)
                            .arg(rearUp)
                            .arg(rearDown)
                            .arg(totalNum));
    } else {
        emit logMessage(QStringLiteral("[CAN] 客流汇总发送失败 前 up=%1 down=%2 | 后 up=%3 down=%4")
                            .arg(frontUp)
                            .arg(frontDown)
                            .arg(rearUp)
                            .arg(rearDown));
    }
    return ok;
}

int PassengerCanProtocol::sendOdResultFile(const QString &tripFolderName, const QString &path,
                                           int repeatEach)
{
    if (tripFolderName.isEmpty()) {
        emit logMessage(QStringLiteral("[CAN] OD 发送失败: 缺少趟次名"));
        return 0;
    }
    if (repeatEach <= 0) {
        repeatEach = 1;
    }

    QString error;
    const QList<OdResultPair> pairs = parseOdResultFile(path, &error);
    if (pairs.isEmpty()) {
        emit logMessage(QStringLiteral("[CAN] OD 发送失败: %1").arg(error));
        return 0;
    }

    const qint64 sourceSize = QFileInfo(path).size();
    OdCanSendRunner::State state = OdCanSendRunner::loadState(tripFolderName);
    if (state.complete && state.sourceSize == sourceSize && state.totalPairs == pairs.size()) {
        emit logMessage(QStringLiteral("[CAN] OD 已完成，跳过 %1").arg(tripFolderName));
        return pairs.size();
    }

    if (state.sourceSize != sourceSize || state.totalPairs != pairs.size()) {
        state = OdCanSendRunner::State{};
    }
    state.totalPairs = pairs.size();
    state.sourceSize = sourceSize;

    const int total = pairs.size();
    int startIndex = state.nextIndex;
    if (startIndex < 0) {
        startIndex = 0;
    }
    if (startIndex > total) {
        startIndex = total;
    }

    const bool fromPaceTimer = m_odFromPaceTimer;
    m_odFromPaceTimer = false;
    if (m_odPacePending) {
        return startIndex;
    }

    if (!fromPaceTimer && startIndex > 0 && startIndex < total) {
        emit logMessage(QStringLiteral("[CAN] OD 续传 %1 从第 %2/%3 组")
                            .arg(tripFolderName)
                            .arg(startIndex + 1)
                            .arg(total));
    } else if (startIndex >= total && !state.complete) {
        emit logMessage(QStringLiteral("[CAN] OD 数据已发完，补发完成帧 %1").arg(tripFolderName));
    }

    if (startIndex < total) {
        if (!sendOneOdPair(pairs.at(startIndex), repeatEach)) {
            state.nextIndex = startIndex;
            state.complete = false;
            OdCanSendRunner::saveState(tripFolderName, state);
            emit logMessage(QStringLiteral("[CAN] OD 发送中断 %1 第 %2/%3 组，下次续传")
                                .arg(tripFolderName)
                                .arg(startIndex + 1)
                                .arg(total));
            return startIndex;
        }
        state.nextIndex = startIndex + 1;
        OdCanSendRunner::saveState(tripFolderName, state);
        emit logMessage(QStringLiteral("[CAN] OD 已发送 %1 第 %2/%3 组（od_info1+od_info2 ×%4）")
                            .arg(tripFolderName)
                            .arg(startIndex + 1)
                            .arg(total)
                            .arg(kOdPairRepeatTimes));

        if (state.nextIndex < total) {
            m_odPacePending = true;
            emit logMessage(QStringLiteral("[CAN] OD %1 ms 后发送第 %2/%3 组")
                                .arg(kOdPairGroupIntervalMs)
                                .arg(state.nextIndex + 1)
                                .arg(total));
            QTimer::singleShot(kOdPairGroupIntervalMs, this,
                               [this, tripFolderName, path, repeatEach]() {
                                   m_odPacePending = false;
                                   m_odFromPaceTimer = true;
                                   sendOdResultFile(tripFolderName, path, repeatEach);
                               });
            return state.nextIndex;
        }
    }

    if (!sendOdTransferComplete(total, repeatEach)) {
        state.complete = false;
        OdCanSendRunner::saveState(tripFolderName, state);
        emit logMessage(QStringLiteral("[CAN] OD 完成帧发送失败 %1，下次仅补发 0x%2")
                            .arg(tripFolderName)
                            .arg(kPfsStatusId, 0, 16));
        return total;
    }

    state.complete = true;
    OdCanSendRunner::saveState(tripFolderName, state);
    OdCanSendRunner::markDone(tripFolderName);
    emit logMessage(QStringLiteral("[CAN] OD 全部完成 %1 → %2 组 + 完成帧 0x%3")
                        .arg(tripFolderName)
                        .arg(total)
                        .arg(kPfsStatusId, 0, 16));
    return total;
}
