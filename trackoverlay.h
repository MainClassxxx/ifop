#ifndef TRACKOVERLAY_H
#define TRACKOVERLAY_H

#include "countgeometry.h"
#include "types.h"
#include <QColor>
#include <QImage>
#include <QPainter>
#include <QVector>

/** 绘制检测框、轨迹、计数线、up/down（对齐 demo_save_new） */
class TrackOverlay
{
public:
    static void draw(QImage &img, CameraRole role, const QVector<Track> &tracks,
                     int totalUp, int totalDown);

private:
    static void drawCountRegion(QPainter &p, CameraRole role,
                                const CountGeometry::ViewTransform &vt);
    static void drawCountLines(QPainter &p, CameraRole role, const CountGeometry::ViewTransform &vt);
    static void drawInArrow(QPainter &p, CameraRole role, const CountGeometry::ViewTransform &vt);
    static QColor colorForId(int id);
};

#endif // TRACKOVERLAY_H
