#ifndef SCREENSHOTTHREAD_H
#define SCREENSHOTTHREAD_H

#include "types.h"
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QThread>
#include <QVector>
#include <atomic>

class VisionStateSnapshot;
class ScreenshotThread;

struct ScreenshotCandidate
{
    CameraRole role = CameraRole::Front;
    SharedFrame frame;
    QVector<Track> tracks;
    VisionStateSnapshot *visionState = nullptr;
};

/** 在专用线程完成截图判定、去重、裁剪请求。 */
class ScreenshotWorker : public QObject
{
    Q_OBJECT
public:
    void setOwner(ScreenshotThread *owner) { m_owner = owner; }
public slots:
    void drainFront();
    void drainRear();
    void resetFrontIds();
    void resetRearIds();
    void resetAllIds();
private:
    void drain(CameraRole role);
    void process(const ScreenshotCandidate &candidate);
    ScreenshotThread *m_owner = nullptr;
    QSet<int> m_frontUpIds;
    QSet<int> m_frontDownIds;
    QSet<int> m_rearUpIds;
    QSet<int> m_rearDownIds;
};

class ScreenshotThread : public QObject
{
    Q_OBJECT
public:
    explicit ScreenshotThread(QObject *parent = nullptr);
    ~ScreenshotThread() override;
    void start();
    void stop();
    /** 线程安全、有界：每路最多保留 3 个 SharedFrame 候选。 */
    void postCandidate(CameraRole role, SharedFrame frame, QVector<Track> tracks,
                       VisionStateSnapshot *visionState);
    bool takeCandidate(CameraRole role, ScreenshotCandidate *candidate);
    void requestReset(CameraRole role);
    void requestResetAll();
    static ScreenshotThread *active();
private:
    void queueDrain(CameraRole role);
    QThread m_thread;
    ScreenshotWorker *m_worker = nullptr;
    QMutex m_frontMutex;
    QMutex m_rearMutex;
    QQueue<ScreenshotCandidate> m_frontQueue;
    QQueue<ScreenshotCandidate> m_rearQueue;
    std::atomic_bool m_frontDrainPosted{false};
    std::atomic_bool m_rearDrainPosted{false};
    static constexpr int kMaxCandidatesPerLane = 3;
};

#endif // SCREENSHOTTHREAD_H
