#ifndef VEHICLEUISTATUS_H
#define VEHICLEUISTATUS_H

#include <QMetaType>
#include <QString>
#include <QtGlobal>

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
    int tboxTimeContinuousSec = 0;

    TripRunPhase tripPhase = TripRunPhase::Waiting;
    QString tripPhaseText;
    QString tripFolderName;
};

Q_DECLARE_METATYPE(VehicleUiStatus)

#endif // VEHICLEUISTATUS_H
