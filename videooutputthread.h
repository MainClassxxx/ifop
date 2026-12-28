#ifndef VIDEOOUTPUTTHREAD_H
#define VIDEOOUTPUTTHREAD_H

#include "types.h"
#include <QByteArray>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QThread>
#include <QTimer>
#include <atomic>

class LaneVideoOutputThread;

/** 单路视频输出 worker：Web JPEG 编码，与另一路完全隔离。 */
class LaneVideoOutputWorker : public QObject
{
    Q_OBJECT
public:
    void setOwner(LaneVideoOutputThread *owner) { m_owner = owner; }

public slots:
    void setup();
    void shutdown();
    void drainMailbox();
    void setWebSubscribed(bool subscribed);
    void clearStale();

signals:
    void ready();
    void webJpegReady(CameraRole role, QByteArray jpeg, int up, int down);

private slots:
    void schedulePump();
    void onWatchdog();

private:
    void pump();
    void applyFrame(SharedFrame frame, int up, int down);
    void syncWatchdogTimer();

    LaneVideoOutputThread *m_owner = nullptr;
    CameraRole m_role = CameraRole::Front;
    QTimer *m_pumpTimer = nullptr;
    QTimer *m_watchdogTimer = nullptr;

    SharedFrame m_latestDisplay;
    QImage m_pendingFrame;
    QByteArray m_lastJpeg;

    int m_up = 0;
    int m_down = 0;

    qint64 m_lastPumpMs = 0;
    qint64 m_lastEmitMs = 0;

    quint64 m_generation = 0;

    std::atomic<bool> m_webSubscribed{false};
    std::atomic<bool> m_alive{true};
};

/**
 * 单路视频输出线程：独立 QThread + mailbox，前/后各一实例，互不共享状态。
 */
class LaneVideoOutputThread : public QObject
{
    Q_OBJECT
public:
    explicit LaneVideoOutputThread(CameraRole role, QObject *parent = nullptr);
    ~LaneVideoOutputThread() override;

    CameraRole role() const { return m_role; }
    void start();
    void stop();

    bool isReady() const { return m_ready; }
    LaneVideoOutputWorker *worker() const { return m_worker; }

    /** 线程安全：可从对应摄像头线程 DirectConnection 调用，只保留最新一帧。 */
    void postFrame(SharedFrame frame, int up, int down);
    /** 热插拔离线时丢掉 mailbox 与 watchdog 残留 JPEG，避免网页一直显示最后一帧。 */
    void setOnline(bool online);

    bool takeMailbox(SharedFrame *frame, int *up, int *down);
    bool mailPending();
    void clearDrainQueued();
    bool tryQueueDrain();

public slots:
    void setWebSubscribed(bool subscribed);

signals:
    void ready();
    void webJpegReady(CameraRole role, QByteArray jpeg, int up, int down);

private:
    CameraRole m_role;
    QThread m_thread;
    LaneVideoOutputWorker *m_worker = nullptr;
    bool m_running = false;
    bool m_ready = false;

    QMutex m_mailMutex;
    SharedFrame m_mail;
    int m_mailUp = 0;
    int m_mailDown = 0;
    std::atomic_bool m_drainQueued{false};
};

/**
 * 双路视频输出门面：前/后各持独立 LaneVideoOutputThread，仅 Web JPEG 推流。
 */
class VideoOutputThread : public QObject
{
    Q_OBJECT
public:
    explicit VideoOutputThread(QObject *parent = nullptr);
    ~VideoOutputThread() override;

    void start();
    void stop();

    bool isReady() const;
    LaneVideoOutputThread *frontLane() const { return m_frontLane; }
    LaneVideoOutputThread *rearLane() const { return m_rearLane; }

    /** 线程安全：可从对应摄像头线程 DirectConnection 调用，只保留最新一帧。 */
    void postFrontFrame(SharedFrame frame, int up, int down);
    void postRearFrame(SharedFrame frame, int up, int down);

public slots:
    void submitFrontFrame(SharedFrame frame, int up, int down);
    void submitRearFrame(SharedFrame frame, int up, int down);
    void setWebFrontSubscribed(bool subscribed);
    void setWebRearSubscribed(bool subscribed);
    void setLaneOnline(CameraRole role, bool online);

signals:
    void ready();
    void webJpegReady(CameraRole role, QByteArray jpeg, int up, int down);

private:
    LaneVideoOutputThread *m_frontLane = nullptr;
    LaneVideoOutputThread *m_rearLane = nullptr;
};

QByteArray encodeJpegForWeb(QImage img, int maxW, int quality, bool smoothScale);

#endif // VIDEOOUTPUTTHREAD_H
