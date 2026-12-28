#ifndef BYTETRACKER_H
#define BYTETRACKER_H

#include "types.h"
#include <QVector>

/** ByteTrack 配置（与 rv1126b_rknn_track 默认一致） */
struct ByteTrackerConfig {
    float trackHighThres = 0.25f;
    float trackLowThres = 0.10f;
    float newTrackThres = 0.25f;
    int trackBuffer = 20;
    float matchThres = 0.90f;
    bool fuseScore = true;
};

/**
 * BYTETracker + Kalman（与参考实现 rv1126b_rknn_track 对齐）。
 * update() 返回当前激活轨迹，用于计数与画框。
 */
class ByteTracker
{
public:
    explicit ByteTracker(float frameRate = 25.f);
    ~ByteTracker();

    void setConfig(const ByteTrackerConfig &config);
    void setFrameRate(float fps);
    void reset();

    QVector<Track> update(const QVector<Detection> &detections);

    /** 将检测框与轨迹 ID 关联，供仅画检测框时使用 */
    static QVector<Track> attachTrackIds(const QVector<Detection> &detections,
                                         const QVector<Track> &activeTracks);

    static ByteTrackerConfig configFromEnvironment(float detectConfThres);

private:
    ByteTrackerConfig m_config;
    float m_frameRate = 25.f;
    class Impl;
    Impl *m_impl = nullptr;
};

#endif // BYTETRACKER_H
