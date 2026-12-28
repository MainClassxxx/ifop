#include "passengervehiclestatemachine.h"
#include "apppaths.h"
#include "dataioworker.h"
#include "passengercanprotocol.h"
#include "rs485protocol.h"
#include "trafficdatastore.h"
#include "vehiclegobals.h"
#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QThread>
#include <QTime>
#include <QTimer>
#include <atomic>
#include <cstdio>
#include <memory>

namespace {

bool isDownbound(quint8 sxx)
{
    return (sxx & 0x01) != 0;
}

constexpr int kTurnoverSecondReportDelayMs = 5000;

QString pendingDownboundTerminalPath()
{
    return AppPaths::joinPath(AppPaths::dataRoot(),
                              QStringLiteral("pending_downbound_terminal.json"));
}

QJsonObject reportToJson(const PassengerStationReport &report)
{
    QJsonObject object;
    object.insert(QStringLiteral("sxx"), report.sxx);
    object.insert(QStringLiteral("zdxh"), report.zdxh);
    object.insert(QStringLiteral("frontUp"), report.frontUp);
    object.insert(QStringLiteral("frontDown"), report.frontDown);
    object.insert(QStringLiteral("rearUp"), report.rearUp);
    object.insert(QStringLiteral("rearDown"), report.rearDown);
    object.insert(QStringLiteral("totalNum"), report.totalNum);
    object.insert(QStringLiteral("foH"), report.foH);
    object.insert(QStringLiteral("foM"), report.foM);
    object.insert(QStringLiteral("foS"), report.foS);
    object.insert(QStringLiteral("fcH"), report.fcH);
    object.insert(QStringLiteral("fcM"), report.fcM);
    object.insert(QStringLiteral("fcS"), report.fcS);
    object.insert(QStringLiteral("roH"), report.roH);
    object.insert(QStringLiteral("roM"), report.roM);
    object.insert(QStringLiteral("roS"), report.roS);
    object.insert(QStringLiteral("rcH"), report.rcH);
    object.insert(QStringLiteral("rcM"), report.rcM);
    object.insert(QStringLiteral("rcS"), report.rcS);
    object.insert(QStringLiteral("flowRecordId"), static_cast<double>(report.flowRecordId));
    object.insert(QStringLiteral("resetCounters"), report.resetCounters);
    return object;
}

PassengerStationReport reportFromJson(const QJsonObject &object)
{
    PassengerStationReport report;
    report.sxx = static_cast<quint8>(object.value(QStringLiteral("sxx")).toInt());
    report.zdxh = static_cast<quint8>(object.value(QStringLiteral("zdxh")).toInt());
    report.frontUp = object.value(QStringLiteral("frontUp")).toInt();
    report.frontDown = object.value(QStringLiteral("frontDown")).toInt();
    report.rearUp = object.value(QStringLiteral("rearUp")).toInt();
    report.rearDown = object.value(QStringLiteral("rearDown")).toInt();
    report.totalNum = object.value(QStringLiteral("totalNum")).toInt();
    report.foH = object.value(QStringLiteral("foH")).toInt();
    report.foM = object.value(QStringLiteral("foM")).toInt();
    report.foS = object.value(QStringLiteral("foS")).toInt();
    report.fcH = object.value(QStringLiteral("fcH")).toInt();
    report.fcM = object.value(QStringLiteral("fcM")).toInt();
    report.fcS = object.value(QStringLiteral("fcS")).toInt();
    report.roH = object.value(QStringLiteral("roH")).toInt();
    report.roM = object.value(QStringLiteral("roM")).toInt();
    report.roS = object.value(QStringLiteral("roS")).toInt();
    report.rcH = object.value(QStringLiteral("rcH")).toInt();
    report.rcM = object.value(QStringLiteral("rcM")).toInt();
    report.rcS = object.value(QStringLiteral("rcS")).toInt();
    report.flowRecordId = static_cast<qint64>(object.value(QStringLiteral("flowRecordId")).toDouble());
    report.resetCounters = object.value(QStringLiteral("resetCounters")).toBool();
    return report;
}

bool savePendingDownboundTerminal(const PassengerStationReport &report)
{
    AppPaths::ensureDir(AppPaths::dataRoot());
    QFile file(pendingDownboundTerminalPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return false;
    }
    file.write(QJsonDocument(reportToJson(report)).toJson(QJsonDocument::Compact));
    file.write("\n");
    return true;
}

bool loadPendingDownboundTerminal(PassengerStationReport *reportOut)
{
    if (!reportOut) {
        return false;
    }
    QFile file(pendingDownboundTerminalPath());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        return false;
    }
    *reportOut = reportFromJson(document.object());
    return true;
}

void clearPendingDownboundTerminal()
{
    QFile::remove(pendingDownboundTerminalPath());
}

bool hasPendingDownboundTerminal()
{
    return QFile::exists(pendingDownboundTerminalPath());
}

void scheduleTotalPassengersWrite(int value)
{
    DataIoWorker *io = DataIoWorker::instance();
    QMetaObject::invokeMethod(io, "writeTotalPassengers", Qt::QueuedConnection, Q_ARG(int, value));
}

/** 趟次目录命名：仅用 CAN/T-Box 时间（板端无 RTC，不用系统时钟）。 */
QDateTime tripNamingDateTime()
{
    return VehicleGlobals::canDateTime();
}

} // namespace

PassengerVehicleStateMachine::PassengerVehicleStateMachine(QObject *parent)
    : QObject(parent)
{
    m_terminalNextStopTimer = new QTimer(this);
    m_terminalNextStopTimer->setSingleShot(true);
    connect(m_terminalNextStopTimer, &QTimer::timeout, this,
            &PassengerVehicleStateMachine::onTerminalNextStopTimeout);

    m_turnoverSecondReportTimer = new QTimer(this);
    m_turnoverSecondReportTimer->setSingleShot(true);
    connect(m_turnoverSecondReportTimer, &QTimer::timeout, this,
            &PassengerVehicleStateMachine::onTurnoverSecondReportTimeout);
}

void PassengerVehicleStateMachine::loadTotalPassengersFromFile()
{
    // VehicleLogicThread 启动阶段执行；不阻塞主事件循环。
    const int saved = DataIoWorker::instance()->readTotalPassengers();
    if (saved >= 0) {
        VehicleGlobals::g_rs485.totalPassengers = saved;
    } else {
        emit logMessage(QStringLiteral("[客流] 总客流文件无效，使用 0"));
    }
}

void PassengerVehicleStateMachine::initializeDefaultFirstStation()
{
    VehicleGlobals::g_rs485.zdxh = 1;
    VehicleGlobals::g_rs485.stationKnown = true;
    VehicleGlobals::g_rs485.sxx = 0;
    VehicleGlobals::g_rs485.announcement = QStringLiteral("起点站 序 1");
    VehicleGlobals::g_rs485.broadcastKind = rs485BroadcastKindText(StationBroadcastKind::Origin);
    VehicleGlobals::g_rs485.stationArriving = false;
    VehicleGlobals::g_rs485.terminalPending = false;
    VehicleGlobals::g_rs485.stationName.clear();

    tryCreatePendingTripFolderFromTbox();
    if (!TrafficDataStore::instance()->hasActiveSession()) {
        emit logMessage(QStringLiteral("[存储] 开机等待 T-Box 时间后再建趟次目录"));
    }

    emit logMessage(QStringLiteral("[站点] 开机默认初始化 序 1 | 上行（等待 RS485 可覆盖）"));
    emitVehicleStatusUpdate();
}

VehicleUiStatus PassengerVehicleStateMachine::buildVehicleStatus() const
{
    VehicleUiStatus status;
    status.sxx = VehicleGlobals::g_rs485.sxx;
    status.zdxh = VehicleGlobals::g_rs485.zdxh;
    status.stationKnown = VehicleGlobals::g_rs485.stationKnown;
    status.arriving = VehicleGlobals::g_rs485.stationArriving;
    status.terminalPending = VehicleGlobals::g_rs485.terminalPending;
    status.frontDoorOpen = VehicleGlobals::g_can.frontOpen;
    status.rearDoorOpen = VehicleGlobals::g_can.rearOpen;
    status.totalPassengers = VehicleGlobals::g_rs485.totalPassengers;
    status.stationName = VehicleGlobals::g_rs485.stationName;
    status.announcement = VehicleGlobals::g_rs485.announcement;
    status.broadcastKind = VehicleGlobals::g_rs485.broadcastKind;
    status.rs485Protocol = Rs485ProtocolRegistry::protocolLabel();
    status.canSpeedKnown = VehicleGlobals::g_can.speedKnown;
    status.vehicleSpeedKmh = VehicleGlobals::g_can.speedKmh;
    status.turnLeft = VehicleGlobals::g_can.turnLeft;
    status.turnRight = VehicleGlobals::g_can.turnRight;
    status.gearKnown = VehicleGlobals::g_can.gearKnown;
    status.gearRaw = VehicleGlobals::g_can.gearRaw;
    status.gearText =
        VehicleGlobals::g_can.gearKnown ? PassengerCanProtocol::gearTextFromRaw(VehicleGlobals::g_can.gearRaw) : QString();
    status.canTimeKnown = VehicleGlobals::g_can.timeKnown;
    status.canTimeText = VehicleGlobals::g_can.timeText;
    status.tboxTimeSendReady = isTboxTimeAliveLocked();
    status.tripPhase = VehicleGlobals::g_rs485.tripPhase;
    status.tripPhaseText = tripRunPhaseText(VehicleGlobals::g_rs485.tripPhase);
    status.tripFolderName = VehicleGlobals::g_rs485.tripFolderName;
    return status;
}

void PassengerVehicleStateMachine::refreshVisionSnapshot()
{
    CaptureContext ctx;
    bool frontSession = false;
    bool rearSession = false;
    {
        ctx.frontDoorOpen = VehicleGlobals::g_can.frontOpen;
        ctx.rearDoorOpen = VehicleGlobals::g_can.rearOpen;
        ctx.sxx = VehicleGlobals::g_rs485.sxx;
        ctx.zdxh = VehicleGlobals::g_rs485.zdxh;
        ctx.captureTime = VehicleGlobals::canDateTime();
        ctx.waitingStation = (VehicleGlobals::g_rs485.zdxh == 0);
        TrafficDataStore *store = TrafficDataStore::instance();
        ctx.currentTripRoot = store->sessionRootDir();
        ctx.previousTripRoot = store->previousSessionRootDir();
        const bool firstStation = (VehicleGlobals::g_rs485.zdxh == 1);
        ctx.alightTripRoot =
            (firstStation && !ctx.previousTripRoot.isEmpty()) ? ctx.previousTripRoot
                                                              : ctx.currentTripRoot;
        if (VehicleGlobals::g_rs485.terminalTurnoverActive) {
            ctx.alightTripRoot = VehicleGlobals::g_rs485.turnoverOldTripRoot.isEmpty() ? ctx.currentTripRoot
                                                                 : VehicleGlobals::g_rs485.turnoverOldTripRoot;
            ctx.boardTripRoot = store->preparedNextTripRoot();
            ctx.alightZdxh = VehicleGlobals::g_rs485.turnoverTerminalZdxh;
        }
        frontSession = VehicleGlobals::g_rs485.frontSession;
        rearSession = VehicleGlobals::g_rs485.rearSession;
    }

    VisionStateSnapshot::CaptureContext snap;
    snap.frontDoorOpen = ctx.frontDoorOpen;
    snap.rearDoorOpen = ctx.rearDoorOpen;
    snap.sxx = ctx.sxx;
    snap.zdxh = ctx.zdxh;
    snap.captureTime = ctx.captureTime;
    snap.waitingStation = ctx.waitingStation;
    snap.currentTripRoot = ctx.currentTripRoot;
    snap.previousTripRoot = ctx.previousTripRoot;
    snap.alightTripRoot = ctx.alightTripRoot;
    snap.boardTripRoot = ctx.boardTripRoot;
    snap.alightZdxh = ctx.alightZdxh;
    m_visionSnapshot.publish(snap, frontSession, rearSession);
}

PassengerVehicleStateMachine::CaptureContext PassengerVehicleStateMachine::captureContext() const
{
    CaptureContext ctx;
    ctx.frontDoorOpen = VehicleGlobals::g_can.frontOpen;
    ctx.rearDoorOpen = VehicleGlobals::g_can.rearOpen;
    ctx.sxx = VehicleGlobals::g_rs485.sxx;
    ctx.zdxh = VehicleGlobals::g_rs485.zdxh;
    ctx.captureTime = VehicleGlobals::canDateTime();
    ctx.waitingStation = (VehicleGlobals::g_rs485.zdxh == 0);
    TrafficDataStore *store = TrafficDataStore::instance();
    ctx.currentTripRoot = store->sessionRootDir();
    ctx.previousTripRoot = store->previousSessionRootDir();
    const bool firstStation = (VehicleGlobals::g_rs485.zdxh == 1);
    ctx.alightTripRoot =
        (firstStation && !ctx.previousTripRoot.isEmpty()) ? ctx.previousTripRoot
                                                          : ctx.currentTripRoot;
    if (VehicleGlobals::g_rs485.terminalTurnoverActive) {
        ctx.alightTripRoot = VehicleGlobals::g_rs485.turnoverOldTripRoot.isEmpty() ? ctx.currentTripRoot
                                                             : VehicleGlobals::g_rs485.turnoverOldTripRoot;
        ctx.boardTripRoot = store->preparedNextTripRoot();
        ctx.alightZdxh = VehicleGlobals::g_rs485.turnoverTerminalZdxh;
    }
    return ctx;
}

bool PassengerVehicleStateMachine::isCaptureActive(CameraRole role) const
{
    return role == CameraRole::Front ? VehicleGlobals::g_rs485.frontSession : VehicleGlobals::g_rs485.rearSession;
}

bool PassengerVehicleStateMachine::inferSessionActive(CameraRole role) const
{
    return role == CameraRole::Front ? VehicleGlobals::g_rs485.frontSession : VehicleGlobals::g_rs485.rearSession;
}

bool PassengerVehicleStateMachine::tboxTimeSendReady() const
{
    return canSendCanNowLocked();
}

bool PassengerVehicleStateMachine::isTboxTimeAliveLocked() const
{
    return VehicleGlobals::g_can.timeKnown && VehicleGlobals::g_can.lastFrameTimer.isValid()
           && VehicleGlobals::g_can.lastFrameTimer.elapsed() <= AppPaths::tboxTimeMaxGapMs();
}

bool PassengerVehicleStateMachine::canSendCanNowLocked() const
{
    return isTboxTimeAliveLocked();
}

void PassengerVehicleStateMachine::updateTboxTimeGateLocked(bool *readyChangedOut)
{
    if (readyChangedOut) {
        *readyChangedOut = false;
    }
    if (!VehicleGlobals::g_can.timeKnown) {
        return;
    }
    if (!VehicleGlobals::g_can.lastFrameTimer.isValid()) {
        VehicleGlobals::g_can.lastFrameTimer.start();
    } else {
        VehicleGlobals::g_can.lastFrameTimer.restart();
    }

    const bool ready = isTboxTimeAliveLocked();
    if (ready != VehicleGlobals::g_can.tboxSendReady) {
        VehicleGlobals::g_can.tboxSendReady = ready;
        if (readyChangedOut) {
            *readyChangedOut = true;
        }
    }
}

void PassengerVehicleStateMachine::startTerminalNextStopTimerLocked()
{
    // 已取消 5 分钟超时；下行终点站只在上行第一站出站时发送。
}

void PassengerVehicleStateMachine::stopTerminalNextStopTimerLocked()
{
    if (!m_terminalNextStopTimer) {
        return;
    }
    if (QThread::currentThread() != m_terminalNextStopTimer->thread()) {
        QMetaObject::invokeMethod(m_terminalNextStopTimer, "stop", Qt::QueuedConnection);
        return;
    }
    m_terminalNextStopTimer->stop();
}

void PassengerVehicleStateMachine::stopTurnoverSecondReportTimerLocked()
{
    if (!m_turnoverSecondReportTimer) {
        return;
    }
    if (QThread::currentThread() != m_turnoverSecondReportTimer->thread()) {
        QMetaObject::invokeMethod(m_turnoverSecondReportTimer, "stop", Qt::QueuedConnection);
        return;
    }
    m_turnoverSecondReportTimer->stop();
}

void PassengerVehicleStateMachine::scheduleTurnoverSecondReportLocked()
{
    if (!m_turnoverSecondReportTimer) {
        emitTurnoverSecondReport();
        return;
    }
    if (QThread::currentThread() != m_turnoverSecondReportTimer->thread()) {
        QMetaObject::invokeMethod(m_turnoverSecondReportTimer, "start", Qt::QueuedConnection,
                                  Q_ARG(int, kTurnoverSecondReportDelayMs));
        return;
    }
    m_turnoverSecondReportTimer->start(kTurnoverSecondReportDelayMs);
}

void PassengerVehicleStateMachine::onTurnoverSecondReportTimeout()
{
    if (VehicleGlobals::g_rs485.turnoverReportStep
        != VehicleGlobals::Rs485Live::TurnoverReportStep::TerminalAlight) {
        return;
    }
    emitTurnoverSecondReport();
}

TrafficDataStore::StationFlowRecord PassengerVehicleStateMachine::buildFlowRecordLocked(
    const CounterSnapshot &counters, int totalNew) const
{
    TrafficDataStore::StationFlowRecord record;
    record.loggedAt = VehicleGlobals::canDateTime();
    record.canTimeText = VehicleGlobals::g_can.timeText;
    record.sxx = VehicleGlobals::g_rs485.sxx;
    record.zdxh = VehicleGlobals::g_rs485.zdxh;
    record.stationName = VehicleGlobals::g_rs485.stationName;
    record.announcement = VehicleGlobals::g_rs485.announcement;
    record.tripFolder = QFileInfo(TrafficDataStore::instance()->sessionRootDir()).fileName();
    record.frontUp = counters.frontUp;
    record.frontDown = counters.frontDown;
    record.rearUp = counters.rearUp;
    record.rearDown = counters.rearDown;
    record.totalNum = totalNew;
    return record;
}

void PassengerVehicleStateMachine::persistStationFlowLocked(
    const TrafficDataStore::StationFlowRecord &record, const QString &canStatus,
    const QString &canReason, qint64 *recordIdOut)
{
    const qint64 recordId =
        TrafficDataStore::instance()->appendStationFlowRecord(record, canStatus, canReason);
    VehicleGlobals::g_rs485.lastFlowRecordId = recordId;
    if (recordIdOut) {
        *recordIdOut = recordId;
    }
}

void PassengerVehicleStateMachine::notifyUiStatus(bool force)
{
    Q_UNUSED(force);
    // CAN/RS485 各自线程 Direct 调用；Web setVehicleStatus 已支持任意线程。
    emit vehicleStatusChanged(buildVehicleStatus());
}

bool PassengerVehicleStateMachine::pendingCounterReset() const
{
    return VehicleGlobals::g_rs485.pendingTripReset;
}

void PassengerVehicleStateMachine::clearPendingCounterReset()
{
    VehicleGlobals::g_rs485.pendingTripReset = false;
}

void PassengerVehicleStateMachine::ingestCanClock(int year, int month, int day, int hour, int minute,
                                                  int second, const QString &text)
{
    bool tboxReadyChanged = false;
    bool retryPendingTerminalReport = false;
    {
        VehicleGlobals::g_can.year = year;
        VehicleGlobals::g_can.month = month;
        VehicleGlobals::g_can.day = day;
        VehicleGlobals::g_can.hour = hour;
        VehicleGlobals::g_can.minute = minute;
        VehicleGlobals::g_can.second = second;
        VehicleGlobals::g_can.timeKnown = true;
        VehicleGlobals::g_can.timeText = text;
        updateTboxTimeGateLocked(&tboxReadyChanged);
        if (!tboxReadyChanged && isTboxTimeAliveLocked()) {
            retryPendingTerminalReport = true;
        }
    }
    // 状态机线程串行处理；完成本帧字段更新后再尝试补发。
    if (retryPendingTerminalReport) {
        tryFlushPendingTerminalAlightRetry();
        tryFlushHeldDownboundOnTboxReady();
    }
    static qint64 s_lastClockLogMs = 0;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (s_lastClockLogMs == 0 || now - s_lastClockLogMs >= 1000) {
        s_lastClockLogMs = now;
        const QString clockLine = QStringLiteral("[CAN] 已解析时间 %1").arg(text);
        fprintf(stderr, "%s\n", qPrintable(clockLine));
        fflush(stderr);
        emit webCanLog(clockLine);
    }
    if (tboxReadyChanged) {
        emit logMessage(QStringLiteral("[CAN] 已收到 T-Box 时间，允许发送客流与 OD"));
        emit tboxTimeSendReadyChanged(true);
        tryFlushPendingTerminalAlightRetry();
        tryFlushHeldDownboundOnTboxReady();
        QMetaObject::invokeMethod(this, "tryCreatePendingTripFolderFromTbox",
                                  Qt::QueuedConnection);
        // 首次拿到可靠日历后再做保留期清理（启动时定时清理可能尚无 CAN 时间）。
        TrafficDataStore::instance()->purgeExpiredData(AppPaths::dataRetentionDays());
    }
    notifyUiStatus(false);
}

void PassengerVehicleStateMachine::ingestCanSpeed(double speedKmh)
{
    {
        VehicleGlobals::g_can.speedKnown = true;
        VehicleGlobals::g_can.speedKmh = speedKmh;
    }
    notifyUiStatus(false);
}

void PassengerVehicleStateMachine::ingestCanTurnSignals(bool left, bool right)
{
    {
        VehicleGlobals::g_can.turnLeft = left;
        VehicleGlobals::g_can.turnRight = right;
    }
    notifyUiStatus(false);
}

void PassengerVehicleStateMachine::ingestCanGear(quint8 raw)
{
    {
        VehicleGlobals::g_can.gearKnown = true;
        VehicleGlobals::g_can.gearRaw = raw;
    }
    notifyUiStatus(false);
}

void PassengerVehicleStateMachine::ingestCanDoorStates(bool frontOpen, bool rearOpen)
{
    bool doorChanged = false;
    {
        doorChanged = (frontOpen != VehicleGlobals::g_can.frontOpen || rearOpen != VehicleGlobals::g_can.rearOpen);
        VehicleGlobals::g_can.frontOpen = frontOpen;
        VehicleGlobals::g_can.rearOpen = rearOpen;
    }
    if (doorChanged) {
        refreshVisionSnapshot();
    }
    notifyUiStatus(true);
}

void PassengerVehicleStateMachine::onVehicleClock(int year, int month, int day, int hour, int minute,
                                                  int second, const QString &text)
{
    ingestCanClock(year, month, day, hour, minute, second, text);
}

void PassengerVehicleStateMachine::syncDoorStates(bool frontOpen, bool rearOpen)
{
    ingestCanDoorStates(frontOpen, rearOpen);
}

void PassengerVehicleStateMachine::onVehicleSpeed(double speedKmh)
{
    ingestCanSpeed(speedKmh);
}

void PassengerVehicleStateMachine::onTurnSignals(bool left, bool right)
{
    ingestCanTurnSignals(left, right);
}

void PassengerVehicleStateMachine::onVehicleGear(quint8 raw)
{
    ingestCanGear(raw);
}

void PassengerVehicleStateMachine::onRs485Station(
    const Rs485ParsedStationInfo &info)
{
    if (!info.valid) {
        return;
    }

    bool reportPrevious = false;
    bool startCounting = false;
    bool stopAndReport = false;
    bool stopAndTurnover = false;
    QString logLine;

    {
        switch (info.kind) {
        case StationBroadcastKind::NextStop:
            VehicleGlobals::g_rs485.announcement = info.announcement;
            VehicleGlobals::g_rs485.broadcastKind = rs485BroadcastKindText(info.kind);
            VehicleGlobals::g_rs485.stationArriving = false;
            VehicleGlobals::g_rs485.stationCanSent = false;
            if (VehicleGlobals::g_rs485.terminalTurnoverActive) {
                VehicleGlobals::g_rs485.pendingTurnoverNewSxx = info.upDown;
                VehicleGlobals::g_rs485.turnoverTrigger = VehicleGlobals::Rs485Live::TurnoverTrigger::NextStop;
                stopTerminalNextStopTimerLocked();
                stopAndTurnover = true;
                logLine = QStringLiteral("[站点] %1 | 终点站换程 | 序 %2→1 | 双报 CAN（发送客流）")
                              .arg(VehicleGlobals::g_rs485.announcement)
                              .arg(VehicleGlobals::g_rs485.turnoverTerminalZdxh);
            } else {
                stopAndReport = true;
                logLine = QStringLiteral("[站点] %1 | 当前序 %2 | %3 | 发送客流")
                              .arg(VehicleGlobals::g_rs485.announcement)
                              .arg(VehicleGlobals::g_rs485.zdxh)
                              .arg((VehicleGlobals::g_rs485.sxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行"));
            }
            break;

        case StationBroadcastKind::Arriving:
        case StationBroadcastKind::Origin:
            // 换程窗口内的到站（含第一站进站）：继续同一段检测，计数不归零，等「下一站」再双报
            if (VehicleGlobals::g_rs485.terminalTurnoverActive) {
                VehicleGlobals::g_rs485.sxx = info.upDown;
                VehicleGlobals::g_rs485.zdxh = info.stationNo;
                VehicleGlobals::g_rs485.stationKnown = true;
                VehicleGlobals::g_rs485.stationName = info.stationNameCn;
                VehicleGlobals::g_rs485.announcement = info.announcement;
                VehicleGlobals::g_rs485.broadcastKind = rs485BroadcastKindText(info.kind);
                VehicleGlobals::g_rs485.stationArriving = true;
                VehicleGlobals::g_rs485.stationCanSent = false;
                const bool alreadyCounting =
                    VehicleGlobals::g_rs485.frontSession || VehicleGlobals::g_rs485.rearSession;
                if (!alreadyCounting) {
                    startCounting = true;
                }
                logLine = QStringLiteral("[站点] %1 | 序 %2 | %3 | 换程窗口内到站，继续统计（计数不复位）")
                              .arg(VehicleGlobals::g_rs485.announcement)
                              .arg(VehicleGlobals::g_rs485.zdxh)
                              .arg((VehicleGlobals::g_rs485.sxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行"));
                break;
            }
            if (VehicleGlobals::g_rs485.frontSession || VehicleGlobals::g_rs485.rearSession) {
                reportPrevious = true;
            }
            tryCreateTripFolderAtStationOne(info.upDown, info.stationNo);
            VehicleGlobals::g_rs485.sxx = info.upDown;
            VehicleGlobals::g_rs485.zdxh = info.stationNo;
            VehicleGlobals::g_rs485.stationKnown = true;
            VehicleGlobals::g_rs485.stationName = info.stationNameCn;
            VehicleGlobals::g_rs485.announcement = info.announcement;
            VehicleGlobals::g_rs485.broadcastKind = rs485BroadcastKindText(info.kind);

            if (info.kind == StationBroadcastKind::Arriving) {
                VehicleGlobals::g_rs485.stationArriving = true;
                onStationArriving();
            } else {
                VehicleGlobals::g_rs485.stationArriving = false;
                VehicleGlobals::g_rs485.terminalPending = false;
                onStationArriving();
            }

            startCounting = true;
            logLine = QStringLiteral("[站点] %1 | 序 %2 | %3 | 开始统计与截图")
                          .arg(VehicleGlobals::g_rs485.announcement)
                          .arg(VehicleGlobals::g_rs485.zdxh)
                          .arg((VehicleGlobals::g_rs485.sxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行"));
            break;

        case StationBroadcastKind::DirectionSwitch:
        case StationBroadcastKind::Terminal: {
            // cmd01 多语种重复帧 / 随后 cmd11：换程已激活则去重
            if (VehicleGlobals::g_rs485.terminalTurnoverActive) {
                break;
            }
            const quint8 terminalZdxh =
                info.stationNo != 0 ? info.stationNo : VehicleGlobals::g_rs485.zdxh;
            if (terminalZdxh == 1) {
                emit logMessage(QStringLiteral("[RS485] 线路结束帧忽略：Station_Num 为 1"));
                break;
            }
            VehicleGlobals::g_rs485.announcement = info.announcement;
            VehicleGlobals::g_rs485.broadcastKind = rs485BroadcastKindText(info.kind);
            VehicleGlobals::g_rs485.stationArriving = false;

            const quint8 oldSxx = VehicleGlobals::g_rs485.sxx;
            // cmd01：翻转上下行；cmd11：暂保持，待后续站点帧/下一站校正
            const quint8 newSxx =
                (info.kind == StationBroadcastKind::DirectionSwitch)
                    ? static_cast<quint8>((oldSxx & 1) ? 0 : 1)
                    : oldSxx;
            VehicleGlobals::g_rs485.pendingTurnoverNewSxx = newSxx;

            // 换乘只进换程窗口，不发 CAN；客流留到第一站出站双报
            const bool alreadyCounting =
                VehicleGlobals::g_rs485.frontSession || VehicleGlobals::g_rs485.rearSession;
            beginTerminalTurnoverLocked(terminalZdxh, newSxx);
            if (!alreadyCounting) {
                startCounting = true;
            }
            logLine = (info.kind == StationBroadcastKind::DirectionSwitch)
                          ? QStringLiteral(
                                "[RS485] %1 | 上下行切换 %2→%3 | 终点站序 %4 → 换程首站序 1 | 不发送 CAN")
                                .arg(info.announcement)
                                .arg((oldSxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行"))
                                .arg((newSxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行"))
                                .arg(terminalZdxh)
                          : QStringLiteral(
                                "[RS485] %1 | 终点站序 %2 → 换程首站序 1 | 换程窗口（不发送 CAN）")
                                .arg(info.announcement)
                                .arg(terminalZdxh);
            break;
        }
        default:
            break;
        }

        if (!logLine.isEmpty()) {
            // 站点解析只进 RS485 面板，不进运行日志
            emit webRs485Log(logLine);
        }
    }

    if (reportPrevious) {
        stopCountingAndReport(true);
    }
    if (startCounting) {
        startCountingSession();
    }
    if (stopAndReport) {
        stopCountingAndReport();
    }
    if (stopAndTurnover) {
        stopCountingAndTurnoverReport();
    }
    refreshVisionSnapshot();
    notifyUiStatus(true);
}

void PassengerVehicleStateMachine::startCountingSession()
{
    bool resetCounters = false;
    {
        resetCounters = !VehicleGlobals::g_rs485.frontSession && !VehicleGlobals::g_rs485.rearSession;
        VehicleGlobals::g_rs485.frontSession = true;
        VehicleGlobals::g_rs485.rearSession = true;
        VehicleGlobals::g_rs485.foH = VehicleGlobals::g_rs485.roH = VehicleGlobals::g_can.hour;
        VehicleGlobals::g_rs485.foM = VehicleGlobals::g_rs485.roM = VehicleGlobals::g_can.minute;
        VehicleGlobals::g_rs485.foS = VehicleGlobals::g_rs485.roS = VehicleGlobals::g_can.second;
        VehicleGlobals::g_rs485.stationCanSent = false;
        if (VehicleGlobals::g_rs485.terminalTurnoverActive) {
            // 巴士通 cmd11 换程或已进入换程计数，保留预备新趟目录
        } else if (!VehicleGlobals::g_rs485.terminalPending && VehicleGlobals::g_rs485.tripPhase != TripRunPhase::Terminal) {
            TrafficDataStore::instance()->clearPreparedNextTripFolder();
        } else {
            setupTerminalTurnoverCaptureLocked();
        }
    }
    if (resetCounters) {
        emit counterResetRequested();
    }
    refreshVisionSnapshot();
}

void PassengerVehicleStateMachine::setupTerminalTurnoverCaptureLocked()
{
    if (!VehicleGlobals::g_rs485.terminalPending && VehicleGlobals::g_rs485.tripPhase != TripRunPhase::Terminal) {
        return;
    }
    if (VehicleGlobals::g_rs485.terminalTurnoverActive) {
        return;
    }

    VehicleGlobals::g_rs485.terminalTurnoverActive = true;
    VehicleGlobals::g_rs485.turnoverTerminalZdxh = VehicleGlobals::g_rs485.zdxh;
    VehicleGlobals::g_rs485.turnoverOldSxx = VehicleGlobals::g_rs485.sxx;
    VehicleGlobals::g_rs485.turnoverOldTripRoot = TrafficDataStore::instance()->sessionRootDir();

    const QDateTime tripTime = tripNamingDateTime();

    const QString nextRoot =
        TrafficDataStore::instance()->prepareNextTripFolder(VehicleGlobals::g_rs485.sxx, tripTime);
    emit logMessage(QStringLiteral(
        "[存储] 终点站换程计数：下车→%1 上车→%2")
                        .arg(QFileInfo(VehicleGlobals::g_rs485.turnoverOldTripRoot).fileName(),
                             QFileInfo(nextRoot).fileName()));
    startTerminalNextStopTimerLocked();
}

void PassengerVehicleStateMachine::stopCountingAndTurnoverReport(bool force)
{
    bool shouldEmit = false;
    {
        if ((VehicleGlobals::g_rs485.stationCanSent && !force) || !VehicleGlobals::g_rs485.terminalTurnoverActive) {
            return;
        }
        VehicleGlobals::g_rs485.frontSession = false;
        VehicleGlobals::g_rs485.rearSession = false;
        VehicleGlobals::g_rs485.fcH = VehicleGlobals::g_rs485.rcH = VehicleGlobals::g_can.hour;
        VehicleGlobals::g_rs485.fcM = VehicleGlobals::g_rs485.rcM = VehicleGlobals::g_can.minute;
        VehicleGlobals::g_rs485.fcS = VehicleGlobals::g_rs485.rcS = VehicleGlobals::g_can.second;
        if (VehicleGlobals::g_rs485.foH == 0 && VehicleGlobals::g_rs485.foM == 0 && VehicleGlobals::g_rs485.foS == 0) {
            VehicleGlobals::g_rs485.foH = VehicleGlobals::g_rs485.fcH;
            VehicleGlobals::g_rs485.foM = VehicleGlobals::g_rs485.fcM;
            VehicleGlobals::g_rs485.foS = VehicleGlobals::g_rs485.fcS;
            VehicleGlobals::g_rs485.roH = VehicleGlobals::g_rs485.rcH;
            VehicleGlobals::g_rs485.roM = VehicleGlobals::g_rs485.rcM;
            VehicleGlobals::g_rs485.roS = VehicleGlobals::g_rs485.rcS;
        }
        shouldEmit = true;
    }

    if (shouldEmit) {
        emit finalizeReportRequested(true, true);
    }
    refreshVisionSnapshot();
}

void PassengerVehicleStateMachine::stopCountingAndReport(bool force)
{
    bool shouldEmit = false;
    {
        if (VehicleGlobals::g_rs485.stationCanSent && !force) {
            return;
        }
        VehicleGlobals::g_rs485.frontSession = false;
        VehicleGlobals::g_rs485.rearSession = false;
        VehicleGlobals::g_rs485.fcH = VehicleGlobals::g_rs485.rcH = VehicleGlobals::g_can.hour;
        VehicleGlobals::g_rs485.fcM = VehicleGlobals::g_rs485.rcM = VehicleGlobals::g_can.minute;
        VehicleGlobals::g_rs485.fcS = VehicleGlobals::g_rs485.rcS = VehicleGlobals::g_can.second;
        if (VehicleGlobals::g_rs485.foH == 0 && VehicleGlobals::g_rs485.foM == 0 && VehicleGlobals::g_rs485.foS == 0) {
            VehicleGlobals::g_rs485.foH = VehicleGlobals::g_rs485.fcH;
            VehicleGlobals::g_rs485.foM = VehicleGlobals::g_rs485.fcM;
            VehicleGlobals::g_rs485.foS = VehicleGlobals::g_rs485.fcS;
            VehicleGlobals::g_rs485.roH = VehicleGlobals::g_rs485.rcH;
            VehicleGlobals::g_rs485.roM = VehicleGlobals::g_rs485.rcM;
            VehicleGlobals::g_rs485.roS = VehicleGlobals::g_rs485.rcS;
        }
        shouldEmit = true;
    }

    if (shouldEmit) {
        emit finalizeReportRequested(true, true);
    }
    refreshVisionSnapshot();
}

void PassengerVehicleStateMachine::requestStationReport(const CounterSnapshot &counters,
                                                bool resetCounters, bool force)
{
    quint8 turnoverNewSxx = 0;
    VehicleGlobals::Rs485Live::TurnoverTrigger turnoverTrigger =
        VehicleGlobals::Rs485Live::TurnoverTrigger::None;
    bool doNextStopTurnover = false;
    {
        if (VehicleGlobals::g_rs485.terminalTurnoverActive && VehicleGlobals::g_rs485.turnoverReportStep == VehicleGlobals::Rs485Live::TurnoverReportStep::Idle) {
            turnoverTrigger = VehicleGlobals::g_rs485.turnoverTrigger;
            if (turnoverTrigger == VehicleGlobals::Rs485Live::TurnoverTrigger::NextStop) {
                doNextStopTurnover = true;
                turnoverNewSxx = VehicleGlobals::g_rs485.pendingTurnoverNewSxx;
            }
        }
    }
    if (doNextStopTurnover) {
        beginTurnoverDualReport(counters, turnoverNewSxx);
        return;
    }
    if (tryFlushDownboundTerminalOnUpboundDepart(counters, resetCounters, force)) {
        return;
    }

    PassengerStationReport report;
    report.resetCounters = resetCounters;
    report.frontUp = counters.frontUp;
    report.frontDown = counters.frontDown;
    report.rearUp = counters.rearUp;
    report.rearDown = counters.rearDown;

    int totalNew = 0;
    bool skipCanSend = false;
    qint64 flowRecordId = 0;
    TrafficDataStore::StationFlowRecord flowRecord;
    {
        if ((VehicleGlobals::g_rs485.stationCanSent && !force) || VehicleGlobals::g_rs485.reportInFlight) {
            return;
        }

        const int delta =
            (counters.frontUp + counters.rearUp) - (counters.frontDown + counters.rearDown);
        totalNew = VehicleGlobals::g_rs485.totalPassengers + delta;
        if (totalNew < 0) {
            totalNew = 0;
        }

        report.sxx = VehicleGlobals::g_rs485.sxx;
        report.zdxh = VehicleGlobals::g_rs485.zdxh;
        report.foH = VehicleGlobals::g_rs485.foH;
        report.foM = VehicleGlobals::g_rs485.foM;
        report.foS = VehicleGlobals::g_rs485.foS;
        report.fcH = VehicleGlobals::g_rs485.fcH;
        report.fcM = VehicleGlobals::g_rs485.fcM;
        report.fcS = VehicleGlobals::g_rs485.fcS;
        report.roH = VehicleGlobals::g_rs485.roH;
        report.roM = VehicleGlobals::g_rs485.roM;
        report.roS = VehicleGlobals::g_rs485.roS;
        report.rcH = VehicleGlobals::g_rs485.rcH;
        report.rcM = VehicleGlobals::g_rs485.rcM;
        report.rcS = VehicleGlobals::g_rs485.rcS;
        report.totalNum = totalNew;

        flowRecord = buildFlowRecordLocked(counters, totalNew);
        skipCanSend = !canSendCanNowLocked();
        if (skipCanSend) {
            persistStationFlowLocked(flowRecord, QStringLiteral("skipped"),
                                    QStringLiteral("tbox_offline"), &flowRecordId);
        } else {
            persistStationFlowLocked(flowRecord, QStringLiteral("pending"), QString(), &flowRecordId);
        }
        report.flowRecordId = flowRecordId;
    }

    scheduleTotalPassengersWrite(totalNew);

    if (skipCanSend) {
        bool doReset = false;
        {
            VehicleGlobals::g_rs485.totalPassengers = totalNew;
            VehicleGlobals::g_rs485.stationCanSent = true;
            VehicleGlobals::g_rs485.stationArrivingEvent = false;
            if (resetCounters) {
                doReset = true;
            }
            emit logMessage(QStringLiteral(
                "[客流] 序 %1 上=%2 下=%3（前 %4/%5 后 %6/%7）已本地记录；未收到 T-Box 时间，不发送 CAN")
                                .arg(flowRecord.zdxh)
                                .arg(flowRecord.frontUp + flowRecord.rearUp)
                                .arg(flowRecord.frontDown + flowRecord.rearDown)
                                .arg(flowRecord.frontUp)
                                .arg(flowRecord.frontDown)
                                .arg(flowRecord.rearUp)
                                .arg(flowRecord.rearDown));
        }
        if (doReset) {
            emit counterResetRequested();
        }
        emitVehicleStatusUpdate();
        return;
    }

    {
        VehicleGlobals::g_rs485.totalPassengers = totalNew;
        VehicleGlobals::g_rs485.pendingTripReset = resetCounters;
        VehicleGlobals::g_rs485.pendingTripFrontUp = counters.frontUp;
        VehicleGlobals::g_rs485.pendingTripFrontDown = counters.frontDown;
        VehicleGlobals::g_rs485.pendingTripRearUp = counters.rearUp;
        VehicleGlobals::g_rs485.pendingTripRearDown = counters.rearDown;
        VehicleGlobals::g_rs485.pendingTripTotal = totalNew;
        VehicleGlobals::g_rs485.reportInFlight = true;
        VehicleGlobals::g_rs485.lastFlowRecordId = flowRecordId;
    }

    const int stationFlow =
        counters.frontUp + counters.frontDown + counters.rearUp + counters.rearDown;
    if (stationFlow == 0) {
        emit logMessage(QStringLiteral("[客流] 序 %1 零客流，仍发送 CAN").arg(report.zdxh));
    }

    emit stationReportReady(report);
}

bool PassengerVehicleStateMachine::deferCounterResetForTurnover() const
{
    return VehicleGlobals::g_rs485.turnoverReportStep != VehicleGlobals::Rs485Live::TurnoverReportStep::Idle;
}

bool PassengerVehicleStateMachine::tryFlushDownboundTerminalOnUpboundDepart(
    const CounterSnapshot &counters, bool resetCounters, bool force)
{
    PassengerStationReport held;
    PassengerStationReport current;
    bool skipCanSend = false;
    qint64 currentRecordId = 0;
    TrafficDataStore::StationFlowRecord currentFlow;
    int totalNew = 0;

    {
        if (isDownbound(VehicleGlobals::g_rs485.sxx) || VehicleGlobals::g_rs485.zdxh != 1
            || !hasPendingDownboundTerminal()) {
            return false;
        }
        if ((VehicleGlobals::g_rs485.stationCanSent && !force) || VehicleGlobals::g_rs485.reportInFlight
            || VehicleGlobals::g_rs485.turnoverReportStep
                != VehicleGlobals::Rs485Live::TurnoverReportStep::Idle) {
            return false;
        }
        if (!loadPendingDownboundTerminal(&held)) {
            clearPendingDownboundTerminal();
            return false;
        }

        const int delta =
            (counters.frontUp + counters.rearUp) - (counters.frontDown + counters.rearDown);
        totalNew = VehicleGlobals::g_rs485.totalPassengers + delta;
        if (totalNew < 0) {
            totalNew = 0;
        }

        current.resetCounters = resetCounters;
        current.frontUp = counters.frontUp;
        current.frontDown = counters.frontDown;
        current.rearUp = counters.rearUp;
        current.rearDown = counters.rearDown;
        current.sxx = VehicleGlobals::g_rs485.sxx;
        current.zdxh = VehicleGlobals::g_rs485.zdxh;
        current.foH = VehicleGlobals::g_rs485.foH;
        current.foM = VehicleGlobals::g_rs485.foM;
        current.foS = VehicleGlobals::g_rs485.foS;
        current.fcH = VehicleGlobals::g_rs485.fcH;
        current.fcM = VehicleGlobals::g_rs485.fcM;
        current.fcS = VehicleGlobals::g_rs485.fcS;
        current.roH = VehicleGlobals::g_rs485.roH;
        current.roM = VehicleGlobals::g_rs485.roM;
        current.roS = VehicleGlobals::g_rs485.roS;
        current.rcH = VehicleGlobals::g_rs485.rcH;
        current.rcM = VehicleGlobals::g_rs485.rcM;
        current.rcS = VehicleGlobals::g_rs485.rcS;
        current.totalNum = totalNew;

        currentFlow = buildFlowRecordLocked(counters, totalNew);
        skipCanSend = !canSendCanNowLocked();
        if (skipCanSend) {
            persistStationFlowLocked(currentFlow, QStringLiteral("skipped"),
                                    QStringLiteral("tbox_offline"), &currentRecordId);
        } else {
            persistStationFlowLocked(currentFlow, QStringLiteral("pending"), QString(),
                                    &currentRecordId);
        }
        current.flowRecordId = currentRecordId;
        VehicleGlobals::g_rs485.pendingTurnoverSecondReport = current;
        VehicleGlobals::g_rs485.pendingTripReset = resetCounters;
        VehicleGlobals::g_rs485.pendingTripFrontUp = counters.frontUp;
        VehicleGlobals::g_rs485.pendingTripFrontDown = counters.frontDown;
        VehicleGlobals::g_rs485.pendingTripRearUp = counters.rearUp;
        VehicleGlobals::g_rs485.pendingTripRearDown = counters.rearDown;
        VehicleGlobals::g_rs485.pendingTripTotal = totalNew;
        VehicleGlobals::g_rs485.totalPassengers = held.totalNum;
        VehicleGlobals::g_rs485.lastFlowRecordId = held.flowRecordId;
    }

    scheduleTotalPassengersWrite(VehicleGlobals::g_rs485.totalPassengers);

    if (skipCanSend) {
        bool doReset = false;
        {
            VehicleGlobals::g_rs485.totalPassengers = totalNew;
            VehicleGlobals::g_rs485.stationCanSent = true;
            VehicleGlobals::g_rs485.stationArrivingEvent = false;
            VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::Idle;
            doReset = resetCounters;
            emit logMessage(QStringLiteral(
                "[客流] 上行出站时 T-Box 未就绪，下行终点仍保存在本地，本站仅本地记录"));
        }
        scheduleTotalPassengersWrite(totalNew);
        if (doReset) {
            emit counterResetRequested();
        }
        emitVehicleStatusUpdate();
        return true;
    }

    if (held.flowRecordId > 0) {
        TrafficDataStore::instance()->updateStationFlowCanStatus(
            held.flowRecordId, QStringLiteral("pending"), QString());
    }

    {
        VehicleGlobals::g_rs485.turnoverReportStep =
            VehicleGlobals::Rs485Live::TurnoverReportStep::TerminalAlight;
        VehicleGlobals::g_rs485.reportInFlight = true;
    }

    emit logMessage(QStringLiteral(
        "[客流] 上行第一站出站，发送已保存的下行终点站客流 序 %1 下=%2")
                        .arg(held.zdxh)
                        .arg(held.frontDown + held.rearDown));
    emit stationReportReady(held);
    return true;
}

void PassengerVehicleStateMachine::tryFlushHeldDownboundOnTboxReady()
{
    PassengerStationReport held;
    PassengerStationReport second;
    {
        if (isDownbound(VehicleGlobals::g_rs485.sxx) || !hasPendingDownboundTerminal()) {
            return;
        }
        if (VehicleGlobals::g_rs485.reportInFlight
            || VehicleGlobals::g_rs485.turnoverReportStep
                != VehicleGlobals::Rs485Live::TurnoverReportStep::Idle
            || !canSendCanNowLocked()) {
            return;
        }
        second = VehicleGlobals::g_rs485.pendingTurnoverSecondReport;
        if (isDownbound(second.sxx) || second.zdxh != 1) {
            return;
        }
        if (!loadPendingDownboundTerminal(&held)) {
            clearPendingDownboundTerminal();
            return;
        }

        VehicleGlobals::g_rs485.pendingTripReset = second.resetCounters;
        VehicleGlobals::g_rs485.pendingTripFrontUp = second.frontUp;
        VehicleGlobals::g_rs485.pendingTripFrontDown = held.frontDown;
        VehicleGlobals::g_rs485.pendingTripRearUp = second.rearUp;
        VehicleGlobals::g_rs485.pendingTripRearDown = held.rearDown;
        VehicleGlobals::g_rs485.pendingTripTotal = second.totalNum;
        VehicleGlobals::g_rs485.totalPassengers = held.totalNum;
        VehicleGlobals::g_rs485.lastFlowRecordId = held.flowRecordId;
        VehicleGlobals::g_rs485.turnoverReportStep =
            VehicleGlobals::Rs485Live::TurnoverReportStep::TerminalAlight;
        VehicleGlobals::g_rs485.reportInFlight = true;
        VehicleGlobals::g_rs485.stationCanSent = false;
    }

    if (held.flowRecordId > 0) {
        TrafficDataStore::instance()->updateStationFlowCanStatus(
            held.flowRecordId, QStringLiteral("pending"), QString());
    }
    if (second.flowRecordId > 0) {
        TrafficDataStore::instance()->updateStationFlowCanStatus(
            second.flowRecordId, QStringLiteral("pending"), QString());
    }

    scheduleTotalPassengersWrite(VehicleGlobals::g_rs485.totalPassengers);
    emit logMessage(QStringLiteral(
        "[客流] T-Box 已在线，补发已保存的下行终点站客流 序 %1 下=%2")
                        .arg(held.zdxh)
                        .arg(held.frontDown + held.rearDown));
    emit stationReportReady(held);
}

void PassengerVehicleStateMachine::beginTurnoverDualReport(const CounterSnapshot &counters,
                                                           quint8 newSxx)
{
    PassengerStationReport report1;
    PassengerStationReport report2;
    bool skipCanSend = false;
    qint64 flowRecordId1 = 0;
    qint64 flowRecordId2 = 0;
    TrafficDataStore::StationFlowRecord flowRecord1;
    TrafficDataStore::StationFlowRecord flowRecord2;
    QString oldTripFolder;
    QString newTripFolder;
    int totalAfterAlight = 0;
    int totalAfterBoard = 0;
    bool holdDownboundForUpboundDepart = false;

    {
        if ((VehicleGlobals::g_rs485.stationCanSent) || VehicleGlobals::g_rs485.reportInFlight
            || VehicleGlobals::g_rs485.turnoverReportStep != VehicleGlobals::Rs485Live::TurnoverReportStep::Idle) {
            return;
        }

        stopTerminalNextStopTimerLocked();
        VehicleGlobals::g_rs485.terminalTimeoutHandled = true;
        // cmd01 已切到上行时，以当前上行为准，避免「下一站」帧仍带下行。
        if (!isDownbound(VehicleGlobals::g_rs485.sxx)) {
            newSxx = VehicleGlobals::g_rs485.sxx;
        }

        const int upTotal = counters.frontUp + counters.rearUp;
        // 上下行切换已清车内人数：终点站下车后归 0，新趟首站 = 换程窗上车人数
        totalAfterAlight = 0;
        totalAfterBoard = upTotal;

        report1.sxx = VehicleGlobals::g_rs485.turnoverOldSxx;
        report1.zdxh = VehicleGlobals::g_rs485.turnoverTerminalZdxh;
        report1.frontUp = 0;
        report1.rearUp = 0;
        report1.frontDown = counters.frontDown;
        report1.rearDown = counters.rearDown;
        report1.totalNum = totalAfterAlight;
        report1.foH = VehicleGlobals::g_rs485.foH;
        report1.foM = VehicleGlobals::g_rs485.foM;
        report1.foS = VehicleGlobals::g_rs485.foS;
        report1.fcH = VehicleGlobals::g_rs485.fcH;
        report1.fcM = VehicleGlobals::g_rs485.fcM;
        report1.fcS = VehicleGlobals::g_rs485.fcS;
        report1.roH = VehicleGlobals::g_rs485.roH;
        report1.roM = VehicleGlobals::g_rs485.roM;
        report1.roS = VehicleGlobals::g_rs485.roS;
        report1.rcH = VehicleGlobals::g_rs485.rcH;
        report1.rcM = VehicleGlobals::g_rs485.rcM;
        report1.rcS = VehicleGlobals::g_rs485.rcS;
        report1.resetCounters = false;

        report2.sxx = newSxx;
        report2.zdxh = 1;
        report2.frontUp = counters.frontUp;
        report2.rearUp = counters.rearUp;
        report2.frontDown = 0;
        report2.rearDown = 0;
        report2.totalNum = totalAfterBoard;
        report2.foH = VehicleGlobals::g_rs485.foH;
        report2.foM = VehicleGlobals::g_rs485.foM;
        report2.foS = VehicleGlobals::g_rs485.foS;
        report2.fcH = VehicleGlobals::g_rs485.fcH;
        report2.fcM = VehicleGlobals::g_rs485.fcM;
        report2.fcS = VehicleGlobals::g_rs485.fcS;
        report2.roH = VehicleGlobals::g_rs485.roH;
        report2.roM = VehicleGlobals::g_rs485.roM;
        report2.roS = VehicleGlobals::g_rs485.roS;
        report2.rcH = VehicleGlobals::g_rs485.rcH;
        report2.rcM = VehicleGlobals::g_rs485.rcM;
        report2.rcS = VehicleGlobals::g_rs485.rcS;
        report2.resetCounters = true;

        oldTripFolder = QFileInfo(VehicleGlobals::g_rs485.turnoverOldTripRoot).fileName();

        const QDateTime tripTime = tripNamingDateTime();

        TrafficDataStore *store = TrafficDataStore::instance();
        const QString expectedFolder = TrafficDataStore::buildTripFolderName(newSxx, tripTime);
        const QString prepared = store->preparedNextTripRoot();
        if (prepared.isEmpty() || !prepared.endsWith(expectedFolder)) {
            store->prepareNextTripFolder(newSxx, tripTime);
        }
        store->commitPreparedNextTripFolder();
        newTripFolder = QFileInfo(store->sessionRootDir()).fileName();

        VehicleGlobals::g_rs485.sxx = newSxx;
        VehicleGlobals::g_rs485.zdxh = 1;
        VehicleGlobals::g_rs485.terminalPending = false;
        VehicleGlobals::g_rs485.terminalTurnoverActive = false;
        VehicleGlobals::g_rs485.tripFolderCreated = true;

        flowRecord1 = buildFlowRecordLocked(counters, totalAfterAlight);
        flowRecord1.sxx = report1.sxx;
        flowRecord1.zdxh = report1.zdxh;
        flowRecord1.tripFolder = oldTripFolder;
        flowRecord1.frontUp = 0;
        flowRecord1.rearUp = 0;
        flowRecord1.frontDown = counters.frontDown;
        flowRecord1.rearDown = counters.rearDown;
        flowRecord1.totalNum = totalAfterAlight;
        flowRecord1.announcement =
            QStringLiteral("终点站换程-下车 序 %1").arg(report1.zdxh);

        flowRecord2 = buildFlowRecordLocked(counters, totalAfterBoard);
        flowRecord2.sxx = report2.sxx;
        flowRecord2.zdxh = report2.zdxh;
        flowRecord2.tripFolder = newTripFolder;
        flowRecord2.frontUp = counters.frontUp;
        flowRecord2.rearUp = counters.rearUp;
        flowRecord2.frontDown = 0;
        flowRecord2.rearDown = 0;
        flowRecord2.totalNum = totalAfterBoard;
        flowRecord2.announcement = QStringLiteral("换程首站-上车 序 1");

        skipCanSend = !canSendCanNowLocked();
        const bool downboundTerminal = isDownbound(report1.sxx);
        // cmd01 可能已把当前行程切到上行；下一站帧里的 sxx 仍可能是下行。
        const bool upboundDepartNow =
            !isDownbound(newSxx) || !isDownbound(VehicleGlobals::g_rs485.sxx);
        if (downboundTerminal) {
            savePendingDownboundTerminal(report1);
        }
        holdDownboundForUpboundDepart = downboundTerminal && !upboundDepartNow;

        if (skipCanSend) {
            persistStationFlowLocked(flowRecord1,
                                    downboundTerminal
                                        ? (upboundDepartNow ? QStringLiteral("skipped")
                                                            : QStringLiteral("deferred"))
                                        : QStringLiteral("skipped"),
                                    downboundTerminal
                                        ? (upboundDepartNow ? QStringLiteral("tbox_offline")
                                                            : QStringLiteral("downbound_hold"))
                                        : QStringLiteral("tbox_offline"),
                                    &flowRecordId1);
            persistStationFlowLocked(flowRecord2, QStringLiteral("skipped"),
                                    QStringLiteral("tbox_offline"), &flowRecordId2);
        } else if (holdDownboundForUpboundDepart) {
            persistStationFlowLocked(flowRecord1, QStringLiteral("deferred"),
                                    QStringLiteral("downbound_hold"), &flowRecordId1);
            persistStationFlowLocked(flowRecord2, QStringLiteral("pending"), QString(),
                                    &flowRecordId2);
        } else {
            persistStationFlowLocked(flowRecord1, QStringLiteral("pending"), QString(),
                                    &flowRecordId1);
            persistStationFlowLocked(flowRecord2, QStringLiteral("pending"), QString(),
                                    &flowRecordId2);
        }
        report1.flowRecordId = flowRecordId1;
        report2.flowRecordId = flowRecordId2;
        if (downboundTerminal) {
            savePendingDownboundTerminal(report1);
        }

        VehicleGlobals::g_rs485.pendingTurnoverSecondReport = report2;
        VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::TerminalAlight;
        VehicleGlobals::g_rs485.turnoverTrigger = VehicleGlobals::Rs485Live::TurnoverTrigger::None;
        VehicleGlobals::g_rs485.pendingTripReset = true;
        VehicleGlobals::g_rs485.pendingTripFrontUp = counters.frontUp;
        VehicleGlobals::g_rs485.pendingTripFrontDown = counters.frontDown;
        VehicleGlobals::g_rs485.pendingTripRearUp = counters.rearUp;
        VehicleGlobals::g_rs485.pendingTripRearDown = counters.rearDown;
        VehicleGlobals::g_rs485.pendingTripTotal = totalAfterBoard;
        VehicleGlobals::g_rs485.totalPassengers = totalAfterAlight;
        VehicleGlobals::g_rs485.lastFlowRecordId = flowRecordId1;
    }

    emit cropIdsResetRequested();
    notifyTripSessionMaybeStarted(newSxx);
    if (holdDownboundForUpboundDepart) {
        emit logMessage(QStringLiteral(
            "[客流] 下行终点站客流已保存到本地 %1，待上行第一站出站发送")
                            .arg(pendingDownboundTerminalPath()));
        if (!QFile::exists(pendingDownboundTerminalPath())) {
            emit logMessage(QStringLiteral("[客流] 下行终点站本地保存失败，仍推迟到上行第一站出站发送"));
        }
    } else if (isDownbound(report1.sxx)) {
        emit logMessage(QStringLiteral(
            "[客流] 上行第一站出站，发送已保存的下行终点站客流 %1")
                            .arg(pendingDownboundTerminalPath()));
    }
    emit logMessage(QStringLiteral(
        "[行程] 终点站换程完成：上一趟 %1 结束，新趟 %2 | 终点站下 %3 首站上 %4")
                        .arg(oldTripFolder, newTripFolder)
                        .arg(report1.frontDown + report1.rearDown)
                        .arg(report2.frontUp + report2.rearUp));

    if (report1.frontDown + report1.rearDown + report2.frontUp + report2.rearUp == 0) {
        emit logMessage(QStringLiteral("[客流] 换程零客流，仍发送双报 CAN"));
    }

    scheduleTotalPassengersWrite(totalAfterAlight);

    if (skipCanSend) {
        bool doReset = false;
        {
            VehicleGlobals::g_rs485.totalPassengers = totalAfterBoard;
            VehicleGlobals::g_rs485.stationCanSent = true;
            VehicleGlobals::g_rs485.stationArrivingEvent = false;
            VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::Idle;
            if (flowRecordId1 > 0 && !holdDownboundForUpboundDepart) {
                TrafficDataStore::instance()->updateStationFlowCanStatus(
                    flowRecordId1, QStringLiteral("skipped"), QStringLiteral("tbox_offline"));
            }
            if (flowRecordId2 > 0) {
                TrafficDataStore::instance()->updateStationFlowCanStatus(
                    flowRecordId2, QStringLiteral("skipped"), QStringLiteral("tbox_offline"));
            }
            doReset = VehicleGlobals::g_rs485.pendingTripReset;
            if (isDownbound(report1.sxx)) {
                emit logMessage(QStringLiteral(
                    "[客流] 下行终点站已本地保存；未收到 T-Box 时间，待上行第一站出站或 T-Box 上线后发送"));
            } else {
                emit logMessage(QStringLiteral(
                    "[客流] 换程已本地记录；未收到 T-Box 时间，不发送 CAN"));
            }
        }
        scheduleTotalPassengersWrite(totalAfterBoard);
        if (doReset) {
            emit counterResetRequested();
        }
        applyPostTurnoverArrivalIfPending();
        emitVehicleStatusUpdate();
        return;
    }

    if (holdDownboundForUpboundDepart) {
        VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::Idle;
        VehicleGlobals::g_rs485.reportInFlight = true;
        VehicleGlobals::g_rs485.lastFlowRecordId = flowRecordId2;
        VehicleGlobals::g_rs485.totalPassengers = totalAfterBoard;
        scheduleTotalPassengersWrite(totalAfterBoard);
        emit logMessage(QStringLiteral(
            "[客流] 换程仅发送首站上车；下行终点已本地保存，待上行第一站出站发送"));
        emit stationReportReady(report2);
        return;
    }

    {
        VehicleGlobals::g_rs485.reportInFlight = true;
    }

    if (report1.frontDown + report1.rearDown == 0) {
        emit logMessage(QStringLiteral("[客流] 换程第一站 序 %1 零下车，仍发送 CAN")
                            .arg(report1.zdxh));
    }

    emit stationReportReady(report1);
}

void PassengerVehicleStateMachine::emitTurnoverSecondReport()
{
    PassengerStationReport report2;
    int totalAfterBoard = 0;
    {
        report2 = VehicleGlobals::g_rs485.pendingTurnoverSecondReport;
        totalAfterBoard = report2.totalNum;
        VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::FirstStationBoard;
        VehicleGlobals::g_rs485.reportInFlight = true;
        VehicleGlobals::g_rs485.lastFlowRecordId = report2.flowRecordId;
        VehicleGlobals::g_rs485.totalPassengers = totalAfterBoard;
    }

    scheduleTotalPassengersWrite(totalAfterBoard);

    if (report2.frontUp + report2.rearUp == 0) {
        emit logMessage(QStringLiteral("[客流] 换程首站 序 1 零上车，仍发送 CAN"));
    }

    emit stationReportReady(report2);
}

void PassengerVehicleStateMachine::finishTurnoverReports(bool ok)
{
    qint64 recordId2 = 0;
    {
        VehicleGlobals::g_rs485.reportInFlight = false;
        VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::Idle;
        recordId2 = VehicleGlobals::g_rs485.pendingTurnoverSecondReport.flowRecordId;

        if (!ok) {
            if (recordId2 > 0) {
                TrafficDataStore::instance()->updateStationFlowCanStatus(
                    recordId2, QStringLiteral("failed"), QStringLiteral("can_send_failed"));
            }
            VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::FirstStationBoard;
            emit logMessage(QStringLiteral("[CAN] 换程首站 CAN 发送失败，保留计数待重试"));
            return;
        }

        if (recordId2 > 0) {
            TrafficDataStore::instance()->updateStationFlowCanStatus(
                recordId2, QStringLiteral("sent"), QString());
        }

        VehicleGlobals::g_rs485.stationCanSent = true;
        VehicleGlobals::g_rs485.stationArrivingEvent = false;
        VehicleGlobals::g_rs485.frontClosedPending = false;
        VehicleGlobals::g_rs485.rearClosedPending = false;

        emit logMessage(QStringLiteral(
            "[客流] 换程双报 CAN 已完成 终点站下=(%1,%2) 首站上=(%3,%4) 车内=%5")
                            .arg(VehicleGlobals::g_rs485.pendingTripFrontDown)
                            .arg(VehicleGlobals::g_rs485.pendingTripRearDown)
                            .arg(VehicleGlobals::g_rs485.pendingTripFrontUp)
                            .arg(VehicleGlobals::g_rs485.pendingTripRearUp)
                            .arg(VehicleGlobals::g_rs485.pendingTripTotal));
    }
    applyPostTurnoverArrivalIfPending();
    emitVehicleStatusUpdate();
}

void PassengerVehicleStateMachine::applyPostTurnoverArrivalIfPending()
{
    bool startCounting = false;
    Rs485ParsedStationInfo arrival;
    QString logLine;
    {
        if (!VehicleGlobals::g_rs485.hasPendingPostTurnoverArrival) {
            return;
        }
        arrival = VehicleGlobals::g_rs485.pendingPostTurnoverArrival;
        VehicleGlobals::g_rs485.hasPendingPostTurnoverArrival = false;

        VehicleGlobals::g_rs485.sxx = arrival.upDown;
        VehicleGlobals::g_rs485.zdxh = arrival.stationNo;
        VehicleGlobals::g_rs485.stationKnown = true;
        VehicleGlobals::g_rs485.stationName = arrival.stationNameCn;
        VehicleGlobals::g_rs485.announcement = arrival.announcement;
        VehicleGlobals::g_rs485.broadcastKind = rs485BroadcastKindText(arrival.kind);
        VehicleGlobals::g_rs485.stationArriving = arrival.arriving;
        VehicleGlobals::g_rs485.stationCanSent = false;
        onStationArriving();
        startCounting = true;
        logLine = QStringLiteral("[站点] %1 | 序 %2 | %3 | 换程后开始统计与截图")
                      .arg(VehicleGlobals::g_rs485.announcement)
                      .arg(VehicleGlobals::g_rs485.zdxh)
                      .arg((VehicleGlobals::g_rs485.sxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行"));
    }
    if (startCounting) {
        startCountingSession();
    }
    if (!logLine.isEmpty()) {
        // 站点解析只进 RS485 面板，不进运行日志
        emit webRs485Log(logLine);
    }
}

void PassengerVehicleStateMachine::onStationReportCompleted(bool ok)
{
    bool emitSecond = false;
    bool finishTurnover = false;
    qint64 recordId = 0;
    {
        if (VehicleGlobals::g_rs485.turnoverReportStep == VehicleGlobals::Rs485Live::TurnoverReportStep::TerminalAlight) {
            recordId = VehicleGlobals::g_rs485.lastFlowRecordId;
            if (!ok) {
                VehicleGlobals::g_rs485.reportInFlight = false;
                if (recordId > 0) {
                    TrafficDataStore::instance()->updateStationFlowCanStatus(
                        recordId, QStringLiteral("failed"), QStringLiteral("can_send_failed"));
                }
                VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::Idle;
                emit logMessage(QStringLiteral("[CAN] 换程终点站 CAN 发送失败，保留计数待重试"));
                return;
            }
            if (recordId > 0) {
                TrafficDataStore::instance()->updateStationFlowCanStatus(
                    recordId, QStringLiteral("sent"), QString());
            }
            {
                PassengerStationReport held;
                if (loadPendingDownboundTerminal(&held)
                    && recordId > 0 && held.flowRecordId == recordId) {
                    clearPendingDownboundTerminal();
                    emit logMessage(QStringLiteral("[客流] 下行终点站 CAN 已发送，已删除本地缓存"));
                }
            }
            emit logMessage(QStringLiteral("[客流] 换程终点站 CAN 已发送 终点站下=(%1,%2)/(%3,%4) 车内=%5")
                                .arg(VehicleGlobals::g_rs485.pendingTripFrontDown)
                                .arg(VehicleGlobals::g_rs485.pendingTripRearDown)
                                .arg(VehicleGlobals::g_rs485.pendingTripFrontUp)
                                .arg(VehicleGlobals::g_rs485.pendingTripRearUp)
                                .arg(VehicleGlobals::g_rs485.totalPassengers));
            emit logMessage(QStringLiteral("[CAN] 换程终点站已发送，%1 ms 后发送第一站")
                                .arg(kTurnoverSecondReportDelayMs));
            emitSecond = true;
        } else if (VehicleGlobals::g_rs485.turnoverReportStep == VehicleGlobals::Rs485Live::TurnoverReportStep::FirstStationBoard) {
            finishTurnover = true;
        } else {
            VehicleGlobals::g_rs485.reportInFlight = false;
            recordId = VehicleGlobals::g_rs485.lastFlowRecordId;

            if (!ok) {
                if (recordId > 0) {
                    TrafficDataStore::instance()->updateStationFlowCanStatus(
                        recordId, QStringLiteral("failed"), QStringLiteral("can_send_failed"));
                }
                if (VehicleGlobals::g_rs485.terminalAlightRetryInFlight) {
                    VehicleGlobals::g_rs485.terminalAlightRetryInFlight = false;
                    VehicleGlobals::g_rs485.hasPendingTerminalAlightRetry = true;
                    VehicleGlobals::g_rs485.pendingTerminalAlightRetry = VehicleGlobals::g_rs485.terminalAlightRetryBackup;
                    VehicleGlobals::g_rs485.pendingTerminalAlightFlowId = recordId;
                    emit logMessage(QStringLiteral("[CAN] 终点站补发失败，待 T-Box 在线后重试"));
                } else {
                    emit logMessage(QStringLiteral("[CAN] 客流汇总发送失败，保留计数待重试"));
                }
                return;
            }

            if (VehicleGlobals::g_rs485.terminalAlightRetryInFlight) {
                VehicleGlobals::g_rs485.terminalAlightRetryInFlight = false;
            }

            if (recordId > 0) {
                TrafficDataStore::instance()->updateStationFlowCanStatus(
                    recordId, QStringLiteral("sent"), QString());
            }

            if (VehicleGlobals::g_rs485.pendingTripReset) {
                VehicleGlobals::g_rs485.frontClosedPending = false;
                VehicleGlobals::g_rs485.rearClosedPending = false;
            }

            VehicleGlobals::g_rs485.stationCanSent = true;
            VehicleGlobals::g_rs485.stationArrivingEvent = false;

            emit logMessage(QStringLiteral("[客流] 站点 CAN 已发送 up/down=(%1,%2)/(%3,%4) 车内=%5")
                                .arg(VehicleGlobals::g_rs485.pendingTripFrontUp)
                                .arg(VehicleGlobals::g_rs485.pendingTripFrontDown)
                                .arg(VehicleGlobals::g_rs485.pendingTripRearUp)
                                .arg(VehicleGlobals::g_rs485.pendingTripRearDown)
                                .arg(VehicleGlobals::g_rs485.pendingTripTotal));

            if (VehicleGlobals::g_rs485.terminalPending) {
                emit logMessage(QStringLiteral(
                    "[od_pp] 终点站已到，当前行程仍在截图，待后台扫描处理"));
                VehicleGlobals::g_rs485.terminalPending = false;
            }
        }
    }

    if (emitSecond) {
        scheduleTurnoverSecondReportLocked();
        return;
    }
    if (finishTurnover) {
        finishTurnoverReports(ok);
        return;
    }
    emitVehicleStatusUpdate();
}

void PassengerVehicleStateMachine::onStationArriving()
{
    VehicleGlobals::g_rs485.stationArrivingEvent = true;
    VehicleGlobals::g_rs485.stationCanSent = false;
    VehicleGlobals::g_rs485.arrivalTimer.restart();
}

void PassengerVehicleStateMachine::notifyTripSessionMaybeStarted(quint8 sxx)
{
    const QString folder =
        QFileInfo(TrafficDataStore::instance()->sessionRootDir()).fileName();
    if (folder.isEmpty()) {
        return;
    }
    if (folder == VehicleGlobals::g_rs485.tripFolderName
        && (VehicleGlobals::g_rs485.tripPhase == TripRunPhase::Running || VehicleGlobals::g_rs485.tripPhase == TripRunPhase::Terminal)) {
        return;
    }

    if (!VehicleGlobals::g_rs485.tripFolderName.isEmpty()
        && (VehicleGlobals::g_rs485.tripPhase == TripRunPhase::Running || VehicleGlobals::g_rs485.tripPhase == TripRunPhase::Terminal)) {
        emit logMessage(QStringLiteral("[行程] 上一趟结束 %1").arg(VehicleGlobals::g_rs485.tripFolderName));
    }

    VehicleGlobals::g_rs485.tripFolderName = folder;
    VehicleGlobals::g_rs485.tripPhase = TripRunPhase::Running;
    emit logMessage(QStringLiteral("[行程] 线路开始 %1 | %2")
                        .arg(VehicleGlobals::g_rs485.tripFolderName)
                        .arg((sxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行")));
}

void PassengerVehicleStateMachine::beginTerminalTurnoverLocked(quint8 terminalZdxh,
                                                               quint8 newSxx)
{
    stopTerminalNextStopTimerLocked();
    stopTurnoverSecondReportTimerLocked();
    VehicleGlobals::g_rs485.terminalTimeoutHandled = false;
    VehicleGlobals::g_rs485.terminalPending = false;

    VehicleGlobals::g_rs485.turnoverTerminalZdxh = terminalZdxh;
    VehicleGlobals::g_rs485.turnoverOldSxx = VehicleGlobals::g_rs485.sxx;
    VehicleGlobals::g_rs485.turnoverOldTripRoot = TrafficDataStore::instance()->sessionRootDir();
    VehicleGlobals::g_rs485.turnoverTrigger = VehicleGlobals::Rs485Live::TurnoverTrigger::None;
    VehicleGlobals::g_rs485.turnoverReportStep = VehicleGlobals::Rs485Live::TurnoverReportStep::Idle;
    VehicleGlobals::g_rs485.hasPendingPostTurnoverArrival = false;
    VehicleGlobals::g_rs485.hasPendingTerminalAlightRetry = false;
    VehicleGlobals::g_rs485.terminalAlightRetryInFlight = false;
    VehicleGlobals::g_rs485.pendingTerminalAlightFlowId = 0;
    VehicleGlobals::g_rs485.pendingTurnoverSecondReport = PassengerStationReport{};

    // 上下行切换/换程：清车内人数与本站汇总残留，新趟从 0 起算
    VehicleGlobals::g_rs485.totalPassengers = 0;
    VehicleGlobals::g_rs485.frontClosedPending = false;
    VehicleGlobals::g_rs485.rearClosedPending = false;
    VehicleGlobals::g_rs485.stationArrivingEvent = false;
    VehicleGlobals::g_rs485.reportInFlight = false;
    VehicleGlobals::g_rs485.pendingTripReset = false;
    VehicleGlobals::g_rs485.pendingTripFrontUp = 0;
    VehicleGlobals::g_rs485.pendingTripFrontDown = 0;
    VehicleGlobals::g_rs485.pendingTripRearUp = 0;
    VehicleGlobals::g_rs485.pendingTripRearDown = 0;
    VehicleGlobals::g_rs485.pendingTripTotal = 0;
    VehicleGlobals::g_rs485.lastFlowRecordId = 0;
    scheduleTotalPassengersWrite(0);

    VehicleGlobals::g_rs485.sxx = newSxx;
    VehicleGlobals::g_rs485.zdxh = 1;
    VehicleGlobals::g_rs485.stationKnown = true;
    VehicleGlobals::g_rs485.stationArriving = true;
    VehicleGlobals::g_rs485.stationCanSent = false;
    VehicleGlobals::g_rs485.tripPhase = TripRunPhase::Running;
    VehicleGlobals::g_rs485.terminalTurnoverActive = true;
    VehicleGlobals::g_rs485.broadcastKind = rs485BroadcastKindText(StationBroadcastKind::Origin);
    VehicleGlobals::g_rs485.announcement = QStringLiteral("终点站换程 首站 序 1");
    emit logMessage(QStringLiteral("[客流] 上下行切换/换程：进入换程窗口，检测计数保持不复位"));

    const QDateTime tripTime = tripNamingDateTime();

    const QString nextRoot =
        TrafficDataStore::instance()->prepareNextTripFolder(VehicleGlobals::g_rs485.sxx, tripTime);
    const QString protocol =
        Rs485ProtocolRegistry::activeProtocolMode() == Rs485ProtocolMode::Bastong
            ? QStringLiteral("巴士通 cmd01/换程")
            : QStringLiteral("拓华 cmd04");
    emit logMessage(QStringLiteral(
        "[存储] %1 换程：终点站序 %2 下车→%3 新趟首站上→%4")
                        .arg(protocol, QString::number(terminalZdxh),
                             QFileInfo(VehicleGlobals::g_rs485.turnoverOldTripRoot).fileName(),
                             QFileInfo(nextRoot).fileName()));
    startTerminalNextStopTimerLocked();
}

void PassengerVehicleStateMachine::enterTerminalTripPhase()
{
    if (VehicleGlobals::g_rs485.tripPhase == TripRunPhase::Waiting) {
        notifyTripSessionMaybeStarted(VehicleGlobals::g_rs485.sxx);
    }
    if (VehicleGlobals::g_rs485.tripPhase != TripRunPhase::Terminal) {
        VehicleGlobals::g_rs485.tripPhase = TripRunPhase::Terminal;
        const QString folder = VehicleGlobals::g_rs485.tripFolderName.isEmpty()
            ? QFileInfo(TrafficDataStore::instance()->sessionRootDir()).fileName()
            : VehicleGlobals::g_rs485.tripFolderName;
        if (!folder.isEmpty()) {
            VehicleGlobals::g_rs485.tripFolderName = folder;
        }
        VehicleGlobals::g_rs485.turnoverTerminalZdxh = VehicleGlobals::g_rs485.zdxh;
        VehicleGlobals::g_rs485.turnoverOldSxx = VehicleGlobals::g_rs485.sxx;
        VehicleGlobals::g_rs485.turnoverOldTripRoot = TrafficDataStore::instance()->sessionRootDir();
        startTerminalNextStopTimerLocked();
        emit logMessage(QStringLiteral("[行程] 线路到达终点站 %1").arg(VehicleGlobals::g_rs485.tripFolderName));
    }
}

void PassengerVehicleStateMachine::tryCreatePendingTripFolderFromTbox()
{
    if (VehicleGlobals::g_rs485.tripFolderCreated
        && TrafficDataStore::instance()->hasActiveSession()) {
        return;
    }
    const QDateTime tripTime = VehicleGlobals::canDateTime();
    if (!tripTime.isValid()) {
        return;
    }

    const quint8 sxx = VehicleGlobals::g_rs485.sxx;
    TrafficDataStore::instance()->beginTripSession(sxx, tripTime);
    emit cropIdsResetRequested();
    notifyTripSessionMaybeStarted(sxx);
    VehicleGlobals::g_rs485.tripFolderCreated = true;
    emit logMessage(QStringLiteral("[存储] 收到 T-Box 时间，新建趟次目录 %1")
                        .arg(TrafficDataStore::instance()->sessionRootDir()));
    emitVehicleStatusUpdate();
}

void PassengerVehicleStateMachine::tryCreateTripFolderAtStationOne(quint8 sxx, quint8 stationNo)
{
    const QDateTime tripTime = tripNamingDateTime();
    if (!tripTime.isValid()) {
        emit logMessage(QStringLiteral("[存储] 站序 1：尚未收到 CAN 时间，暂缓建趟次目录"));
        return;
    }

    if (Rs485ProtocolRegistry::activeProtocolMode() == Rs485ProtocolMode::Tuohua) {
        if (stationNo != 1) {
            return;
        }

        const quint8 dir = static_cast<quint8>(sxx & 1);
        const int savedDir = TrafficDataStore::readTuohuaSavedTripDirection();
        if (savedDir >= 0 && savedDir == static_cast<int>(dir)) {
            emit logMessage(QStringLiteral(
                "[存储] 拓华站序 1，上下行未切换(%1)，跳过建目录")
                                .arg(dir ? QStringLiteral("下行") : QStringLiteral("上行")));
            return;
        }

        TrafficDataStore::instance()->beginTripSession(sxx, tripTime);
        emit cropIdsResetRequested();
        notifyTripSessionMaybeStarted(sxx);
        TrafficDataStore::writeTuohuaSavedTripDirection(dir);
        VehicleGlobals::g_rs485.tripFolderCreated = true;
        const QString prevName =
            QFileInfo(TrafficDataStore::instance()->previousSessionRootDir()).fileName();
        emit logMessage(QStringLiteral("[存储] 拓华站序 1 %1新建趟次目录 %2%3")
                            .arg(savedDir < 0 ? QStringLiteral("首次，")
                                              : QStringLiteral("上下行切换，"),
                                 TrafficDataStore::instance()->sessionRootDir(),
                                 prevName.isEmpty()
                                     ? QString()
                                     : QStringLiteral("（首站下车→%1）").arg(prevName)));
        return;
    }

    if (stationNo != 1) {
        return;
    }

    const bool sameTripActive = VehicleGlobals::g_rs485.tripFolderCreated
        && TrafficDataStore::instance()->hasActiveSession()
        && VehicleGlobals::g_rs485.tripPhase != TripRunPhase::Terminal;
    if (sameTripActive) {
        emit logMessage(QStringLiteral("[存储] 站序 1，本趟目录已存在 %1，跳过")
                            .arg(TrafficDataStore::instance()->sessionRootDir()));
        return;
    }

    TrafficDataStore::instance()->beginTripSession(sxx, tripTime);
        emit cropIdsResetRequested();
    notifyTripSessionMaybeStarted(sxx);
    VehicleGlobals::g_rs485.tripFolderCreated = true;
    const QString prevName =
        QFileInfo(TrafficDataStore::instance()->previousSessionRootDir()).fileName();
    emit logMessage(QStringLiteral("[存储] 站序 1 起点，新建趟次目录 %1%2")
                        .arg(TrafficDataStore::instance()->sessionRootDir(),
                             prevName.isEmpty()
                                 ? QString()
                                 : QStringLiteral("（首站下车→%1）").arg(prevName)));
}

void PassengerVehicleStateMachine::emitVehicleStatusUpdate(bool force)
{
    // 接收端（Web/UI）均为 latest-wins mailbox，此处不再做定时合并队列
    notifyUiStatus(force);
}

void PassengerVehicleStateMachine::onTerminalNextStopTimeout()
{
    // 已取消 5 分钟超时自动换程/上报；下行终点站只在上行第一站出站时发送。
}

void PassengerVehicleStateMachine::beginTurnoverTimeoutReport(
    const CounterSnapshot &counters)
{
    PassengerStationReport report;
    bool skipCanSend = false;
    bool queueRetry = false;
    qint64 flowRecordId = 0;
    TrafficDataStore::StationFlowRecord flowRecord;
    QString oldTripFolder;
    QString newTripFolder;
    quint8 newSxx = 0;
    int totalAfterAlight = 0;

    {
        if (VehicleGlobals::g_rs485.reportInFlight) {
            return;
        }

        stopTerminalNextStopTimerLocked();
        stopTurnoverSecondReportTimerLocked();
        VehicleGlobals::g_rs485.terminalTimeoutHandled = true;
        totalAfterAlight = 0;

        const quint8 terminalZdxh =
            VehicleGlobals::g_rs485.turnoverTerminalZdxh > 0 ? VehicleGlobals::g_rs485.turnoverTerminalZdxh : VehicleGlobals::g_rs485.zdxh;
        const quint8 oldSxx = VehicleGlobals::g_rs485.turnoverOldSxx;
        newSxx = oldSxx;

        report.sxx = oldSxx;
        report.zdxh = terminalZdxh;
        report.frontUp = 0;
        report.rearUp = 0;
        report.frontDown = counters.frontDown;
        report.rearDown = counters.rearDown;
        report.totalNum = totalAfterAlight;
        report.foH = VehicleGlobals::g_rs485.foH;
        report.foM = VehicleGlobals::g_rs485.foM;
        report.foS = VehicleGlobals::g_rs485.foS;
        report.fcH = VehicleGlobals::g_rs485.fcH;
        report.fcM = VehicleGlobals::g_rs485.fcM;
        report.fcS = VehicleGlobals::g_rs485.fcS;
        report.roH = VehicleGlobals::g_rs485.roH;
        report.roM = VehicleGlobals::g_rs485.roM;
        report.roS = VehicleGlobals::g_rs485.roS;
        report.rcH = VehicleGlobals::g_rs485.rcH;
        report.rcM = VehicleGlobals::g_rs485.rcM;
        report.rcS = VehicleGlobals::g_rs485.rcS;
        report.resetCounters = true;

        oldTripFolder = QFileInfo(VehicleGlobals::g_rs485.turnoverOldTripRoot.isEmpty()
                                      ? TrafficDataStore::instance()->sessionRootDir()
                                      : VehicleGlobals::g_rs485.turnoverOldTripRoot)
                            .fileName();

        const QDateTime tripTime = tripNamingDateTime();

        TrafficDataStore *store = TrafficDataStore::instance();
        const QString sessionBefore = store->sessionRootDir();
        const QString expectedFolder = TrafficDataStore::buildTripFolderName(newSxx, tripTime);
        const QString prepared = store->preparedNextTripRoot();
        if (prepared.isEmpty() || !prepared.endsWith(expectedFolder)) {
            store->prepareNextTripFolder(newSxx, tripTime);
        }
        store->commitPreparedNextTripFolder();
        if (store->sessionRootDir() == sessionBefore || store->sessionRootDir().isEmpty()) {
            store->beginTripSession(newSxx, tripTime);
        }
        newTripFolder = QFileInfo(store->sessionRootDir()).fileName();

        VehicleGlobals::g_rs485.sxx = newSxx;
        VehicleGlobals::g_rs485.zdxh = 1;
        VehicleGlobals::g_rs485.terminalPending = false;
        VehicleGlobals::g_rs485.terminalTurnoverActive = false;
        VehicleGlobals::g_rs485.turnoverTrigger = VehicleGlobals::Rs485Live::TurnoverTrigger::None;
        VehicleGlobals::g_rs485.tripFolderCreated = true;

        flowRecord = buildFlowRecordLocked(counters, totalAfterAlight);
        flowRecord.sxx = report.sxx;
        flowRecord.zdxh = report.zdxh;
        flowRecord.tripFolder = oldTripFolder;
        flowRecord.frontUp = 0;
        flowRecord.rearUp = 0;
        flowRecord.frontDown = counters.frontDown;
        flowRecord.rearDown = counters.rearDown;
        flowRecord.totalNum = totalAfterAlight;
        flowRecord.announcement =
            QStringLiteral("终点站超时换程-下车 序 %1").arg(report.zdxh);

        skipCanSend = !canSendCanNowLocked();
        queueRetry = skipCanSend;
        if (skipCanSend) {
            persistStationFlowLocked(flowRecord, QStringLiteral("deferred"),
                                    QStringLiteral("tbox_offline"), &flowRecordId);
        } else {
            persistStationFlowLocked(flowRecord, QStringLiteral("pending"), QString(),
                                    &flowRecordId);
        }
        report.flowRecordId = flowRecordId;

        VehicleGlobals::g_rs485.totalPassengers = totalAfterAlight;
        VehicleGlobals::g_rs485.pendingTripReset = true;
        VehicleGlobals::g_rs485.pendingTripFrontUp = counters.frontUp;
        VehicleGlobals::g_rs485.pendingTripFrontDown = counters.frontDown;
        VehicleGlobals::g_rs485.pendingTripRearUp = counters.rearUp;
        VehicleGlobals::g_rs485.pendingTripRearDown = counters.rearDown;
        VehicleGlobals::g_rs485.pendingTripTotal = totalAfterAlight;
        VehicleGlobals::g_rs485.stationCanSent = queueRetry;
        VehicleGlobals::g_rs485.stationArrivingEvent = false;

        if (queueRetry) {
            VehicleGlobals::g_rs485.hasPendingTerminalAlightRetry = true;
            VehicleGlobals::g_rs485.pendingTerminalAlightRetry = report;
            VehicleGlobals::g_rs485.pendingTerminalAlightFlowId = flowRecordId;
        } else {
            VehicleGlobals::g_rs485.reportInFlight = true;
            VehicleGlobals::g_rs485.lastFlowRecordId = flowRecordId;
        }
    }

    emit cropIdsResetRequested();
    notifyTripSessionMaybeStarted(newSxx);
    emit logMessage(QStringLiteral(
        "[行程] 终点站超时换程：上一趟 %1 结束，新趟 %2 | 终点站下 %3")
                        .arg(oldTripFolder, newTripFolder)
                        .arg(report.frontDown + report.rearDown));

    scheduleTotalPassengersWrite(totalAfterAlight);

    if (queueRetry) {
        emit logMessage(QStringLiteral(
            "[客流] 终点站客流已本地记录；T-Box 离线，待上线后补发 CAN"));
        emit counterResetRequested();
        emitVehicleStatusUpdate();
        return;
    }

    emit stationReportReady(report);
}

void PassengerVehicleStateMachine::tryFlushPendingTerminalAlightRetry()
{
    PassengerStationReport report;
    qint64 flowRecordId = 0;
    {
        if (!VehicleGlobals::g_rs485.hasPendingTerminalAlightRetry || VehicleGlobals::g_rs485.reportInFlight) {
            return;
        }
        if (!canSendCanNowLocked()) {
            return;
        }
        report = VehicleGlobals::g_rs485.pendingTerminalAlightRetry;
        flowRecordId = VehicleGlobals::g_rs485.pendingTerminalAlightFlowId;
        VehicleGlobals::g_rs485.hasPendingTerminalAlightRetry = false;
        VehicleGlobals::g_rs485.pendingTerminalAlightFlowId = 0;
        VehicleGlobals::g_rs485.terminalAlightRetryBackup = report;
        VehicleGlobals::g_rs485.terminalAlightRetryInFlight = true;
        VehicleGlobals::g_rs485.reportInFlight = true;
        VehicleGlobals::g_rs485.lastFlowRecordId = flowRecordId;
        VehicleGlobals::g_rs485.stationCanSent = false;
    }

    if (flowRecordId > 0) {
        TrafficDataStore::instance()->updateStationFlowCanStatus(
            flowRecordId, QStringLiteral("pending"), QString());
    }
    emit logMessage(QStringLiteral(
        "[CAN] T-Box 已在线，补发终点站客流 CAN 序 %1 下=%2")
                        .arg(report.zdxh)
                        .arg(report.frontDown + report.rearDown));
    emit stationReportReady(report);
}
