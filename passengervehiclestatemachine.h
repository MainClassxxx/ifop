#ifndef PASSENGERVEHICLESTATEMACHINE_H
#define PASSENGERVEHICLESTATEMACHINE_H

#include "passengerstationreport.h"
#include "trafficdatastore.h"
#include "types.h"
#include "vehiclegobals.h"
#include "visionstatesnapshot.h"
#include <QDateTime>
#include <QObject>
#include <QString>
#include <QTimer>

/** 整车业务编排：行程/客流上报/定时器；实时字段在 VehicleGlobals。 */
class PassengerVehicleStateMachine : public QObject
{
    Q_OBJECT
public:
    struct CounterSnapshot {
        int frontUp = 0;
        int frontDown = 0;
        int rearUp = 0;
        int rearDown = 0;
    };

    struct CaptureContext {
        bool frontDoorOpen = false;
        bool rearDoorOpen = false;
        quint8 sxx = 0;
        quint8 zdxh = 0;
        QDateTime captureTime;
        bool waitingStation = false;
        QString currentTripRoot;
        QString previousTripRoot;
        QString alightTripRoot;
        QString boardTripRoot;
        quint8 alightZdxh = 0;
    };

    explicit PassengerVehicleStateMachine(QObject *parent = nullptr);

    VehicleUiStatus buildVehicleStatus() const;

    /** CAN RX 线程 Direct 调用：只写 VehicleGlobals::g_can */
    void ingestCanClock(int year, int month, int day, int hour, int minute, int second,
                        const QString &text);
    void ingestCanSpeed(double speedKmh);
    void ingestCanTurnSignals(bool left, bool right);
    void ingestCanGear(quint8 raw);
    void ingestCanDoorStates(bool frontOpen, bool rearOpen);
    void notifyUiStatus(bool force = false);

    VisionStateSnapshot *visionSnapshot() { return &m_visionSnapshot; }
    const VisionStateSnapshot *visionSnapshot() const { return &m_visionSnapshot; }

    CaptureContext captureContext() const;
    bool isCaptureActive(CameraRole role) const;
    bool inferSessionActive(CameraRole role) const;
    bool tboxTimeSendReady() const;

    void requestStationReport(const CounterSnapshot &counters, bool resetCounters, bool force);

    void onStationReportCompleted(bool ok);
    bool pendingCounterReset() const;
    void clearPendingCounterReset();
    bool deferCounterResetForTurnover() const;

public slots:
    void loadTotalPassengersFromFile();
    void refreshVisionSnapshot();
    void initializeDefaultFirstStation();
    void syncDoorStates(bool frontOpen, bool rearOpen);
    void onVehicleClock(int year, int month, int day, int hour, int minute, int second,
                        const QString &text);
    void onVehicleSpeed(double speedKmh);
    void onTurnSignals(bool left, bool right);
    void onVehicleGear(quint8 raw);
    /** RS485 线程 Direct 调用：只写 VehicleGlobals::g_rs485 并处理站点业务（与 CAN 字段不重叠） */
    void onRs485Station(const Rs485ParsedStationInfo &info);

signals:
    void logMessage(const QString &msg);
    /** CAN 解析事件 → Web/UI CAN 文本框 */
    void webCanLog(const QString &msg);
    /** RS485 站点解析事件 → Web/UI RS485 文本框 */
    void webRs485Log(const QString &msg);
    void vehicleStatusChanged(const VehicleUiStatus &status);
    void stationReportReady(const PassengerStationReport &report);
    void finalizeReportRequested(bool resetCounters, bool force);
    void cropIdsResetRequested();
    void counterResetRequested();
    void tboxTimeSendReadyChanged(bool ready);

private:
    void emitVehicleStatusUpdate(bool force = false);
    void onStationArriving();
    void startCountingSession();
    void stopCountingAndReport(bool force = false);
    void setupTerminalTurnoverCaptureLocked();
    void stopCountingAndTurnoverReport(bool force = false);
    void beginTurnoverDualReport(const CounterSnapshot &counters, quint8 newSxx);
    void beginTurnoverTimeoutReport(const CounterSnapshot &counters);
    bool tryFlushDownboundTerminalOnUpboundDepart(const CounterSnapshot &counters, bool resetCounters,
                                                 bool force);
    void tryFlushHeldDownboundOnTboxReady();
    void emitTurnoverSecondReport();
    void finishTurnoverReports(bool ok);
    void scheduleTurnoverSecondReportLocked();
    void onTurnoverSecondReportTimeout();
    void startTerminalNextStopTimerLocked();
    void stopTerminalNextStopTimerLocked();
    void stopTurnoverSecondReportTimerLocked();
    void onTerminalNextStopTimeout();
    bool isTboxTimeAliveLocked() const;
    bool canSendCanNowLocked() const;
    void tryFlushPendingTerminalAlightRetry();
    void updateTboxTimeGateLocked(bool *readyChangedOut);
    TrafficDataStore::StationFlowRecord buildFlowRecordLocked(
        const CounterSnapshot &counters, int totalNew) const;
    void persistStationFlowLocked(const TrafficDataStore::StationFlowRecord &record,
                                  const QString &canStatus, const QString &canReason,
                                  qint64 *recordIdOut);
    void notifyTripSessionMaybeStarted(quint8 sxx);
    void enterTerminalTripPhase();
    void beginTerminalTurnoverLocked(quint8 terminalZdxh, quint8 newSxx);
    void applyPostTurnoverArrivalIfPending();
    void tryCreateTripFolderAtStationOne(quint8 sxx, quint8 stationNo);
    Q_INVOKABLE void tryCreatePendingTripFolderFromTbox();

    VisionStateSnapshot m_visionSnapshot;
    QTimer *m_terminalNextStopTimer = nullptr;
    QTimer *m_turnoverSecondReportTimer = nullptr;
};

#endif // PASSENGERVEHICLESTATEMACHINE_H
