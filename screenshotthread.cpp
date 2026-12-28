#include "screenshotthread.h"
#include "countgeometry.h"
#include "storage.h"
#include "visionstatesnapshot.h"
#include <QMetaObject>
#include <QMutexLocker>

namespace { ScreenshotThread *g_screenshotOwner = nullptr; }

void ScreenshotWorker::drainFront()
{
    drain(CameraRole::Front);
}

void ScreenshotWorker::drainRear()
{
    drain(CameraRole::Rear);
}

void ScreenshotWorker::drain(CameraRole role)
{
    ScreenshotCandidate candidate;
    while (m_owner && m_owner->takeCandidate(role, &candidate)) {
        process(candidate);
    }
}

void ScreenshotWorker::process(const ScreenshotCandidate &candidate)
{
    if (!candidate.frame || candidate.frame->isNull() || !candidate.visionState
        || !candidate.visionState->inferSessionActive(candidate.role)
        || !TrafficDataStore::instance()->hasActiveSession()) {
        return;
    }

    const VisionStateSnapshot::CaptureContext ctx = candidate.visionState->captureContext();
    const bool isFront = candidate.role == CameraRole::Front;
    QSet<int> &savedUp = isFront ? m_frontUpIds : m_rearUpIds;
    QSet<int> &savedDown = isFront ? m_frontDownIds : m_rearDownIds;
    const QString upRoot =
        ctx.boardTripRoot.isEmpty() ? ctx.currentTripRoot : ctx.boardTripRoot;
    const quint8 upZdxh =
        ctx.boardTripRoot.isEmpty() ? ctx.zdxh : static_cast<quint8>(1);
    const QImage &frame = *candidate.frame;

    for (const Track &track : candidate.tracks) {
        if (!CountGeometry::trackOnCountLine(candidate.role, frame.width(), frame.height(),
                                             track.box)) {
            continue;
        }
        const int direction = CountGeometry::trackCrossingDirection(candidate.role, track);
        if (direction > 0 && !savedUp.contains(track.id)) {
            if (TrafficDataStore::instance()->savePassengerCrop(
                    frame, track.box, true, track.id, upZdxh, ctx.sxx, ctx.captureTime,
                    isFront, ctx.waitingStation, upRoot)) {
                savedUp.insert(track.id);
            }
        } else if (direction < 0 && !savedDown.contains(track.id)) {
            if (TrafficDataStore::instance()->savePassengerCrop(
                    frame, track.box, false, track.id,
                    ctx.alightZdxh > 0 ? ctx.alightZdxh : ctx.zdxh, ctx.sxx,
                    ctx.captureTime, isFront, ctx.waitingStation, ctx.alightTripRoot)) {
                savedDown.insert(track.id);
            }
        }
    }
}

void ScreenshotWorker::resetFrontIds()
{
    m_frontUpIds.clear();
    m_frontDownIds.clear();
}

void ScreenshotWorker::resetRearIds()
{
    m_rearUpIds.clear();
    m_rearDownIds.clear();
}

void ScreenshotWorker::resetAllIds()
{
    resetFrontIds();
    resetRearIds();
}

ScreenshotThread::ScreenshotThread(QObject *parent) : QObject(parent) {}
ScreenshotThread::~ScreenshotThread() { stop(); }
void ScreenshotThread::start()
{
    if (m_worker) return;
    g_screenshotOwner = this;
    m_worker = new ScreenshotWorker;
    m_worker->setOwner(this);
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.setObjectName(QStringLiteral("ScreenshotThread"));
    m_thread.start();
}
void ScreenshotThread::stop()
{
    if (!m_worker) return;
    m_thread.quit();
    m_thread.wait(3000); // process-exit teardown only
    m_worker = nullptr;
    g_screenshotOwner = nullptr;
}

ScreenshotThread *ScreenshotThread::active()
{
    return g_screenshotOwner;
}

void ScreenshotThread::postCandidate(CameraRole role, SharedFrame frame, QVector<Track> tracks,
                                     VisionStateSnapshot *visionState)
{
    if (!m_worker || !frame || frame->isNull() || tracks.isEmpty()) return;
    ScreenshotCandidate candidate{role, std::move(frame), std::move(tracks), visionState};
    QMutex &mutex = role == CameraRole::Front ? m_frontMutex : m_rearMutex;
    QQueue<ScreenshotCandidate> &queue =
        role == CameraRole::Front ? m_frontQueue : m_rearQueue;
    {
        QMutexLocker lock(&mutex);
        while (queue.size() >= kMaxCandidatesPerLane) {
            queue.dequeue();
        }
        queue.enqueue(std::move(candidate));
    }
    queueDrain(role);
}

void ScreenshotThread::queueDrain(CameraRole role)
{
    std::atomic_bool &posted =
        role == CameraRole::Front ? m_frontDrainPosted : m_rearDrainPosted;
    if (!posted.exchange(true)) {
        QMetaObject::invokeMethod(m_worker,
                                  role == CameraRole::Front ? "drainFront" : "drainRear",
                                  Qt::QueuedConnection);
    }
}

bool ScreenshotThread::takeCandidate(CameraRole role, ScreenshotCandidate *candidate)
{
    QMutex &mutex = role == CameraRole::Front ? m_frontMutex : m_rearMutex;
    QQueue<ScreenshotCandidate> &queue =
        role == CameraRole::Front ? m_frontQueue : m_rearQueue;
    std::atomic_bool &posted =
        role == CameraRole::Front ? m_frontDrainPosted : m_rearDrainPosted;
    QMutexLocker lock(&mutex);
    if (queue.isEmpty()) {
        posted.store(false);
        return false;
    }
    *candidate = queue.dequeue();
    return true;
}

void ScreenshotThread::requestReset(CameraRole role)
{
    if (!m_worker) return;
    QMetaObject::invokeMethod(m_worker,
                              role == CameraRole::Front ? "resetFrontIds" : "resetRearIds",
                              Qt::QueuedConnection);
}

void ScreenshotThread::requestResetAll()
{
    if (m_worker) {
        QMetaObject::invokeMethod(m_worker, "resetAllIds", Qt::QueuedConnection);
    }
}
