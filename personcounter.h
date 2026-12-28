#ifndef PERSONCOUNTER_H
#define PERSONCOUNTER_H

#include "types.h"
#include <QSet>
#include <QVector>

/** up/down 计数（穿越检测框中心水平线） */
class PersonCounter
{
public:
    void reset();
    void setCameraRole(CameraRole role);
    void setFrameSize(int width, int height);
    void updateTracks(QVector<Track> &tracks);
    int totalUp() const { return m_totalUp; }
    int totalDown() const { return m_totalDown; }

private:
    bool crossedCountLine(const QVector<QPointF> &traj, const QPointF &current) const;

    CameraRole m_role = CameraRole::Front;
    int m_totalUp = 0;
    int m_totalDown = 0;
    QSet<int> m_upIds;
    QSet<int> m_downIds;
    int m_frameW = 1280;
    int m_frameH = 720;
};

#endif // PERSONCOUNTER_H
