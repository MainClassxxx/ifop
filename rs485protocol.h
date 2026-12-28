#ifndef RS485PROTOCOL_H
#define RS485PROTOCOL_H

#include "types.h"
#include <QByteArray>
#include <QString>

QString rs485BroadcastKindText(StationBroadcastKind kind);

class Rs485ProtocolRegistry
{
public:
    static void setActiveProtocolMode(Rs485ProtocolMode mode);
    static Rs485ProtocolMode activeProtocolMode();
    static QString protocolLabel();
    static QString protocolModeToken(Rs485ProtocolMode mode);
    static Rs485ProtocolMode protocolModeFromToken(const QString &token);
};

class Rs485BastongProtocol
{
public:
    static bool tryExtractFrame(QByteArray &buffer, QByteArray &frameOut);
    static bool isCompleteFrame(const QByteArray &frame);
    static bool isStationFrame(const QByteArray &frame);
    static Rs485ParsedStationInfo parseStationFrame(const QByteArray &frame);
};

class Rs485TuohuaProtocol
{
public:
    static bool tryExtractFrame(QByteArray &buffer, QByteArray &frameOut);
    static bool isCompleteFrame(const QByteArray &frame);
    static bool isStatusFrame(const QByteArray &frame);
    static Rs485ParsedStationInfo parseStatusFrame(const QByteArray &frame);
    static QString debugFrameSummary(const QByteArray &frame);
};

#endif // RS485PROTOCOL_H
