#include "rs485protocol.h"
#include <QDebug>
#include <QMetaType>
#include <QTextCodec>
#include <atomic>

QString rs485BroadcastKindText(StationBroadcastKind kind)
{
    switch (kind) {
    case StationBroadcastKind::NextStop:
        return QStringLiteral("next_stop");
    case StationBroadcastKind::Arriving:
        return QStringLiteral("arriving");
    case StationBroadcastKind::Origin:
        return QStringLiteral("origin");
    case StationBroadcastKind::Terminal:
        return QStringLiteral("terminal");
    case StationBroadcastKind::DirectionSwitch:
        return QStringLiteral("direction_switch");
    default:
        return QStringLiteral("unknown");
    }
}


namespace {

std::atomic<Rs485ProtocolMode> g_activeProtocolMode{Rs485ProtocolMode::Bastong};

} // namespace

void Rs485ProtocolRegistry::setActiveProtocolMode(Rs485ProtocolMode mode)
{
    g_activeProtocolMode.store(mode, std::memory_order_release);
}

Rs485ProtocolMode Rs485ProtocolRegistry::activeProtocolMode()
{
    return g_activeProtocolMode.load(std::memory_order_acquire);
}

QString Rs485ProtocolRegistry::protocolModeToken(Rs485ProtocolMode mode)
{
    switch (mode) {
    case Rs485ProtocolMode::Tuohua:
        return QStringLiteral("tuohua");
    case Rs485ProtocolMode::Bastong:
    default:
        return QStringLiteral("bastong");
    }
}

Rs485ProtocolMode Rs485ProtocolRegistry::protocolModeFromToken(const QString &token)
{
    const QString normalized = token.trimmed().toLower();
    if (normalized == QStringLiteral("tuohua")
        || normalized == QStringLiteral("7e")
        || normalized == QStringLiteral("frame7e")) {
        return Rs485ProtocolMode::Tuohua;
    }
    return Rs485ProtocolMode::Bastong;
}

QString Rs485ProtocolRegistry::protocolLabel()
{
    if (activeProtocolMode() == Rs485ProtocolMode::Tuohua) {
        return QStringLiteral("拓华 RS485");
    }
    return QStringLiteral("巴士通 485");
}


namespace {

/** GBK「到了」 */
constexpr char kGbkArrived[] = "\xB5\xBD\xC1\xCB";
/** GBK「下一站」 */
constexpr char kGbkNextStop[] = "\xCF\xC2\xD2\xBB\xD5\xBE";
/** GBK「起点站」 */
constexpr char kGbkOrigin[] = "\xC6\xF0\xB5\xE3\xD5\xBE";

/** 巴士通帧同步字 0xA5 0x5A（小端长度字段紧随其后） */
constexpr quint8 kBastongSyncByte0 = 0xA5;
constexpr quint8 kBastongSyncByte1 = 0x5A;

bool startsWithBastongFrame(const QByteArray &data)
{
    return data.size() >= 2
        && static_cast<quint8>(data.at(0)) == kBastongSyncByte0
        && static_cast<quint8>(data.at(1)) == kBastongSyncByte1;
}

int bastongDeclaredLength(const QByteArray &data)
{
    if (data.size() < 4) {
        return -1;
    }
    return static_cast<quint8>(data.at(2))
        | (static_cast<quint8>(data.at(3)) << 8);
}

/** 第 7 字节（1-based，即 frame[6]）为命令字：01=上下行切换，02=站点信息 */
quint8 bastongCommandByte(const QByteArray &frame)
{
    return frame.size() > 6 ? static_cast<quint8>(frame.at(6)) : 0;
}

bool isBastongCommand01Frame(const QByteArray &frame)
{
    return frame.size() >= 13
        && static_cast<quint8>(frame.at(4)) == 0x05
        && static_cast<quint8>(frame.at(5)) == 0x01
        && bastongCommandByte(frame) == 0x01;
}

bool isBastongCommand02Frame(const QByteArray &frame)
{
    return frame.size() >= 15
        && static_cast<quint8>(frame.at(4)) == 0x05
        && static_cast<quint8>(frame.at(5)) == 0x01
        && bastongCommandByte(frame) == 0x02;
}

bool isBastongCommand11Frame(const QByteArray &frame)
{
    return frame.size() >= 13
        && static_cast<quint8>(frame.at(4)) == 0x05
        && static_cast<quint8>(frame.at(5)) == 0x01
        && bastongCommandByte(frame) == 0x11;
}

QByteArray frameTextPayload(const QByteArray &frame)
{
    if (frame.size() <= 17) {
        return QByteArray();
    }
    return frame.mid(15, frame.size() - 17);
}

bool isArrivingPayload(const QByteArray &frame)
{
    const QByteArray payload = frameTextPayload(frame);
    if (payload.isEmpty()) {
        return false;
    }
    if (payload.contains(kGbkArrived)) {
        return true;
    }
    return payload.toLower().contains("arriving");
}

bool isNextStopPayload(const QByteArray &frame)
{
    const QByteArray payload = frameTextPayload(frame);
    if (payload.isEmpty()) {
        return false;
    }
    if (payload.contains(kGbkNextStop)) {
        return true;
    }
    return payload.toLower().contains("next stop");
}

bool isOriginPayload(const QByteArray &frame)
{
    const QByteArray payload = frameTextPayload(frame);
    if (payload.isEmpty()) {
        return false;
    }
    if (payload.contains(kGbkOrigin)) {
        return true;
    }
    return payload.toLower().contains("origin station");
}

/** 巴士通帧内站名/播报为 GBK；板端 locale 多为 UTF-8，不能用 fromLocal8Bit。 */
QString decodeBastongGbk(const QByteArray &bytes)
{
    if (bytes.isEmpty()) {
        return QString();
    }
    QTextCodec *codec = QTextCodec::codecForName("GBK");
    if (!codec) {
        codec = QTextCodec::codecForName("GB18030");
    }
    if (!codec) {
        // 极少见：无中文编码插件时回退 Latin1 保留字节，避免再按 UTF-8 误解
        return QString::fromLatin1(bytes).trimmed();
    }
    return codec->toUnicode(bytes).trimmed();
}

QString cnTextBeforeNull(const QByteArray &payload)
{
    const int nul = payload.indexOf('\0');
    const QByteArray cn = nul >= 0 ? payload.left(nul) : payload;
    return decodeBastongGbk(cn);
}

/**
 * 解析 cmd=0x01（第 7 字节=01）：上下行/线路切换。
 * 实车布局：A5 5A len 05 01 01 … seq type | 线路名[->终点] | …
 * 无站序字段；站序由状态机用当前 zdxh，新上下行由状态机翻转。
 */
Rs485ParsedStationInfo parseBastongCommand01(const QByteArray &frame)
{
    Rs485ParsedStationInfo result;
    if (!isBastongCommand01Frame(frame)) {
        return result;
    }

    // 文本从 byte11 起（byte10 多为语种/通道 02/03/04）
    const QByteArray text =
        frame.size() > 13 ? frame.mid(11, frame.size() - 13) : QByteArray();
    result.textPayload = text;
    const QString cnText = cnTextBeforeNull(text);
    result.stationNameCn = cnText;
    result.stationNo = 0;
    result.upDown = 0;
    result.kind = StationBroadcastKind::DirectionSwitch;
    result.terminal = true;
    result.announcement = cnText.isEmpty()
                              ? QStringLiteral("巴士通 cmd01 上下行切换")
                              : cnText;
    result.valid = true;
    return result;
}

/** 解析 cmd=0x02（第 7 字节=02）：到了/起点 → 到站；下一站 → 发 CAN */
Rs485ParsedStationInfo parseBastongCommand02(const QByteArray &frame)
{
    Rs485ParsedStationInfo result;
    if (!isBastongCommand02Frame(frame) || frame.size() < 17) {
        return result;
    }

    result.upDown = static_cast<quint8>(frame.at(11));
    result.stationNo = static_cast<quint8>(frame.at(12));
    if (result.stationNo == 0) {
        return result;
    }

    result.textPayload = frameTextPayload(frame);
    const QString cnText = cnTextBeforeNull(result.textPayload);
    result.stationNameCn = cnText;

    if (isNextStopPayload(frame)) {
        result.kind = StationBroadcastKind::NextStop;
        result.announcement =
            cnText.isEmpty() ? QStringLiteral("下一站 序 %1").arg(result.stationNo) : cnText;
        result.valid = true;
        return result;
    }

    const bool arriving = isArrivingPayload(frame);
    const bool origin = isOriginPayload(frame);
    if (!arriving && !origin) {
        return result;
    }

    if (origin || result.stationNo == 1) {
        result.kind = StationBroadcastKind::Origin;
        result.origin = true;
        result.arriving = true;
        result.announcement = cnText.isEmpty() ? QStringLiteral("起点站 序 1") : cnText;
    } else {
        result.kind = StationBroadcastKind::Arriving;
        result.arriving = true;
        result.announcement = cnText.isEmpty()
                                  ? QStringLiteral("到站 序 %1").arg(result.stationNo)
                                  : cnText;
    }

    result.valid = true;
    return result;
}

/**
 * 解析 cmd=0x11：短测试帧/兼容线路结束。
 * 实车长帧无站序字段（byte11 起是线路名），站序置 0 由状态机回退当前 zdxh。
 * 上下行切换主路径改为 cmd=0x01。
 */
Rs485ParsedStationInfo parseBastongCommand11(const QByteArray &frame)
{
    Rs485ParsedStationInfo result;
    if (!isBastongCommand11Frame(frame)) {
        return result;
    }

    // 仅短帧（无长文本）才按旧布局读 byte11/12；长帧站序不可信
    if (frame.size() <= 16) {
        if (frame.size() >= 13) {
            result.upDown = static_cast<quint8>(frame.at(11));
            result.stationNo = static_cast<quint8>(frame.at(12));
        }
        if (result.stationNo == 1) {
            return result;
        }
    } else {
        result.upDown = 0;
        result.stationNo = 0;
        const QByteArray text = frame.mid(11, frame.size() - 13);
        result.textPayload = text;
        result.announcement = cnTextBeforeNull(text);
    }

    result.kind = StationBroadcastKind::Terminal;
    result.terminal = true;
    if (result.announcement.isEmpty()) {
        result.announcement = result.stationNo == 0
                                  ? QStringLiteral("巴士通 cmd11 线路结束")
                                  : QStringLiteral("巴士通 cmd11 终点站 序 %1").arg(result.stationNo);
    }
    result.valid = true;
    return result;
}

} // namespace

bool Rs485BastongProtocol::tryExtractFrame(QByteArray &buffer, QByteArray &frameOut)
{
    while (!buffer.isEmpty()) {
        const int head = buffer.indexOf(QByteArray::fromHex("A55A"));
        if (head < 0) {
            const bool keepPossibleBastongSync = static_cast<quint8>(buffer.at(buffer.size() - 1))
                == kBastongSyncByte0;
            buffer = keepPossibleBastongSync ? buffer.right(1) : QByteArray();
            return false;
        }
        if (head > 0) {
            buffer.remove(0, head);
        }

        if (!startsWithBastongFrame(buffer)) {
            buffer.remove(0, 1);
            continue;
        }
        if (buffer.size() < 4) {
            return false;
        }

        const int declaredLen = bastongDeclaredLength(buffer);
        if (declaredLen < 13 || declaredLen > 4096) {
            buffer.remove(0, 1);
            continue;
        }
        if (buffer.size() < declaredLen) {
            // 等齐声明长度；UART 分片未到齐时保留缓冲
            return false;
        }

        frameOut = buffer.left(declaredLen);
        buffer.remove(0, declaredLen);

        if (declaredLen != frameOut.size()) {
            continue;
        }
        // buffer[2]==0x0D：过滤整帧（不解析、不上报）
        if (static_cast<quint8>(frameOut.at(2)) == 0x0D) {
            continue;
        }
        return true;
    }
    return false;
}

bool Rs485BastongProtocol::isCompleteFrame(const QByteArray &frame)
{
    if (!startsWithBastongFrame(frame)) {
        return false;
    }
    const int declaredLen = bastongDeclaredLength(frame);
    if (declaredLen < 13 || declaredLen > 4096) {
        return false;
    }
    // 锁定波特率/协议只认声明长度收齐的帧，不认提前截断的残帧
    return frame.size() == declaredLen;
}

bool Rs485BastongProtocol::isStationFrame(const QByteArray &frame)
{
    if (!startsWithBastongFrame(frame) || frame.size() < 3) {
        return false;
    }
    if (static_cast<quint8>(frame.at(2)) == 0x0D) {
        return false;
    }
    // 第 7 字节：01=上下行切换；02=站点；11=线路结束（兼容）
    if (isBastongCommand01Frame(frame)) {
        return true;
    }
    if (isBastongCommand11Frame(frame)) {
        return frame.size() >= 13;
    }
    if (isBastongCommand02Frame(frame)) {
        return frame.size() >= 17;
    }
    return false;
}

Rs485ParsedStationInfo Rs485BastongProtocol::parseStationFrame(const QByteArray &frame)
{
    Rs485ParsedStationInfo result;
    if (!startsWithBastongFrame(frame) || frame.size() < 3) {
        return result;
    }
    if (static_cast<quint8>(frame.at(2)) == 0x0D) {
        return result;
    }

    // A5 帧按第 7 字节分流：01 上下行切换 / 02 站点信息 / 11 兼容终点
    if (isBastongCommand01Frame(frame)) {
        return parseBastongCommand01(frame);
    }
    if (isBastongCommand02Frame(frame)) {
        return parseBastongCommand02(frame);
    }
    if (isBastongCommand11Frame(frame)) {
        return parseBastongCommand11(frame);
    }

    return result;
}


#include <QDebug>

namespace {

constexpr quint8 kTuohuaSync = 0x7E;
constexpr quint8 kTuohuaAddr = 0xA0;
constexpr int kIdxCmd = 3;
constexpr int kIdxUpRaw = 10;
constexpr int kIdxArriveFlag = 18;
constexpr int kIdxStation = 22;
constexpr int kMinCmd03FrameSize = 23;

bool startsWithTuohuaFrame(const QByteArray &data)
{
    return !data.isEmpty() && static_cast<quint8>(data.at(0)) == kTuohuaSync;
}

/** 拓华播报帧：7E A0 */
bool isTuohuaAnnounceFrame(const QByteArray &frame)
{
    return frame.size() >= 4
        && static_cast<quint8>(frame.at(0)) == kTuohuaSync
        && static_cast<quint8>(frame.at(1)) == kTuohuaAddr;
}

int tuohuaPayloadLength(const QByteArray &frame)
{
    if (frame.size() < 7) {
        return -1;
    }
    return (static_cast<quint8>(frame.at(5)) << 8)
        | static_cast<quint8>(frame.at(6));
}

int tuohuaFrameTotalLength(int payloadLen)
{
    return 9 + payloadLen;
}

quint8 tuohuaCrc8(const QByteArray &data)
{
    constexpr quint8 kPoly = 0x97;
    quint8 crc = 0;
    for (int i = 0; i < data.size(); ++i) {
        crc ^= static_cast<quint8>(data.at(i));
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 0x80) {
                crc = static_cast<quint8>((crc << 1) ^ kPoly);
            } else {
                crc = static_cast<quint8>(crc << 1);
            }
        }
    }
    return crc;
}

QByteArray tuohuaChecksumBody(const QByteArray &frame, int checksumIndex)
{
    if (checksumIndex <= 3 || frame.size() < checksumIndex) {
        return QByteArray();
    }
    return frame.mid(3, checksumIndex - 3);
}

bool verifyTuohuaChecksumStrict(const QByteArray &frame)
{
    const int payloadLen = tuohuaPayloadLength(frame);
    if (payloadLen < 0) {
        return false;
    }
    const int checksumIndex = 7 + payloadLen;
    if (frame.size() != tuohuaFrameTotalLength(payloadLen)
        || checksumIndex >= frame.size()) {
        return false;
    }

    const QByteArray body = tuohuaChecksumBody(frame, checksumIndex);
    if (body.isEmpty()) {
        return false;
    }
    return tuohuaCrc8(body) == static_cast<quint8>(frame.at(checksumIndex));
}

/**
 * 拓华播报（与巴士通同一套状态机）：
 *   7E A0 cmd03：byte[10]=上下行原值(1上/2下)，byte[22]=站序
 *     byte[18]==1 → 到站/起点（开始采集）
 *     byte[18]==2 → 下一站（发送当前站客流）
 *   cmd04 → 终点站/线路结束（短帧无站序，由状态机回退当前 zdxh）
 */
Rs485ParsedStationInfo parseTuohuaAnnounce(const QByteArray &frame)
{
    Rs485ParsedStationInfo result;
    if (!isTuohuaAnnounceFrame(frame)) {
        return result;
    }

    const quint8 cmd = static_cast<quint8>(frame.at(kIdxCmd));
    if (cmd == 0x03) {
        if (frame.size() < kMinCmd03FrameSize) {
            return result;
        }

        const quint8 arriveFlag = static_cast<quint8>(frame.at(kIdxArriveFlag));
        const quint8 stationNo = static_cast<quint8>(frame.at(kIdxStation));
        const quint8 upRaw = static_cast<quint8>(frame.at(kIdxUpRaw));
        result.upDown = upRaw >= 1 ? static_cast<quint8>(upRaw - 1) : 0;
        result.stationNo = stationNo;

        if (arriveFlag == 0x02) {
            result.kind = StationBroadcastKind::NextStop;
            result.announcement = QStringLiteral("下一站 序 %1").arg(stationNo);
            result.valid = true;
            return result;
        }
        if (arriveFlag != 0x01) {
            return result;
        }
        if (stationNo == 1) {
            result.kind = StationBroadcastKind::Origin;
            result.origin = true;
            result.arriving = true;
            result.announcement = QStringLiteral("起点站 序 1");
            result.valid = true;
            return result;
        }
        result.kind = StationBroadcastKind::Arriving;
        result.arriving = true;
        result.announcement = QStringLiteral("到站 序 %1").arg(stationNo);
        result.valid = true;
        return result;
    }

    if (cmd == 0x04) {
        if (frame.size() >= kMinCmd03FrameSize) {
            const quint8 station = static_cast<quint8>(frame.at(kIdxStation));
            if (station == 0x01) {
                return result;
            }
            result.stationNo = station;
            const quint8 upRaw = static_cast<quint8>(frame.at(kIdxUpRaw));
            result.upDown = upRaw >= 1 ? static_cast<quint8>(upRaw - 1) : 0;
        }
        result.kind = StationBroadcastKind::Terminal;
        result.terminal = true;
        result.announcement = result.stationNo > 0
            ? QStringLiteral("拓华 cmd04 终点站 序 %1").arg(result.stationNo)
            : QStringLiteral("拓华线路结束");
        result.valid = true;
        return result;
    }

    return result;
}

QString buildTuohuaFrameSummary(const QByteArray &frame)
{
    if (frame.isEmpty()) {
        return QStringLiteral("空帧");
    }
    if (!startsWithTuohuaFrame(frame)) {
        return QStringLiteral("非拓华帧头(0x7E)");
    }
    if (frame.size() < 9) {
        return QStringLiteral("长度不足 size=%1").arg(frame.size());
    }

    const int payloadLen = tuohuaPayloadLength(frame);
    const int expectLen = payloadLen >= 0 ? tuohuaFrameTotalLength(payloadLen) : -1;
    QStringList parts;
    parts << QStringLiteral("addr=0x%1").arg(static_cast<quint8>(frame.at(1)), 2, 16, QChar('0'));
    parts << QStringLiteral("cmd=0x%1").arg(static_cast<quint8>(frame.at(3)), 2, 16, QChar('0'));
    parts << QStringLiteral("len=%1 expect=%2 actual=%3")
                 .arg(payloadLen)
                 .arg(expectLen)
                 .arg(frame.size());

    if (payloadLen >= 0 && frame.size() >= expectLen) {
        const bool tailOk = static_cast<quint8>(frame.at(expectLen - 1)) == 0x7F;
        parts << QStringLiteral("tail7F=%1").arg(tailOk ? QStringLiteral("Y") : QStringLiteral("N"));
        parts << QStringLiteral("crc8=%1")
                     .arg(verifyTuohuaChecksumStrict(frame.left(expectLen))
                              ? QStringLiteral("OK") : QStringLiteral("MISMATCH"));
    }

    if (isTuohuaAnnounceFrame(frame) && frame.size() >= kMinCmd03FrameSize) {
        parts << QStringLiteral("b10=%1 b18=%2 b22=%3")
                     .arg(static_cast<quint8>(frame.at(kIdxUpRaw)))
                     .arg(static_cast<quint8>(frame.at(kIdxArriveFlag)))
                     .arg(static_cast<quint8>(frame.at(kIdxStation)));
    }

    const auto parsed = parseTuohuaAnnounce(frame);
    parts << QStringLiteral("valid=%1 kind=%2 zdxh=%3")
                 .arg(parsed.valid ? QStringLiteral("Y") : QStringLiteral("N"))
                 .arg(rs485BroadcastKindText(parsed.kind))
                 .arg(parsed.stationNo);

    return parts.join(QStringLiteral(" "));
}

} // namespace

bool Rs485TuohuaProtocol::tryExtractFrame(QByteArray &buffer, QByteArray &frameOut)
{
    while (!buffer.isEmpty()) {
        const int head = buffer.indexOf(char(0x7E));
        if (head < 0) {
            buffer.clear();
            return false;
        }
        if (head > 0) {
            buffer.remove(0, head);
        }

        if (!startsWithTuohuaFrame(buffer)) {
            buffer.remove(0, 1);
            continue;
        }
        if (buffer.size() < 9) {
            return false;
        }

        const int payloadLen = tuohuaPayloadLength(buffer);
        if (payloadLen < 0 || payloadLen > 512) {
            buffer.remove(0, 1);
            continue;
        }

        const int frameLen = tuohuaFrameTotalLength(payloadLen);
        if (buffer.size() < frameLen) {
            return false;
        }
        if (static_cast<quint8>(buffer.at(frameLen - 1)) != 0x7F) {
            buffer.remove(0, 1);
            continue;
        }

        frameOut = buffer.left(frameLen);
        buffer.remove(0, frameLen);
        return true;
    }
    return false;
}

bool Rs485TuohuaProtocol::isCompleteFrame(const QByteArray &frame)
{
    if (!startsWithTuohuaFrame(frame) || frame.size() < 9) {
        return false;
    }
    const int payloadLen = tuohuaPayloadLength(frame);
    if (payloadLen < 0 || payloadLen > 512) {
        return false;
    }
    return frame.size() == tuohuaFrameTotalLength(payloadLen)
        && static_cast<quint8>(frame.at(frame.size() - 1)) == 0x7F;
}

bool Rs485TuohuaProtocol::isStatusFrame(const QByteArray &frame)
{
    if (!isTuohuaAnnounceFrame(frame)) {
        return false;
    }
    const quint8 cmd = static_cast<quint8>(frame.at(kIdxCmd));
    if (cmd == 0x04) {
        return true;
    }
    if (cmd == 0x03) {
        return frame.size() >= kMinCmd03FrameSize;
    }
    return false;
}

Rs485ParsedStationInfo Rs485TuohuaProtocol::parseStatusFrame(const QByteArray &frame)
{
    return parseTuohuaAnnounce(frame);
}

QString Rs485TuohuaProtocol::debugFrameSummary(const QByteArray &frame)
{
    return buildTuohuaFrameSummary(frame);
}
