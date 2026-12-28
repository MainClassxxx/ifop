#ifndef WEBREMOTESERVER_H
#define WEBREMOTESERVER_H

#include "types.h"
#include "webdownloadhelper.h"
#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <atomic>

class VideoOutputThread;
class PassengerFlowController;
class QWebSocket;
class QWebSocketServer;

/** 纯 WebSocket 控制台（无 HTTP）。浏览器请打开 web/console.html。 */
class WebRemoteServer : public QObject
{
    Q_OBJECT
public:
    explicit WebRemoteServer(QObject *parent = nullptr);
    ~WebRemoteServer() override;

    bool start(quint16 port);

public slots:
    void setFlowController(PassengerFlowController *flow);
    void setVideoOutput(VideoOutputThread *videoOutput);
    /** 可从任意线程 DirectConnection：只保留最新状态/JPEG，无 FIFO 队列 */
    void setVehicleStatus(const VehicleUiStatus &status);
    void setCameraOnline(CameraRole role, bool online);
    void postWebJpeg(CameraRole role, QByteArray jpeg, int up, int down);
    void appendAppLog(const QString &line);
    void appendCanRxLog(const QString &line);
    void appendCanTxLog(const QString &line);
    /** 兼容旧调用：按 RX/TX 前缀路由。 */
    void appendCanLog(const QString &line);
    void appendRs485Log(const QString &line);
    void deliverWebJpeg(CameraRole role, QByteArray jpeg, int up, int down);

signals:
    void logMessage(const QString &line);

private slots:
    void onWebSocketConnected();
    void onWebSocketTextMessageReceived(const QString &message);
    void onWebSocketDisconnected();
    void onStatusPulse();
    void deliverDownloadChunks(QWebSocket *socket, const QString &filename, const QString &contentType,
                               const QVector<QByteArray> &chunks, bool temporary,
                               const QString &tempPath);
    void sendTextToAllClients(const QByteArray &payload);
    void flushPendingWsText();
    void flushPendingLogAppends();
    void flushPendingLogSync();
    void flushWebJpegMailbox();
    void deliverDownloadDates(const QStringList &dates);

private:
    struct WsClientInfo {
        QWebSocket *socket = nullptr;
        bool subscribeFront = false;
        bool subscribeRear = false;
    };

    static bool downloadKindFromString(const QString &text, WebDownloadHelper::Kind *kindOut);

    bool hasVideoSubscribers(CameraRole role) const;
    void sendVideoFrame(QWebSocket *socket, CameraRole role, const QByteArray &jpeg) const;
    void broadcastVideoFrame(CameraRole role, const QByteArray &jpeg, bool force = false);
    void syncVideoSubscriptionsToWorker();
    WsClientInfo *findWsClient(QWebSocket *socket);
    void sendSnapshot(QWebSocket *socket) const;
    void broadcastSnapshot();
    void broadcastStatus();
    void broadcastStatusForced();
    /** 独立推送四通道日志（不与 status 混包） */
    void broadcastTrafficLogsForced();
    void broadcastLogAppend(const QString &channel, const QString &line);
    void ensureStatusPulseTimer();
    void broadcastJson(const QJsonObject &obj);
    /** 跨线程只保留最新一帧待发文本（覆盖写）——仅用于 status，勿用于日志 */
    void publishTextPayload(const QByteArray &payload);
    void scheduleWsTextFlush();
    /** 日志独立队列：不被 status mailbox 覆盖 */
    void scheduleLogAppendFlush();
    void scheduleLogSyncFlush();
    void scheduleWebJpegFlush();
    QJsonObject statusObject() const;
    QJsonObject statusObjectLocked() const;
    QJsonObject logsObject() const;
    QJsonObject logsObjectTail(int maxPerChannel) const;
    QJsonObject logsObjectTailLocked(int maxPerChannel) const;
    QJsonObject downloadDatesObject() const;
    QJsonObject snapshotObject() const;
    QByteArray controlAction(const QString &action);
    void handleDownloadRequest(QWebSocket *socket, const QJsonObject &obj);
    bool dualVideoStreamActive() const;
    int webVideoMaxPendingBytes() const;
    void setVideoSubscription(QWebSocket *socket, bool front, bool rear);
    void handleCountGeometryMessage(QWebSocket *socket, const QJsonObject &obj);
    QJsonObject countGeometryObject() const;
    void sendCountGeometry(QWebSocket *socket, const QString &action) const;
    void appendBounded(QStringList *lines, const QString &line);
    bool videoEnabled() const;

    QWebSocketServer *m_wsServer = nullptr;
    QTimer *m_statusPulseTimer = nullptr;
    PassengerFlowController *m_flow = nullptr;
    VideoOutputThread *m_videoOutput = nullptr;
    mutable QMutex m_dataMutex;
    VehicleUiStatus m_status;
    QStringList m_appLogs;
    QStringList m_canRxLogs;
    QStringList m_canTxLogs;
    QStringList m_rs485Logs;
    QList<WsClientInfo> m_wsClients;
    QByteArray m_frontJpeg;
    QByteArray m_rearJpeg;
    int m_frontUp = 0;
    int m_frontDown = 0;
    int m_rearUp = 0;
    int m_rearDown = 0;
    QByteArray m_pendingWsText;
    QList<QByteArray> m_pendingLogAppends;
    QByteArray m_pendingLogSync;
    bool m_logsDirty = false;
    QByteArray m_pendingFrontJpeg;
    QByteArray m_pendingRearJpeg;
    int m_pendingFrontUp = 0;
    int m_pendingFrontDown = 0;
    int m_pendingRearUp = 0;
    int m_pendingRearDown = 0;
    bool m_pendingFrontJpegDirty = false;
    bool m_pendingRearJpegDirty = false;
    std::atomic_bool m_wsTextFlushPosted{false};
    std::atomic_bool m_logFlushPosted{false};
    std::atomic_bool m_logSyncFlushPosted{false};
    std::atomic_bool m_jpegFlushPosted{false};
    qint64 m_lastStatusBroadcastMs = 0;
    qint64 m_lastCanRxLogBroadcastMs = 0;
    qint64 m_lastCanTxLogBroadcastMs = 0;
    qint64 m_lastRs485LogBroadcastMs = 0;
    qint64 m_lastAppLogBroadcastMs = 0;
    qint64 m_frontLastSentMs = 0;
    qint64 m_rearLastSentMs = 0;
    quint16 m_port = 0;
    bool m_frontCameraOnline = false;
    bool m_rearCameraOnline = false;
    std::atomic<bool> m_alive{true};
    static constexpr int kMaxLines = 300;
    static constexpr int kStatusLogLines = 50;
    static constexpr int kMaxPendingLogAppends = 64;
    static constexpr int kDownloadChunkSize = 48000;
};

#endif // WEBREMOTESERVER_H
