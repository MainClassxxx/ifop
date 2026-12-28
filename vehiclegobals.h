#ifndef VEHICLEGLOBALS_H
#define VEHICLEGLOBALS_H

#include "passengerstationreport.h"
#include "types.h"
#include <QDate>
#include <QDateTime>
#include <QElapsedTimer>
#include <QString>
#include <QtGlobal>

/**
 * 整车实时字段：全局变量，无互斥锁。
 * CAN RX 线程只写 CanLive；RS485 线程只写 Rs485Live；其它线程只读。
 * 两边字段无重叠，不使用 Queued 串行化。
 */
namespace VehicleGlobals {

struct CanLive {
    bool frontOpen = false;
    bool rearOpen = false;

    bool speedKnown = false;
    double speedKmh = 0.0;
    bool turnLeft = false;
    bool turnRight = false;
    bool gearKnown = false;
    quint8 gearRaw = 0;

    bool timeKnown = false;
    QString timeText;
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;

    bool tboxSendReady = false;
    QElapsedTimer lastFrameTimer;
};

struct Rs485Live {
    bool frontClosedPending = false;
    bool rearClosedPending = false;
    bool frontSession = false;
    bool rearSession = false;

    int foH = 0;
    int foM = 0;
    int foS = 0;
    int fcH = 0;
    int fcM = 0;
    int fcS = 0;
    int roH = 0;
    int roM = 0;
    int roS = 0;
    int rcH = 0;
    int rcM = 0;
    int rcS = 0;

    quint8 sxx = 0;
    quint8 zdxh = 0;
    bool stationKnown = false;
    bool stationArriving = false;
    QString stationName;
    QString announcement;
    QString broadcastKind;
    int totalPassengers = 0;
    bool terminalPending = false;
    TripRunPhase tripPhase = TripRunPhase::Waiting;
    QString tripFolderName;
    bool tripFolderCreated = false;
    bool stationArrivingEvent = false;
    bool stationCanSent = false;
    bool reportInFlight = false;

    bool terminalTurnoverActive = false;
    quint8 turnoverTerminalZdxh = 0;
    quint8 turnoverOldSxx = 0;
    QString turnoverOldTripRoot;
    enum class TurnoverTrigger { None, NextStop, Timeout };
    TurnoverTrigger turnoverTrigger = TurnoverTrigger::None;
    enum class TurnoverReportStep { Idle, TerminalAlight, FirstStationBoard };
    TurnoverReportStep turnoverReportStep = TurnoverReportStep::Idle;
    PassengerStationReport pendingTurnoverSecondReport;
    quint8 pendingTurnoverNewSxx = 0;
    bool hasPendingPostTurnoverArrival = false;
    Rs485ParsedStationInfo pendingPostTurnoverArrival;

    bool terminalTimeoutHandled = false;
    bool hasPendingTerminalAlightRetry = false;
    PassengerStationReport pendingTerminalAlightRetry;
    qint64 pendingTerminalAlightFlowId = 0;
    bool terminalAlightRetryInFlight = false;
    PassengerStationReport terminalAlightRetryBackup;

    QElapsedTimer arrivalTimer;
    bool pendingTripReset = false;
    int pendingTripFrontUp = 0;
    int pendingTripFrontDown = 0;
    int pendingTripRearUp = 0;
    int pendingTripRearDown = 0;
    int pendingTripTotal = 0;
    qint64 lastFlowRecordId = 0;
};

extern CanLive g_can;
extern Rs485Live g_rs485;

/**
 * 板端无 RTC，日历时间一律以 CAN/T-Box 解析结果为准。
 * 尚未收到合法时间帧时返回无效 QDateTime / QDate。
 */
QDateTime canDateTime();
QDate canDate();

} // namespace VehicleGlobals

#endif // VEHICLEGLOBALS_H
