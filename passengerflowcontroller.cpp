#include "passengerflowcontroller.h"
#include "cameratrackworker.h"
#include "passengercanprotocol.h"
#include "passengervehiclestatemachine.h"
#include "passengervisioncoordinator.h"
#include "videooutputthread.h"
#include "apppaths.h"
#include <QMetaObject>

PassengerFlowController::PassengerFlowController(PassengerVehicleStateMachine *state,
                                                 PassengerCanProtocol *canProto,
                                                 QObject *parent)
    : QObject(parent)
    , m_canProto(canProto)
    , m_state(state)
{
    qRegisterMetaType<Rs485ParsedStationInfo>("Rs485ParsedStationInfo");
    qRegisterMetaType<PassengerCanProtocol::TripSummaryRequest>(
        "PassengerCanProtocol::TripSummaryRequest");
    qRegisterMetaType<PassengerStationReport>("PassengerStationReport");

    m_vision = new PassengerVisionCoordinator(m_state, this);
    if (canProto) {
        connect(canProto, &PassengerCanProtocol::tripSummarySent, m_state,
                &PassengerVehicleStateMachine::onStationReportCompleted, Qt::QueuedConnection);
        connect(canProto, &PassengerCanProtocol::tripSummarySent, this,
                [this](bool ok) {
                    if (ok && m_state->pendingCounterReset()
                        && !m_state->deferCounterResetForTurnover()) {
                        m_vision->resetCountingState();
                        m_state->clearPendingCounterReset();
                    }
                },
                Qt::QueuedConnection);
        connect(canProto, &PassengerCanProtocol::logMessage, this,
                &PassengerFlowController::logMessage, Qt::QueuedConnection);
    }
    wireModules();
}

void PassengerFlowController::setVideoOutput(VideoOutputThread *videoOutput)
{
    if (m_vision) {
        m_vision->setVideoOutput(videoOutput);
    }
}

void PassengerFlowController::stopVisionProducer()
{
    if (m_vision) {
        m_vision->stopCameras();
    }
}

PassengerFlowController::~PassengerFlowController()
{
    m_vision->stopCameras();
    m_vision->abortInference();
    shutdownCanReporter();
}

void PassengerFlowController::wireModules()
{
    connect(m_state, &PassengerVehicleStateMachine::logMessage, this,
            &PassengerFlowController::logMessage, Qt::QueuedConnection);
    connect(m_vision, &PassengerVisionCoordinator::logMessage, this,
            &PassengerFlowController::logMessage, Qt::QueuedConnection);
    connect(m_vision, &PassengerVisionCoordinator::errorOccurred, this,
            &PassengerFlowController::errorOccurred);

    // CAN/站点状态由 SM→Web Direct 组包发 WS；桌面 UI 另行 Queued；勿 BlockingQueued
    connect(m_vision, &PassengerVisionCoordinator::engineReady, this,
            &PassengerFlowController::engineReady);
    connect(m_vision, &PassengerVisionCoordinator::pipelineWorkersStarted, this,
            &PassengerFlowController::pipelineWorkersStarted);
    connect(m_vision, &PassengerVisionCoordinator::frontLaneError, this,
            &PassengerFlowController::frontLaneError);
    connect(m_vision, &PassengerVisionCoordinator::rearLaneError, this,
            &PassengerFlowController::rearLaneError);

    connect(m_state, &PassengerVehicleStateMachine::stationReportReady, this,
            &PassengerFlowController::postStationReport, Qt::QueuedConnection);
    connect(m_state, &PassengerVehicleStateMachine::finalizeReportRequested, this,
            [this](bool resetCounters, bool force) {
                requestStationReport(resetCounters, force);
            },
            Qt::QueuedConnection);
    connect(m_state, &PassengerVehicleStateMachine::counterResetRequested, m_vision,
            &PassengerVisionCoordinator::resetCountingState, Qt::DirectConnection);
    connect(m_state, &PassengerVehicleStateMachine::tboxTimeSendReadyChanged, this,
            &PassengerFlowController::tboxTimeSendReadyChanged, Qt::QueuedConnection);
}

void PassengerFlowController::ensureCanProtocol()
{
    if (!m_canProto) {
        emit logMessage(QStringLiteral("[CAN] 协议未就绪"));
    }
}

void PassengerFlowController::shutdownCanReporter()
{
    if (m_canProto) {
        disconnect(m_canProto, nullptr, this, nullptr);
    }
}

void PassengerFlowController::postStationReport(const PassengerStationReport &report)
{
    if (!m_canProto) {
        emit logMessage(QStringLiteral("[CAN] 客流汇总未发送：CAN 未就绪"));
        m_state->onStationReportCompleted(false);
        return;
    }

    PassengerCanProtocol::TripSummaryRequest request;
    request.sxx = report.sxx;
    request.zdxh = report.zdxh;
    request.frontUp = report.frontUp;
    request.frontDown = report.frontDown;
    request.rearUp = report.rearUp;
    request.rearDown = report.rearDown;
    request.totalNum = report.totalNum;
    request.foH = report.foH;
    request.foM = report.foM;
    request.foS = report.foS;
    request.fcH = report.fcH;
    request.fcM = report.fcM;
    request.fcS = report.fcS;
    request.roH = report.roH;
    request.roM = report.roM;
    request.roS = report.roS;
    request.rcH = report.rcH;
    request.rcM = report.rcM;
    request.rcS = report.rcS;

    QMetaObject::invokeMethod(
        m_canProto, "postTripSummaryRequest", Qt::QueuedConnection,
        Q_ARG(PassengerCanProtocol::TripSummaryRequest, request));
}

CameraTrackWorker *PassengerFlowController::frontWorker() const
{
    return m_vision ? m_vision->frontWorker() : nullptr;
}

CameraTrackWorker *PassengerFlowController::rearWorker() const
{
    return m_vision ? m_vision->rearWorker() : nullptr;
}

bool PassengerFlowController::tboxTimeSendReady() const
{
    return m_state ? m_state->tboxTimeSendReady() : false;
}

void PassengerFlowController::startInitializeAsync()
{
    AppPaths::ensureLayout();
    AppPaths::ensureDir(AppPaths::inferenceOutputDir());

    ensureCanProtocol();
    QMetaObject::invokeMethod(m_state, "loadTotalPassengersFromFile", Qt::QueuedConnection);
    QMetaObject::invokeMethod(m_state, "initializeDefaultFirstStation", Qt::QueuedConnection);
    m_vision->startAsync();
}

void PassengerFlowController::sendOdResultsForTrip(const QString &tripFolderName)
{
    if (!tboxTimeSendReady()) {
        emit logMessage(QStringLiteral(
            "[CAN] OD 未发送 %1：未收到 T-Box 时间").arg(tripFolderName));
        return;
    }
    postOdResultsForTripInternal(tripFolderName);
}

void PassengerFlowController::postOdResultsForTripInternal(const QString &tripFolderName)
{
    if (tripFolderName.isEmpty()) {
        return;
    }
    if (!m_canProto) {
        emit logMessage(QStringLiteral("[CAN] OD 未发送：CAN 未就绪 %1").arg(tripFolderName));
        return;
    }
    const QString path = AppPaths::odPpSuccessFile(tripFolderName);
    const int repeatEach = 1; // 完成帧发 1 次；每组 od_info1+od_info2 内部连发 5 次
    QMetaObject::invokeMethod(
        m_canProto, "postOdResultFile", Qt::QueuedConnection, Q_ARG(QString, tripFolderName),
        Q_ARG(QString, path), Q_ARG(int, repeatEach));
}

void PassengerFlowController::requestStationReport(bool resetCounters, bool force)
{
    m_state->requestStationReport(m_vision->counterSnapshot(), resetCounters, force);
}

void PassengerFlowController::refreshVehicleStatusUi()
{
    if (m_state) {
        m_state->notifyUiStatus();
    }
}
