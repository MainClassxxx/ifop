#ifndef VISIONSTATESNAPSHOT_H
#define VISIONSTATESNAPSHOT_H

#include "types.h"
#include <QDateTime>
#include <QString>
#include <memory>

/** 供视觉线程只读的车辆状态快照（原子发布 shared_ptr，无读写锁）。 */
class VisionStateSnapshot
{
public:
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

    struct Snapshot {
        CaptureContext capture;
        bool frontSession = false;
        bool rearSession = false;
    };

    CaptureContext captureContext() const;
    bool inferSessionActive(CameraRole role) const;

    void publish(const CaptureContext &ctx, bool frontSession, bool rearSession);

private:
    mutable std::shared_ptr<const Snapshot> m_published =
        std::shared_ptr<const Snapshot>(std::make_shared<Snapshot>());
};

#endif // VISIONSTATESNAPSHOT_H
