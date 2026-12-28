#ifndef IFOP_TYPES_H
#define IFOP_TYPES_H

#include <QByteArray>
#include <QImage>
#include <QMetaType>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QtGlobal>
#include <memory>

enum class StationBroadcastKind {
    Unknown = 0,
    NextStop,
    Arriving,
    Origin,
    Terminal,
    /** 巴士通 cmd=0x01：上下行/线路切换（非整站「到了」） */
    DirectionSwitch,
};

enum class Rs485ProtocolMode {
    Bastong = 0,
    Tuohua,
};

struct Rs485ParsedStationInfo {
    bool valid = false;
    quint8 upDown = 0;
    quint8 stationNo = 0;
    StationBroadcastKind kind = StationBroadcastKind::Unknown;
    bool arriving = false;
    bool origin = false;
    bool terminal = false;
    QString stationNameCn;
    QString stationNameEn;
    QString announcement;
    QByteArray textPayload;
};


Q_DECLARE_METATYPE(Rs485ParsedStationInfo)

enum class CameraRole { Front, Rear };

Q_DECLARE_METATYPE(CameraRole)

using SharedFrame = std::shared_ptr<const QImage>;

struct Detection {
    QRectF box;
    float confidence = 0.f;
    int classId = 0;
};

struct Track {
    int id = 0;
    QRectF box;
    QVector<QPointF> trajectory;
    bool countedUp = false;
    bool countedDown = false;
    QPointF signPoint;
    float confidence = 0.f;
    int classId = 0;
};

/** 整趟线路（Line* 截图目录）生命周期 */
enum class TripRunPhase {
    Waiting = 0,
    Running = 1,
    Terminal = 2,
};

inline QString tripRunPhaseKey(TripRunPhase phase)
{
    switch (phase) {
    case TripRunPhase::Waiting:
        return QStringLiteral("waiting");
    case TripRunPhase::Running:
        return QStringLiteral("running");
    case TripRunPhase::Terminal:
        return QStringLiteral("terminal");
    }
    return QStringLiteral("waiting");
}

inline QString tripRunPhaseText(TripRunPhase phase)
{
    switch (phase) {
    case TripRunPhase::Waiting:
        return QStringLiteral("等待发车");
    case TripRunPhase::Running:
        return QStringLiteral("运行中");
    case TripRunPhase::Terminal:
        return QStringLiteral("已到终点");
    }
    return QStringLiteral("等待发车");
}

/** Web 控制台展示的车辆运行状态（RS485 站点 + CAN3 整车状态） */
struct VehicleUiStatus {
    quint8 sxx = 0;
    quint8 zdxh = 0;
    bool stationKnown = false;
    bool arriving = false;
    bool terminalPending = false;
    bool frontDoorOpen = false;
    bool rearDoorOpen = false;
    int totalPassengers = 0;
    QString stationName;
    QString announcement;
    QString broadcastKind;
    QString rs485Protocol;

    bool canSpeedKnown = false;
    double vehicleSpeedKmh = 0.0;
    bool turnLeft = false;
    bool turnRight = false;
    bool gearKnown = false;
    quint8 gearRaw = 0;
    QString gearText;
    bool canTimeKnown = false;
    QString canTimeText;
    bool tboxTimeSendReady = false;

    TripRunPhase tripPhase = TripRunPhase::Waiting;
    QString tripPhaseText;
    QString tripFolderName;
};

Q_DECLARE_METATYPE(VehicleUiStatus)

#endif // IFOP_TYPES_H
