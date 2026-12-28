#ifndef DETECTTYPES_H
#define DETECTTYPES_H

#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QVector>

#include <memory>

enum class CameraRole { Front, Rear };

using SharedFrame = std::shared_ptr<const QImage>;

struct Detection {
    QRectF box;
    float confidence = 0.f;
    int classId = 0;
};

struct Track {
    int id = 0;
    QRectF box;
    QVector<QPointF> trajectory;
    bool countedUp = false;
    bool countedDown = false;
    QPointF signPoint;
    float confidence = 0.f;
    int classId = 0;
};

#endif // DETECTTYPES_H
