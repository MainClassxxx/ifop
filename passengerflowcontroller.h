#ifndef PASSENGERFLOWCONTROLLER_H
#define PASSENGERFLOWCONTROLLER_H

#include "passengerstationreport.h"
#include <QObject>
#include <QString>

class PassengerCanProtocol;
class PassengerVehicleStateMachine;
class PassengerVisionCoordinator;
class VideoOutputThread;
class CameraTrackWorker;

class PassengerFlowController : public QObject
{
    Q_OBJECT
public:
    explicit PassengerFlowController(PassengerVehicleStateMachine *state,
                                     PassengerCanProtocol *canProto,
                                     QObject *parent = nullptr);
    ~PassengerFlowController() override;

    void setVideoOutput(VideoOutputThread *videoOutput);
    void stopVisionProducer();
    void startInitializeAsync();
    void sendOdResultsForTrip(const QString &tripFolderName);
    void requestStationReport(bool resetCounters, bool force);
    Q_INVOKABLE void refreshVehicleStatusUi();
    bool tboxTimeSendReady() const;
    CameraTrackWorker *frontWorker() const;
    CameraTrackWorker *rearWorker() const;

signals:
    void logMessage(const QString &msg);
    void errorOccurred(const QString &err);
    void engineReady(bool ok);
    void pipelineWorkersStarted();
    void frontLaneError(const QString &err);
    void rearLaneError(const QString &err);
    void tboxTimeSendReadyChanged(bool ready);

private slots:
    void postStationReport(const PassengerStationReport &report);

private:
    void wireModules();
    void ensureCanProtocol();
    void shutdownCanReporter();
    void postOdResultsForTripInternal(const QString &tripFolderName);

    PassengerCanProtocol *m_canProto = nullptr;
    PassengerVehicleStateMachine *m_state = nullptr;
    PassengerVisionCoordinator *m_vision = nullptr;
};

#endif // PASSENGERFLOWCONTROLLER_H
