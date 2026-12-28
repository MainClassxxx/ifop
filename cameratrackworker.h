#ifndef CAMERATRACKWORKER_H
#define CAMERATRACKWORKER_H

#include "types.h"
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThread>
#include <QWaitCondition>
#include <atomic>

class VisionStateSnapshot;

/**
 * 单路线程组：捕获线程 + 推理线程完全隔离。
 * 捕获只取最新帧写入 mailbox；推理线程独占 RKNN 上下文（不绑定 NPU 核心）。
 * 前/后两路各一套实例，互不影响。
 */
class CameraTrackWorker : public QThread
{
    Q_OBJECT
public:
    explicit CameraTrackWorker(const QString &device, CameraRole role, QObject *parent = nullptr);
    ~CameraTrackWorker() override;

    void setModelPath(const QString &path);
    void setVisionSnapshot(VisionStateSnapshot *snapshot);

    /** 仅置停止标志，不阻塞调用线程。 */
    void requestStop();
    /** 停止并等待线程结束（析构/进程退出时使用）。 */
    void requestStopAndWait(int timeoutMs = 8000);

public slots:
    void resetLaneState();
    void resetSavedCropIds();
    void setInferLoaded(bool loaded);
    void setInferAlways(bool always);

signals:
    void modelLoadFinished(bool ok, const QString &error);
    /** 仅计数，轻量 Queued 到主线程，避免 1080p SharedFrame 堆积。 */
    void laneCountsReady(int up, int down);
    /** 带帧：投递到对应路的 LaneVideoOutputThread::postFrame（mailbox），勿 Queued 堆积。 */
    void laneFrameReady(SharedFrame frame, int up, int down);
    void errorOccurred(const QString &err);

protected:
    void run() override;

private:
    class InferThread;

    void captureLoop();
    void inferenceLoop();
    void publishLatestFrame(QImage frame);
    bool takeLatestFrame(QImage *out);
    void wakeFrameWaiters();

    QString m_device;
    QString m_modelPath;
    CameraRole m_role = CameraRole::Front;
    VisionStateSnapshot *m_visionSnapshot = nullptr;
    std::atomic<bool> m_running{true};
    std::atomic<bool> m_resetLaneRequested{false};
    std::atomic<bool> m_resetCropIdsRequested{false};
    std::atomic<bool> m_inferLoaded{false};
    std::atomic<bool> m_inferAlways{true};

    QMutex m_frameMutex;
    QWaitCondition m_frameCond;
    QImage m_pendingFrame;
    bool m_pendingFrameReady = false;
};

#endif // CAMERATRACKWORKER_H
