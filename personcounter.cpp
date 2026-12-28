#include "personcounter.h"
#include "countgeometry.h"
#include <QtMath>

void PersonCounter::setCameraRole(CameraRole role)
{
    m_role = role;
}

void PersonCounter::setFrameSize(int width, int height)
{
    if (width > 0) {
        m_frameW = width;
    }
    if (height > 0) {
        m_frameH = height;
    }
}

void PersonCounter::reset()
{
    m_totalUp = 0;
    m_totalDown = 0;
    m_upIds.clear();
    m_downIds.clear();
}

bool PersonCounter::crossedCountLine(const QVector<QPointF> &traj, const QPointF &current) const
{
    if (traj.isEmpty()) {
        return false;
    }
    const CountGeometry::ViewTransform vt =
        CountGeometry::viewTransform(m_frameW, m_frameH);
    const QPointF start = traj.first();
    const qreal scaledLy = CountGeometry::mappedCenterCountLineY(m_role, vt);
    return (start.y() < scaledLy && scaledLy <= current.y())
        || (start.y() > scaledLy && scaledLy >= current.y());
}

void PersonCounter::updateTracks(QVector<Track> &tracks)
{
    for (Track &tr : tracks) {
        if (tr.trajectory.size() < 2) {
            continue;
        }
        const QPointF current = tr.box.center();
        if (!crossedCountLine(tr.trajectory, current)) {
            continue;
        }
        const QPointF start = tr.trajectory.first();
        const bool movingDown = current.y() > start.y();
        const bool movingUp = current.y() < start.y();
        if (!movingDown && !movingUp) {
            continue;
        }
        const bool boarding = CountGeometry::isBoardingMove(m_role, movingDown);
        if (boarding && !m_upIds.contains(tr.id)) {
            ++m_totalUp;
            m_upIds.insert(tr.id);
            tr.countedUp = true;
            tr.signPoint = current;
        } else if (!boarding && !m_downIds.contains(tr.id)) {
            ++m_totalDown;
            m_downIds.insert(tr.id);
            tr.countedDown = true;
            tr.signPoint = current;
        }
    }
}
