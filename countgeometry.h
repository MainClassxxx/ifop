#ifndef COUNTGEOMETRY_H
#define COUNTGEOMETRY_H

#include "types.h"
#include <algorithm>
#include <QRectF>
#include <QString>

/** 1280x720 参考坐标系下的区域矩形（橙色检测框） */
struct CountRegionRect {
    int x = 265;
    int y = 225;
    int w = 750;
    int h = 270;
};

/** 计数线绘制参数（位置由检测框中心推导，仅保留线宽等） */
struct CountLinesConfig {
    int penWidth = 2;
};

struct CountGeometrySettings {
    int refWidth = 1280;
    int refHeight = 720;
    CountRegionRect frontRegion;
    CountRegionRect rearRegion;
    CountLinesConfig lines;
    int regionPenWidth = 3;
    /** 计数线在门区内的档位 0..6（顶边=0，底边=6，共 7 条候选线） */
    int frontLineSlot = 3;
    int rearLineSlot = 3;
    /** true=IN 箭头朝下，沿画面向下过线计上车；false=箭头朝上 */
    bool frontInDown = true;
    bool rearInDown = true;

    void applyDefaults();
    void clamp();
};

/** 计数框/检测线布局，持久化至 param/count_geometry.yaml */
class CountGeometryConfig
{
public:
    static CountGeometryConfig &instance();

    /** 确保 param/count_geometry.yaml 存在并完成加载 */
    void ensureReady();
    const CountGeometrySettings &settings() const { return m_settings; }
    bool load();
    bool save() const;
    bool save(QString *errorOut) const;
    bool update(const CountGeometrySettings &partial);
    bool updateRole(CameraRole role, const CountRegionRect &region, int lineSlot,
                    bool inDown, QString *errorOut = nullptr);
    QString configFilePath() const;

private:
    CountGeometryConfig();

    bool loadFromYaml(const QString &path);
    bool writeDefaultIfMissing() const;

    CountGeometrySettings m_settings;
    bool m_loaded = false;
};

/** 计数线/橙色区域布局（参考分辨率见 CountGeometryConfig，默认 1280x720） */
namespace CountGeometry {

inline int refWidth()
{
    return CountGeometryConfig::instance().settings().refWidth;
}

inline int refHeight()
{
    return CountGeometryConfig::instance().settings().refHeight;
}

inline const CountRegionRect &doorRegion(CameraRole role)
{
    const CountGeometrySettings &s = CountGeometryConfig::instance().settings();
    return role == CameraRole::Front ? s.frontRegion : s.rearRegion;
}

inline const CountLinesConfig &countLines()
{
    return CountGeometryConfig::instance().settings().lines;
}

inline int lineSlot(CameraRole role)
{
    const CountGeometrySettings &s = CountGeometryConfig::instance().settings();
    return role == CameraRole::Front ? s.frontLineSlot : s.rearLineSlot;
}

/** IN 箭头朝下时，沿画面向下运动为上车 */
inline bool boardingInDown(CameraRole role)
{
    const CountGeometrySettings &s = CountGeometryConfig::instance().settings();
    return role == CameraRole::Front ? s.frontInDown : s.rearInDown;
}

inline bool isBoardingMove(CameraRole role, bool movingDown)
{
    return movingDown == boardingInDown(role);
}

/** 7 档计数线之一在参考坐标系下的 Y（slot 0=顶边，6=底边） */
inline int countLineRefY(CameraRole role)
{
    const CountRegionRect &region = doorRegion(role);
    const int slot = lineSlot(role);
    return region.y + (region.h * slot) / 6;
}

/** @deprecated 使用 countLineRefY */
inline int centerCountLineRefY(CameraRole role)
{
    return countLineRefY(role);
}

/** 参考坐标 → 实际帧像素（与检测框同一坐标系） */
struct ViewTransform {
    double scaleX = 1.0;
    double scaleY = 1.0;
    double offsetX = 0.0;
    double offsetY = 0.0;
};

inline double uniformScale(const ViewTransform &vt)
{
    return std::min(vt.scaleX, vt.scaleY);
}

inline ViewTransform viewTransform(int frameW, int frameH)
{
    ViewTransform vt;
    if (frameW <= 0 || frameH <= 0) {
        return vt;
    }
    vt.scaleX = static_cast<double>(frameW) / static_cast<double>(refWidth());
    vt.scaleY = static_cast<double>(frameH) / static_cast<double>(refHeight());
    vt.offsetX = 0.0;
    vt.offsetY = 0.0;
    return vt;
}

inline double mapX(double refX, const ViewTransform &vt)
{
    return vt.offsetX + refX * vt.scaleX;
}

inline double mapY(double refY, const ViewTransform &vt)
{
    return vt.offsetY + refY * vt.scaleY;
}

inline double mappedCountLineY(CameraRole role, const ViewTransform &vt)
{
    return mapY(static_cast<double>(countLineRefY(role)), vt);
}

inline double mappedCenterCountLineY(CameraRole role, const ViewTransform &vt)
{
    return mappedCountLineY(role, vt);
}

/** 检测框是否覆盖计数线（人在检测线上，用于截图） */
inline bool trackOnCountLine(CameraRole role, int frameW, int frameH, const QRectF &box)
{
    if (box.isEmpty() || frameW <= 0 || frameH <= 0) {
        return false;
    }
    const ViewTransform vt = viewTransform(frameW, frameH);
    const double lineY = mappedCountLineY(role, vt);
    return static_cast<double>(box.top()) <= lineY && lineY <= static_cast<double>(box.bottom());
}

/** 轨迹相对 IN 箭头：1=上车，-1=下车，0=未知 */
inline int trackCrossingDirection(CameraRole role, const Track &track)
{
    if (track.trajectory.size() < 2) {
        return 0;
    }
    const QPointF start = track.trajectory.first();
    const QPointF current = track.box.center();
    if (current.y() == start.y()) {
        return 0;
    }
    const bool movingDown = current.y() > start.y();
    return isBoardingMove(role, movingDown) ? 1 : -1;
}

} // namespace CountGeometry

#endif // COUNTGEOMETRY_H
