#ifndef PASSENGERVISIONCOORDINATOR_H
#define PASSENGERVISIONCOORDINATOR_H

#include "cameratrackworker.h"
#include "passengervehiclestatemachine.h"
#include <QObject>
#include <QTimer>
#include <atomic>

class VideoOutputThread;

/** 视觉子系统：前/后 CameraTrackWorker（每路捕获+推理隔离）+ 原子计数快照。 */
class PassengerVisionCoordinator : public QObject
{
    Q_OBJECT
public:
    using CounterSnapshot = PassengerVehicleStateMachine::CounterSnapshot;

    explicit PassengerVisionCoordinator(PassengerVehicleStateMachine *stateMachine,
                                        QObject *parent = nullptr);
    ~PassengerVisionCoordinator() override;

    void setVideoOutput(VideoOutputThread *videoOutput);
    void startAsync();
    void stopCameras();
    void abortInference();

    CameraTrackWorker *frontWorker() const;
    CameraTrackWorker *rearWorker() const;
    CounterSnapshot counterSnapshot() const;

public slots:
    void resetCountingState();
    void onFrontLaneCounts(int up, int down);
    void onRearLaneCounts(int up, int down);

signals:
    void logMessage(const QString &msg);
    void errorOccurred(const QString &err);
    /** 两路 worker 已创建并启动，Web 可立即绑定视频/错误信号。 */
    void pipelineWorkersStarted();
    void frontLaneError(const QString &err);
    void rearLaneError(const QString &err);
    /** 两路均完成 RKNN 加载阶段后的汇总（不阻塞单路推流）。 */
    void engineReady(bool ok);

private:
    void startInferLoadProgressTimer(const QString &message);
    void stopInferLoadProgressTimer();
    void onLaneLoadFinished(bool isFront, bool ok, const QString &error);
    void onLaneLoadTimeout(bool isFront);
    void tryFinishDualLoad();
    void startPipelineWorkers();
    void applyInferLoaded(CameraTrackWorker *worker, bool loaded);
    void stopSingleLane(bool isFront);
    void markLaneSkipped(bool isFront, const QString &reason);

    PassengerVehicleStateMachine *m_stateMachine = nullptr;
    VideoOutputThread *m_videoOutput = nullptr;
    CameraTrackWorker *m_frontWorker = nullptr;
    CameraTrackWorker *m_rearWorker = nullptr;
    std::atomic<int> m_frontUp{0};
    std::atomic<int> m_frontDown{0};
    std::atomic<int> m_rearUp{0};
    std::atomic<int> m_rearDown{0};
    bool m_frontLoadDone = false;
    bool m_rearLoadDone = false;
    bool m_frontLoadOk = false;
    bool m_rearLoadOk = false;
    QTimer *m_inferLoadProgressTimer = nullptr;
    QTimer *m_frontLoadTimeoutTimer = nullptr;
    QTimer *m_rearLoadTimeoutTimer = nullptr;
};

#endif // PASSENGERVISIONCOORDINATOR_H
