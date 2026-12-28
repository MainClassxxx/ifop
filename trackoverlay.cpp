#include "trackoverlay.h"
#include <QPainter>
#include <QFont>
#include <QFontMetrics>
#include <QPolygon>
#include <QtMath>

namespace {

struct RegionInnerHoriz {
    qreal left = 0.0;
    qreal right = 0.0;
};

RegionInnerHoriz regionInnerHoriz(const CountRegionRect &region,
                                  const CountGeometry::ViewTransform &vt,
                                  int regionPenW)
{
    const qreal left = CountGeometry::mapX(static_cast<double>(region.x), vt);
    const qreal width = region.w * vt.scaleX;
    const qreal half = static_cast<qreal>(regionPenW) / 2.0;
    return {left + half, left + width - half};
}

} // namespace

void TrackOverlay::drawCountLines(QPainter &p, CameraRole role,
                                   const CountGeometry::ViewTransform &vt)
{
    const CountRegionRect &region = CountGeometry::doorRegion(role);
    const CountGeometrySettings &cfg = CountGeometryConfig::instance().settings();
    const CountLinesConfig &lines = CountGeometry::countLines();
    const double uScale = CountGeometry::uniformScale(vt);
    const int linePenW = qMax(1, qRound(uScale * static_cast<double>(lines.penWidth)));
    const int regionPenW = qMax(1, qRound(uScale * static_cast<double>(cfg.regionPenWidth)));

    const RegionInnerHoriz span = regionInnerHoriz(region, vt, regionPenW);
    const qreal y = CountGeometry::mapY(static_cast<double>(CountGeometry::countLineRefY(role)), vt);

    p.setPen(QPen(QColor(255, 0, 0), linePenW, Qt::SolidLine, Qt::FlatCap));
    p.drawLine(QPointF(span.left, y), QPointF(span.right, y));
}

void TrackOverlay::drawCountRegion(QPainter &p, CameraRole role,
                                   const CountGeometry::ViewTransform &vt)
{
    const CountGeometrySettings &cfg = CountGeometryConfig::instance().settings();
    const CountRegionRect &region = CountGeometry::doorRegion(role);
    const double uScale = CountGeometry::uniformScale(vt);
    const int penW = qMax(1, qRound(uScale * static_cast<double>(cfg.regionPenWidth)));
    QPen pen(QColor(255, 165, 0), penW, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    const qreal left = CountGeometry::mapX(static_cast<double>(region.x), vt);
    const qreal top = CountGeometry::mapY(static_cast<double>(region.y), vt);
    const qreal width = region.w * vt.scaleX;
    const qreal height = region.h * vt.scaleY;

    // 描边向内缩半线宽，避免顶边/左边贴图像边界时被 QPainter 裁掉
    const qreal half = pen.widthF() / 2.0;
    const QRectF rect(left + half, top + half, width - pen.widthF(), height - pen.widthF());
    if (rect.width() > 0.0 && rect.height() > 0.0) {
        p.drawRect(rect);
    }
}

void TrackOverlay::drawInArrow(QPainter &p, CameraRole role,
                               const CountGeometry::ViewTransform &vt)
{
    const CountRegionRect &region = CountGeometry::doorRegion(role);
    const bool inDown = CountGeometry::boardingInDown(role);
    const double uScale = CountGeometry::uniformScale(vt);
    const qreal boxRight = CountGeometry::mapX(static_cast<double>(region.x + region.w), vt);
    const qreal boxMidY = CountGeometry::mapY(region.y + region.h * 0.5, vt);
    const qreal frameW = CountGeometry::mapX(static_cast<double>(CountGeometry::refWidth()), vt);

    const qreal headW = 18.0 * uScale;
    const qreal headH = 16.0 * uScale;
    const qreal shaftW = 7.0 * uScale;
    const qreal shaftH = 18.0 * uScale;
    const qreal bodyH = shaftH + headH;

    QFont labelFont = p.font();
    labelFont.setBold(true);
    labelFont.setPixelSize(qMax(10, qRound(13.0 * uScale)));
    p.setFont(labelFont);
    const QFontMetrics fm = p.fontMetrics();
    const QString label = QStringLiteral("IN");
    const qreal labelH = fm.height();
    const qreal gap = 2.0 * uScale;
    const qreal stackH = labelH + gap + bodyH;
    const qreal stackW = qMax(headW, static_cast<qreal>(fm.boundingRect(label).width()));

    qreal cx = boxRight + 8.0 * uScale + stackW / 2.0;
    if (cx + stackW / 2.0 > frameW - 2.0) {
        cx = boxRight - 8.0 * uScale - stackW / 2.0;
    }
    const qreal topY = boxMidY - stackH / 2.0;

    const QColor fill(34, 197, 94);
    p.setPen(QPen(Qt::white, qMax(1, qRound(1.2 * uScale))));
    p.setBrush(fill);

    const qreal arrowTop = topY + labelH + gap;
    QPolygonF poly;
    if (inDown) {
        const qreal shaftBot = arrowTop + shaftH;
        const qreal tipY = arrowTop + bodyH;
        poly << QPointF(cx - shaftW / 2.0, arrowTop)
             << QPointF(cx + shaftW / 2.0, arrowTop)
             << QPointF(cx + shaftW / 2.0, shaftBot)
             << QPointF(cx + headW / 2.0, shaftBot)
             << QPointF(cx, tipY)
             << QPointF(cx - headW / 2.0, shaftBot)
             << QPointF(cx - shaftW / 2.0, shaftBot);
    } else {
        const qreal tipY = arrowTop;
        const qreal shaftTop = arrowTop + headH;
        const qreal shaftBot = arrowTop + bodyH;
        poly << QPointF(cx, tipY)
             << QPointF(cx + headW / 2.0, shaftTop)
             << QPointF(cx + shaftW / 2.0, shaftTop)
             << QPointF(cx + shaftW / 2.0, shaftBot)
             << QPointF(cx - shaftW / 2.0, shaftBot)
             << QPointF(cx - shaftW / 2.0, shaftTop)
             << QPointF(cx - headW / 2.0, shaftTop);
    }
    p.drawPolygon(poly);

    p.setPen(fill);
    p.drawText(QRectF(cx - 40.0 * uScale, topY, 80.0 * uScale, labelH),
               Qt::AlignHCenter | Qt::AlignVCenter, label);
    p.setBrush(Qt::NoBrush);
}

QColor TrackOverlay::colorForId(int label)
{
    const int palette[] = {2047, 32767, 1048575};
    const int r = static_cast<int>((palette[0] * (label * label - label + 1)) % 255);
    const int g = static_cast<int>((palette[1] * (label * label - label + 1)) % 255);
    const int b = static_cast<int>((palette[2] * (label * label - label + 1)) % 255);
    return QColor(r, g, b);
}

void TrackOverlay::draw(QImage &img, CameraRole role, const QVector<Track> &tracks,
                        int totalUp, int totalDown)
{
    if (img.isNull()) {
        return;
    }
    QPainter p(&img);
#if defined(__aarch64__)
    p.setRenderHint(QPainter::Antialiasing, false);
#else
    p.setRenderHint(QPainter::Antialiasing);
#endif

    const CountGeometry::ViewTransform vt =
        CountGeometry::viewTransform(img.width(), img.height());
    const qreal uiScale = qMax<qreal>(0.1, static_cast<qreal>(CountGeometry::uniformScale(vt)));

    const QFont baseFont = p.font();

    drawCountRegion(p, role, vt);

    const QColor boxColor(0, 255, 0);
    const int boxPenW = qMax(1, qRound(2.0 * uiScale));
    for (const Track &tr : tracks) {
        const int x1 = qRound(tr.box.left());
        const int y1 = qRound(tr.box.top());
        const int x2 = qRound(tr.box.right());
        const int y2 = qRound(tr.box.bottom());

        p.setPen(QPen(boxColor, boxPenW));
        p.setBrush(Qt::NoBrush);
        const qreal half = boxPenW / 2.0;
        const QRectF boxRect(static_cast<qreal>(x1) + half, static_cast<qreal>(y1) + half,
                             static_cast<qreal>(x2 - x1) - boxPenW,
                             static_cast<qreal>(y2 - y1) - boxPenW);
        if (boxRect.width() > 0.0 && boxRect.height() > 0.0) {
            p.drawRect(boxRect);
        }

        const QString className =
            tr.classId == 0 ? QStringLiteral("person") : QString::number(tr.classId);
        QString text;
        if (tr.id > 0) {
            text = QStringLiteral("ID %1 %2 %3")
                       .arg(tr.id)
                       .arg(className)
                       .arg(static_cast<double>(tr.confidence), 0, 'f', 2);
        } else {
            text = QStringLiteral("%1 %2")
                       .arg(className)
                       .arg(static_cast<double>(tr.confidence), 0, 'f', 2);
        }
        const QFont font = p.font();
        p.setFont(QFont(font.family(), qMax(10, qRound(12 * uiScale)), QFont::Bold));
        const int textY = qMax(qRound(20 * uiScale), y1 - 8);
        p.setPen(boxColor);
        p.drawText(x1, textY, text);

        if (tr.id > 0) {
            const QString idText = QStringLiteral("#%1").arg(tr.id);
            p.setFont(QFont(font.family(), qMax(10, qRound(11 * uiScale)), QFont::Bold));
            const QRect idRect = p.boundingRect(QRect(), Qt::AlignLeft, idText);
            const QColor idColor = colorForId(tr.id);
            p.fillRect(x1, y2 + 2, idRect.width() + 6, idRect.height() + 4, idColor);
            p.setPen(Qt::white);
            p.drawText(x1 + 2, y2 + idRect.height() + 2, idText);
        }
    }

    p.setPen(QColor(0, 255, 0));
    const int fontPx = qMax(12, qRound(16 * uiScale));
    p.setFont(QFont(baseFont.family(), fontPx, QFont::Bold));
    p.drawText(qRound(CountGeometry::mapX(50, vt)), qRound(CountGeometry::mapY(50, vt)),
               QStringLiteral("up: %1").arg(totalUp));
    p.drawText(qRound(CountGeometry::mapX(50, vt)), qRound(CountGeometry::mapY(100, vt)),
               QStringLiteral("down: %1").arg(totalDown));

    drawCountLines(p, role, vt);
    drawInArrow(p, role, vt);
}
