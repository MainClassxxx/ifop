#include "webremoteserver.h"
#include "appconfig.h"
#include "apppaths.h"
#include "countgeometry.h"
#include "passengerflowcontroller.h"
#include "videooutputthread.h"
#include "vehiclegobals.h"
#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutexLocker>
#include <QThread>
#include <QTimer>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtConcurrent>
#include <QtGlobal>
#include <QMetaObject>
#include <QPointer>
#include <QVector>
#include <QAbstractSocket>
#include <cstdio>
#include <utility>

namespace {

QString directionText(const VehicleUiStatus &status)
{
    if (!status.stationKnown) {
        return QStringLiteral("等待");
    }
    return (status.sxx & 1) ? QStringLiteral("下行") : QStringLiteral("上行");
}

QString doorText(bool open)
{
    return open ? QStringLiteral("开启") : QStringLiteral("关闭");
}

} // namespace

WebRemoteServer::WebRemoteServer(QObject *parent)
    : QObject(parent)
{
}

WebRemoteServer::~WebRemoteServer()
{
    m_alive = false;
    if (m_wsServer) {
        m_wsServer->close();
    }
}

bool WebRemoteServer::videoEnabled() const
{
    return true;
}

void WebRemoteServer::setFlowController(PassengerFlowController *flow)
{
    if (m_flow == flow) {
        return;
    }
    if (m_flow) {
        disconnect(m_flow, nullptr, this, nullptr);
    }
    m_flow = flow;
    if (m_flow) {
        // 状态由 m_main 直连 VehicleLogic→Web，避免经主线程排队导致网页卡顿
        QMetaObject::invokeMethod(m_flow, "refreshVehicleStatusUi", Qt::QueuedConnection);
        ensureStatusPulseTimer();
    }
}

void WebRemoteServer::setVideoOutput(VideoOutputThread *videoOutput)
{
    m_videoOutput = videoOutput;
    syncVideoSubscriptionsToWorker();
}

bool WebRemoteServer::start(quint16 port)
{
    if (m_wsServer && m_wsServer->isListening()) {
        return true;
    }

    if (!m_wsServer) {
        m_wsServer = new QWebSocketServer(QStringLiteral("PassengerWebSocket"),
                                          QWebSocketServer::NonSecureMode, this);
        connect(m_wsServer, &QWebSocketServer::newConnection,
                this, &WebRemoteServer::onWebSocketConnected);
    }
    if (!m_wsServer->listen(QHostAddress::Any, port)) {
        const QString err = m_wsServer->errorString();
        fprintf(stderr, "[Web] WebSocket 端口 %u 启动失败: %s\n",
                static_cast<unsigned>(port), qPrintable(err));
        fflush(stderr);
        emit logMessage(QStringLiteral("[Web] WebSocket 端口 %1 启动失败: %2")
                            .arg(port)
                            .arg(err));
        return false;
    }
    m_port = m_wsServer->serverPort();

    fprintf(stderr, "[Web] WebSocket 服务已启动: ws://0.0.0.0:%u/\n",
            static_cast<unsigned>(m_port));
    fflush(stderr);
    emit logMessage(QStringLiteral(
                        "[Web] WebSocket 服务: ws://<开发板IP>:%1/\n"
                        "[Web] 浏览器请打开 web/console.html，例如:\n"
                        "      file:///path/to/web/console.html?host=<开发板IP>&port=%1")
                        .arg(m_port));
    return true;
}

void WebRemoteServer::setVehicleStatus(const VehicleUiStatus &status)
{
    // 任意线程 DirectConnection 可调用：此处立刻组好一帧 JSON，再交给 Web 线程发出
    QByteArray payload;
    {
        QMutexLocker lock(&m_dataMutex);
        m_status = status;
        m_lastStatusBroadcastMs = QDateTime::currentMSecsSinceEpoch();
        const QJsonObject msg{
            {QStringLiteral("type"), QStringLiteral("status")},
            {QStringLiteral("status"), statusObjectLocked()},
        };
        payload = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    }
    publishTextPayload(payload);
}

void WebRemoteServer::publishTextPayload(const QByteArray &payload)
{
    if (payload.isEmpty() || !m_alive.load()) {
        return;
    }
    if (QThread::currentThread() == thread()) {
        sendTextToAllClients(payload);
        return;
    }
    // 只保留最新一帧待发文本，覆盖写，禁止 FIFO 堆积
    {
        QMutexLocker lock(&m_dataMutex);
        m_pendingWsText = payload;
    }
    scheduleWsTextFlush();
}

void WebRemoteServer::scheduleWsTextFlush()
{
    bool expected = false;
    if (!m_wsTextFlushPosted.compare_exchange_strong(expected, true)) {
        return;
    }
    QMetaObject::invokeMethod(this, "flushPendingWsText", Qt::QueuedConnection);
}

void WebRemoteServer::flushPendingWsText()
{
    m_wsTextFlushPosted.store(false);
    QByteArray payload;
    {
        QMutexLocker lock(&m_dataMutex);
        payload.swap(m_pendingWsText);
    }
    if (!payload.isEmpty()) {
        sendTextToAllClients(payload);
    }
    {
        QMutexLocker lock(&m_dataMutex);
        if (!m_pendingWsText.isEmpty()) {
            scheduleWsTextFlush();
        }
    }
}

void WebRemoteServer::scheduleLogAppendFlush()
{
    bool expected = false;
    if (!m_logFlushPosted.compare_exchange_strong(expected, true)) {
        return;
    }
    QMetaObject::invokeMethod(this, "flushPendingLogAppends", Qt::QueuedConnection);
}

void WebRemoteServer::flushPendingLogAppends()
{
    m_logFlushPosted.store(false);
    QList<QByteArray> pending;
    {
        QMutexLocker lock(&m_dataMutex);
        pending.swap(m_pendingLogAppends);
    }
    for (const QByteArray &payload : pending) {
        if (!payload.isEmpty()) {
            sendTextToAllClients(payload);
        }
    }
    {
        QMutexLocker lock(&m_dataMutex);
        if (!m_pendingLogAppends.isEmpty()) {
            scheduleLogAppendFlush();
        }
    }
}

void WebRemoteServer::sendTextToAllClients(const QByteArray &payload)
{
    if (!m_wsServer || payload.isEmpty()) {
        return;
    }
    const QString text = QString::fromUtf8(payload);
    for (const WsClientInfo &client : qAsConst(m_wsClients)) {
        if (!client.socket || client.socket->state() != QAbstractSocket::ConnectedState) {
            continue;
        }
        client.socket->sendTextMessage(text);
    }
}

void WebRemoteServer::postWebJpeg(CameraRole role, QByteArray jpeg, int up, int down)
{
    if (jpeg.isEmpty() || !m_alive.load()) {
        return;
    }
    {
        QMutexLocker lock(&m_dataMutex);
        if (role == CameraRole::Front) {
            m_pendingFrontJpeg = std::move(jpeg);
            m_pendingFrontUp = up;
            m_pendingFrontDown = down;
            m_pendingFrontJpegDirty = true;
        } else {
            m_pendingRearJpeg = std::move(jpeg);
            m_pendingRearUp = up;
            m_pendingRearDown = down;
            m_pendingRearJpegDirty = true;
        }
    }
    if (QThread::currentThread() == thread()) {
        flushWebJpegMailbox();
        return;
    }
    scheduleWebJpegFlush();
}

void WebRemoteServer::setCameraOnline(CameraRole role, bool online)
{
    QByteArray payload;
    {
        QMutexLocker lock(&m_dataMutex);
        bool &slot = (role == CameraRole::Front) ? m_frontCameraOnline : m_rearCameraOnline;
        if (slot == online) {
            return;
        }
        slot = online;
        if (!online) {
            if (role == CameraRole::Front) {
                m_pendingFrontJpeg.clear();
                m_pendingFrontJpegDirty = false;
                m_frontJpeg.clear();
            } else {
                m_pendingRearJpeg.clear();
                m_pendingRearJpegDirty = false;
                m_rearJpeg.clear();
            }
        }
        payload = QJsonDocument(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("camera_status")},
            {QStringLiteral("role"), role == CameraRole::Front ? 0 : 1},
            {QStringLiteral("online"), online},
        }).toJson(QJsonDocument::Compact);
    }
    if (QThread::currentThread() == thread()) {
        sendTextToAllClients(payload);
        return;
    }
    QMetaObject::invokeMethod(this, "sendTextToAllClients", Qt::QueuedConnection,
                              Q_ARG(QByteArray, payload));
}

void WebRemoteServer::scheduleWebJpegFlush()
{
    bool expected = false;
    if (!m_jpegFlushPosted.compare_exchange_strong(expected, true)) {
        return;
    }
    QMetaObject::invokeMethod(this, "flushWebJpegMailbox", Qt::QueuedConnection);
}

void WebRemoteServer::flushWebJpegMailbox()
{
    m_jpegFlushPosted.store(false);
    QByteArray frontJpeg;
    QByteArray rearJpeg;
    int frontUp = 0;
    int frontDown = 0;
    int rearUp = 0;
    int rearDown = 0;
    bool frontDirty = false;
    bool rearDirty = false;
    {
        QMutexLocker lock(&m_dataMutex);
        frontDirty = m_pendingFrontJpegDirty;
        rearDirty = m_pendingRearJpegDirty;
        if (frontDirty) {
            frontJpeg.swap(m_pendingFrontJpeg);
            frontUp = m_pendingFrontUp;
            frontDown = m_pendingFrontDown;
            m_pendingFrontJpegDirty = false;
        }
        if (rearDirty) {
            rearJpeg.swap(m_pendingRearJpeg);
            rearUp = m_pendingRearUp;
            rearDown = m_pendingRearDown;
            m_pendingRearJpegDirty = false;
        }
    }
    if (frontDirty) {
        deliverWebJpeg(CameraRole::Front, frontJpeg, frontUp, frontDown);
    }
    if (rearDirty) {
        deliverWebJpeg(CameraRole::Rear, rearJpeg, rearUp, rearDown);
    }
    {
        QMutexLocker lock(&m_dataMutex);
        if (m_pendingFrontJpegDirty || m_pendingRearJpegDirty) {
            scheduleWebJpegFlush();
        }
    }
}

void WebRemoteServer::appendBounded(QStringList *lines, const QString &line)
{
    if (!lines) {
        return;
    }
    lines->append(line);
    while (lines->size() > kMaxLines) {
        lines->removeFirst();
    }
}

void WebRemoteServer::appendAppLog(const QString &line)
{
    if (!AppConfig::instance().logAppEnabled()) {
        return;
    }
    {
        QMutexLocker lock(&m_dataMutex);
        appendBounded(&m_appLogs, line);
        m_logsDirty = true;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    constexpr int kLogBroadcastMinIntervalMs = 250;
    if (m_lastAppLogBroadcastMs > 0
        && nowMs - m_lastAppLogBroadcastMs < kLogBroadcastMinIntervalMs) {
        return;
    }
    m_lastAppLogBroadcastMs = nowMs;
    broadcastLogAppend(QStringLiteral("app"), line);
}

void WebRemoteServer::appendCanRxLog(const QString &line)
{
    if (!AppConfig::instance().logCanEnabled()) {
        return;
    }
    {
        QMutexLocker lock(&m_dataMutex);
        appendBounded(&m_canRxLogs, line);
        m_logsDirty = true;
    }
    broadcastLogAppend(QStringLiteral("can_rx"), line);
}

void WebRemoteServer::appendCanTxLog(const QString &line)
{
    if (!AppConfig::instance().logCanEnabled()) {
        return;
    }
    {
        QMutexLocker lock(&m_dataMutex);
        appendBounded(&m_canTxLogs, line);
        m_logsDirty = true;
    }
    broadcastLogAppend(QStringLiteral("can_tx"), line);
}

void WebRemoteServer::appendCanLog(const QString &line)
{
    if (!AppConfig::instance().logCanEnabled()) {
        return;
    }
    if (line.contains(QStringLiteral("TX"), Qt::CaseInsensitive)
        || line.contains(QStringLiteral("发送"))) {
        appendCanTxLog(line);
    } else {
        appendCanRxLog(line);
    }
}

void WebRemoteServer::appendRs485Log(const QString &line)
{
    if (!AppConfig::instance().logRs485Enabled()) {
        return;
    }
    {
        QMutexLocker lock(&m_dataMutex);
        appendBounded(&m_rs485Logs, line);
        m_logsDirty = true;
    }
    broadcastLogAppend(QStringLiteral("rs485_rx"), line);
}

QJsonObject WebRemoteServer::statusObject() const
{
    QMutexLocker lock(&m_dataMutex);
    return statusObjectLocked();
}

QJsonObject WebRemoteServer::statusObjectLocked() const
{
    QJsonObject root;
    root.insert(QStringLiteral("ok"), true);
    const QDateTime canNow = VehicleGlobals::canDateTime();
    root.insert(QStringLiteral("time"),
                canNow.isValid() ? canNow.toString(Qt::ISODate)
                                 : (m_status.canTimeKnown ? m_status.canTimeText : QString()));
    root.insert(QStringLiteral("stationKnown"), m_status.stationKnown);
    root.insert(QStringLiteral("station"), static_cast<int>(m_status.zdxh));
    root.insert(QStringLiteral("stationName"), m_status.stationName);
    root.insert(QStringLiteral("announcement"), m_status.announcement);
    root.insert(QStringLiteral("broadcastKind"), m_status.broadcastKind);
    root.insert(QStringLiteral("rs485Protocol"), m_status.rs485Protocol);
    root.insert(QStringLiteral("direction"), directionText(m_status));
    root.insert(QStringLiteral("arriving"), m_status.arriving);
    root.insert(QStringLiteral("terminal"), m_status.terminalPending);
    root.insert(QStringLiteral("frontDoor"), doorText(m_status.frontDoorOpen));
    root.insert(QStringLiteral("rearDoor"), doorText(m_status.rearDoorOpen));
    root.insert(QStringLiteral("frontDoorOpen"), m_status.frontDoorOpen);
    root.insert(QStringLiteral("rearDoorOpen"), m_status.rearDoorOpen);
    root.insert(QStringLiteral("totalPassengers"), m_status.totalPassengers);
    root.insert(QStringLiteral("frontUp"), m_frontUp);
    root.insert(QStringLiteral("frontDown"), m_frontDown);
    root.insert(QStringLiteral("rearUp"), m_rearUp);
    root.insert(QStringLiteral("rearDown"), m_rearDown);
    root.insert(QStringLiteral("videoEnabled"), videoEnabled());
    root.insert(QStringLiteral("canSpeedKnown"), m_status.canSpeedKnown);
    root.insert(QStringLiteral("vehicleSpeedKmh"), m_status.vehicleSpeedKmh);
    root.insert(QStringLiteral("turnLeft"), m_status.turnLeft);
    root.insert(QStringLiteral("turnRight"), m_status.turnRight);
    root.insert(QStringLiteral("gearKnown"), m_status.gearKnown);
    root.insert(QStringLiteral("gearRaw"), static_cast<int>(m_status.gearRaw));
    root.insert(QStringLiteral("gearText"), m_status.gearText);
    root.insert(QStringLiteral("canTimeKnown"), m_status.canTimeKnown);
    root.insert(QStringLiteral("canTimeText"), m_status.canTimeText);
    root.insert(QStringLiteral("tboxTimeSendReady"), m_status.tboxTimeSendReady);
    root.insert(QStringLiteral("tripPhase"), tripRunPhaseKey(m_status.tripPhase));
    root.insert(QStringLiteral("tripPhaseText"), m_status.tripPhaseText);
    root.insert(QStringLiteral("tripFolder"), m_status.tripFolderName);
    return root;
}

namespace {
QStringList logTail(const QStringList &src, int maxLines)
{
    if (maxLines <= 0 || src.size() <= maxLines) {
        return src;
    }
    return src.mid(src.size() - maxLines);
}
} // namespace

QJsonObject WebRemoteServer::logsObject() const
{
    return logsObjectTail(kMaxLines);
}

QJsonObject WebRemoteServer::logsObjectTailLocked(int maxPerChannel) const
{
    const QStringList app = logTail(m_appLogs, maxPerChannel);
    const QStringList canRx = logTail(m_canRxLogs, maxPerChannel);
    const QStringList canTx = logTail(m_canTxLogs, maxPerChannel);
    const QStringList rs485 = logTail(m_rs485Logs, maxPerChannel);

    QJsonObject root;
    root.insert(QStringLiteral("ok"), true);
    root.insert(QStringLiteral("app"), QJsonArray::fromStringList(app));
    root.insert(QStringLiteral("can_rx"), QJsonArray::fromStringList(canRx));
    root.insert(QStringLiteral("can_tx"), QJsonArray::fromStringList(canTx));
    root.insert(QStringLiteral("rs485_rx"), QJsonArray::fromStringList(rs485));
    QStringList legacyCan = canRx;
    legacyCan.append(canTx);
    root.insert(QStringLiteral("can"), QJsonArray::fromStringList(legacyCan));
    root.insert(QStringLiteral("rs485"), QJsonArray::fromStringList(rs485));
    return root;
}

QJsonObject WebRemoteServer::logsObjectTail(int maxPerChannel) const
{
    QMutexLocker lock(&m_dataMutex);
    return logsObjectTailLocked(maxPerChannel);
}

QJsonObject WebRemoteServer::downloadDatesObject() const
{
    // 握手快照不扫盘：availableDates() 会遍历日志/截图目录，堵死 Web 线程导致“连不上”
    QJsonObject root;
    root.insert(QStringLiteral("ok"), true);
    const QDate canToday = VehicleGlobals::canDate();
    const QString todayText = canToday.isValid() ? canToday.toString(Qt::ISODate) : QString();
    root.insert(QStringLiteral("dates"),
                todayText.isEmpty() ? QJsonArray{} : QJsonArray{todayText});
    root.insert(QStringLiteral("retentionDays"), AppPaths::dataRetentionDays());
    root.insert(QStringLiteral("today"), todayText);
    return root;
}

void WebRemoteServer::broadcastJson(const QJsonObject &obj)
{
    publishTextPayload(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QJsonObject WebRemoteServer::countGeometryObject() const
{
    const CountGeometrySettings &s = CountGeometryConfig::instance().settings();
    return QJsonObject{
        {QStringLiteral("refWidth"), s.refWidth},
        {QStringLiteral("refHeight"), s.refHeight},
        {QStringLiteral("frontRegion"), QJsonObject{
            {QStringLiteral("x"), s.frontRegion.x},
            {QStringLiteral("y"), s.frontRegion.y},
            {QStringLiteral("w"), s.frontRegion.w},
            {QStringLiteral("h"), s.frontRegion.h},
        }},
        {QStringLiteral("rearRegion"), QJsonObject{
            {QStringLiteral("x"), s.rearRegion.x},
            {QStringLiteral("y"), s.rearRegion.y},
            {QStringLiteral("w"), s.rearRegion.w},
            {QStringLiteral("h"), s.rearRegion.h},
        }},
        {QStringLiteral("frontLineSlot"), s.frontLineSlot},
        {QStringLiteral("rearLineSlot"), s.rearLineSlot},
        {QStringLiteral("frontInDir"), s.frontInDown ? QStringLiteral("down") : QStringLiteral("up")},
        {QStringLiteral("rearInDir"), s.rearInDown ? QStringLiteral("down") : QStringLiteral("up")},
        {QStringLiteral("frontInDown"), s.frontInDown},
        {QStringLiteral("rearInDown"), s.rearInDown},
        {QStringLiteral("configPath"), CountGeometryConfig::instance().configFilePath()},
    };
}

void WebRemoteServer::sendCountGeometry(QWebSocket *socket, const QString &action) const
{
    if (!socket) {
        return;
    }
    QJsonObject reply{
        {QStringLiteral("type"), QStringLiteral("count_geometry")},
        {QStringLiteral("action"), action},
        {QStringLiteral("ok"), true},
    };
    const QJsonObject geo = countGeometryObject();
    for (auto it = geo.constBegin(); it != geo.constEnd(); ++it) {
        reply.insert(it.key(), it.value());
    }
    socket->sendTextMessage(
        QString::fromUtf8(QJsonDocument(reply).toJson(QJsonDocument::Compact)));
}

void WebRemoteServer::handleCountGeometryMessage(QWebSocket *socket, const QJsonObject &obj)
{
    const QString action = obj.value(QStringLiteral("action")).toString();
    if (action == QStringLiteral("get")) {
        sendCountGeometry(socket, action);
        return;
    }

    if (action != QStringLiteral("set")) {
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("count_geometry")},
            {QStringLiteral("action"), action},
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), QStringLiteral("unknown action")},
        }).toJson(QJsonDocument::Compact)));
        return;
    }

    const int roleVal = obj.value(QStringLiteral("role")).toInt(-1);
    if (roleVal != static_cast<int>(CameraRole::Front)
        && roleVal != static_cast<int>(CameraRole::Rear)) {
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("count_geometry")},
            {QStringLiteral("action"), action},
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), QStringLiteral("invalid role")},
        }).toJson(QJsonDocument::Compact)));
        return;
    }

    const CameraRole role = static_cast<CameraRole>(roleVal);
    const CountGeometrySettings &cur = CountGeometryConfig::instance().settings();
    const CountRegionRect &curRegion =
        role == CameraRole::Front ? cur.frontRegion : cur.rearRegion;
    int lineSlot = role == CameraRole::Front ? cur.frontLineSlot : cur.rearLineSlot;
    bool inDown = role == CameraRole::Front ? cur.frontInDown : cur.rearInDown;

    CountRegionRect region = curRegion;
    if (obj.contains(QStringLiteral("region")) && obj.value(QStringLiteral("region")).isObject()) {
        const QJsonObject r = obj.value(QStringLiteral("region")).toObject();
        region.x = r.value(QStringLiteral("x")).toInt(region.x);
        region.y = r.value(QStringLiteral("y")).toInt(region.y);
        region.w = r.value(QStringLiteral("w")).toInt(region.w);
        region.h = r.value(QStringLiteral("h")).toInt(region.h);
    }
    if (obj.contains(QStringLiteral("lineSlot"))) {
        lineSlot = obj.value(QStringLiteral("lineSlot")).toInt(lineSlot);
    }
    if (obj.contains(QStringLiteral("inDown"))) {
        inDown = obj.value(QStringLiteral("inDown")).toBool(inDown);
    } else if (obj.contains(QStringLiteral("inDir"))) {
        const QString dir = obj.value(QStringLiteral("inDir")).toString().trimmed().toLower();
        if (dir == QLatin1String("up")) {
            inDown = false;
        } else if (dir == QLatin1String("down")) {
            inDown = true;
        }
    }

    QString saveError;
    const bool saved = CountGeometryConfig::instance().updateRole(role, region, lineSlot, inDown,
                                                                  &saveError);
    QJsonObject reply{
        {QStringLiteral("type"), QStringLiteral("count_geometry")},
        {QStringLiteral("action"), action},
        {QStringLiteral("ok"), saved},
    };
    if (!saved) {
        reply.insert(QStringLiteral("error"), saveError.isEmpty()
                                                      ? QStringLiteral("save failed")
                                                      : saveError);
    }
    const QJsonObject geo = countGeometryObject();
    for (auto it = geo.constBegin(); it != geo.constEnd(); ++it) {
        reply.insert(it.key(), it.value());
    }
    socket->sendTextMessage(
        QString::fromUtf8(QJsonDocument(reply).toJson(QJsonDocument::Compact)));

    if (saved) {
        const QString roleName =
            role == CameraRole::Front ? QStringLiteral("前路") : QStringLiteral("后路");
        appendAppLog(QStringLiteral("[几何] %1检测框已保存 slot=%2 in=%3 → %4")
                         .arg(roleName)
                         .arg(lineSlot)
                         .arg(inDown ? QStringLiteral("down") : QStringLiteral("up"))
                         .arg(CountGeometryConfig::instance().configFilePath()));
    }
}

QJsonObject WebRemoteServer::snapshotObject() const
{
    // 握手只带近期日志，避免大 hex 把首包打到过大导致“连接很慢”
    constexpr int kSnapshotLogLines = 20;
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("snapshot")},
        {QStringLiteral("status"), statusObject()},
        {QStringLiteral("logs"), logsObjectTail(kSnapshotLogLines)},
        {QStringLiteral("downloads"), downloadDatesObject()},
        {QStringLiteral("videoEnabled"), videoEnabled()},
        {QStringLiteral("countGeometryApi"), 1},
        {QStringLiteral("countGeometry"), countGeometryObject()},
    };
}

void WebRemoteServer::broadcastSnapshot()
{
    broadcastJson(snapshotObject());
}

void WebRemoteServer::broadcastStatusForced()
{
    QByteArray payload;
    {
        QMutexLocker lock(&m_dataMutex);
        m_lastStatusBroadcastMs = QDateTime::currentMSecsSinceEpoch();
        const QJsonObject msg{
            {QStringLiteral("type"), QStringLiteral("status")},
            {QStringLiteral("status"), statusObjectLocked()},
        };
        payload = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    }
    publishTextPayload(payload);
}

void WebRemoteServer::broadcastTrafficLogsForced()
{
    // 与 status 分离：CAN/RS485 hex 较大，塞进 status 易导致整包失败；在 Web 线程直接发送
    QByteArray payload;
    {
        QMutexLocker lock(&m_dataMutex);
        m_logsDirty = false;
        const QJsonObject msg{
            {QStringLiteral("type"), QStringLiteral("logs")},
            {QStringLiteral("logs"), logsObjectTailLocked(kStatusLogLines)},
        };
        payload = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    }
    if (QThread::currentThread() == thread()) {
        sendTextToAllClients(payload);
    } else {
        {
            QMutexLocker lock(&m_dataMutex);
            m_pendingLogSync = payload;
        }
        scheduleLogSyncFlush();
    }
}

void WebRemoteServer::scheduleLogSyncFlush()
{
    bool expected = false;
    if (!m_logSyncFlushPosted.compare_exchange_strong(expected, true)) {
        return;
    }
    QMetaObject::invokeMethod(this, "flushPendingLogSync", Qt::QueuedConnection);
}

void WebRemoteServer::flushPendingLogSync()
{
    m_logSyncFlushPosted.store(false);
    QByteArray payload;
    {
        QMutexLocker lock(&m_dataMutex);
        payload.swap(m_pendingLogSync);
    }
    if (!payload.isEmpty()) {
        sendTextToAllClients(payload);
    }
    {
        QMutexLocker lock(&m_dataMutex);
        if (!m_pendingLogSync.isEmpty()) {
            scheduleLogSyncFlush();
        }
    }
}

void WebRemoteServer::broadcastStatus()
{
    qint64 lastMs = 0;
    {
        QMutexLocker lock(&m_dataMutex);
        lastMs = m_lastStatusBroadcastMs;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const int intervalMs = AppPaths::webStatusBroadcastIntervalMs();
    if (lastMs > 0 && nowMs - lastMs < intervalMs) {
        return;
    }
    broadcastStatusForced();
}

void WebRemoteServer::ensureStatusPulseTimer()
{
    if (m_statusPulseTimer) {
        return;
    }
    m_statusPulseTimer = new QTimer(this);
    m_statusPulseTimer->setInterval(500);
    connect(m_statusPulseTimer, &QTimer::timeout, this, &WebRemoteServer::onStatusPulse);
    m_statusPulseTimer->start();
}

void WebRemoteServer::onStatusPulse()
{
    if (m_wsClients.isEmpty()) {
        return;
    }
    // 有客户端时周期性推送状态 + 独立推送 CAN/RS485/app 日志
    broadcastStatusForced();
    broadcastTrafficLogsForced();
}

void WebRemoteServer::broadcastLogAppend(const QString &channel, const QString &line)
{
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    constexpr int kLogBroadcastMinIntervalMs = 250;
    if (channel == QStringLiteral("can_rx")) {
        // 仅对高频原始 CAN RX 帧限流；解析结果立即推送
        const bool rawFrame = line.contains(QStringLiteral("CAN RX id="));
        if (rawFrame) {
            if (m_lastCanRxLogBroadcastMs > 0
                && nowMs - m_lastCanRxLogBroadcastMs < kLogBroadcastMinIntervalMs) {
                return;
            }
            m_lastCanRxLogBroadcastMs = nowMs;
        }
    } else if (channel == QStringLiteral("can_tx")) {
        if (m_lastCanTxLogBroadcastMs > 0
            && nowMs - m_lastCanTxLogBroadcastMs < kLogBroadcastMinIntervalMs) {
            return;
        }
        m_lastCanTxLogBroadcastMs = nowMs;
    }
    // rs485_rx / 解析事件：不限流

    const QByteArray payload = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("log_append")},
        {QStringLiteral("channel"), channel},
        {QStringLiteral("line"), line},
    }).toJson(QJsonDocument::Compact);

    // 日志不能走 status 的 latest-mailbox（会被高频 status 覆盖，表现为要点「手动同步」才更新）
    if (QThread::currentThread() == thread()) {
        sendTextToAllClients(payload);
        return;
    }
    {
        QMutexLocker lock(&m_dataMutex);
        m_pendingLogAppends.append(payload);
        while (m_pendingLogAppends.size() > kMaxPendingLogAppends) {
            m_pendingLogAppends.removeFirst();
        }
    }
    scheduleLogAppendFlush();
}

void WebRemoteServer::sendSnapshot(QWebSocket *socket) const
{
    if (!socket) {
        return;
    }
    socket->sendTextMessage(
        QString::fromUtf8(QJsonDocument(snapshotObject()).toJson(QJsonDocument::Compact)));
}

void WebRemoteServer::deliverDownloadDates(const QStringList &dates)
{
    QJsonObject downloads = downloadDatesObject();
    downloads.insert(QStringLiteral("dates"), QJsonArray::fromStringList(dates));
    broadcastJson(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("downloads")},
        {QStringLiteral("downloads"), downloads},
    });
}

WebRemoteServer::WsClientInfo *WebRemoteServer::findWsClient(QWebSocket *socket)
{
    for (WsClientInfo &client : m_wsClients) {
        if (client.socket == socket) {
            return &client;
        }
    }
    return nullptr;
}

void WebRemoteServer::setVideoSubscription(QWebSocket *socket, bool front, bool rear)
{
    WsClientInfo *client = findWsClient(socket);
    if (!client) {
        return;
    }
    if (!videoEnabled()) {
        front = false;
        rear = false;
    }
    client->subscribeFront = front;
    client->subscribeRear = rear;
    syncVideoSubscriptionsToWorker();

    // 订阅后立刻推缓存帧，避免等下一帧编码才出画
    if (front && !m_frontJpeg.isEmpty()) {
        sendVideoFrame(socket, CameraRole::Front, m_frontJpeg);
    }
    if (rear && !m_rearJpeg.isEmpty()) {
        sendVideoFrame(socket, CameraRole::Rear, m_rearJpeg);
    }
}

void WebRemoteServer::syncVideoSubscriptionsToWorker()
{
    if (!m_videoOutput) {
        return;
    }
    m_videoOutput->setWebFrontSubscribed(hasVideoSubscribers(CameraRole::Front));
    m_videoOutput->setWebRearSubscribed(hasVideoSubscribers(CameraRole::Rear));
}

void WebRemoteServer::deliverWebJpeg(CameraRole role, QByteArray jpeg, int up, int down)
{
    if (jpeg.isEmpty()) {
        return;
    }

    if (role == CameraRole::Front) {
        bool countersChanged = false;
        {
            QMutexLocker lock(&m_dataMutex);
            countersChanged = (m_frontUp != up || m_frontDown != down);
            m_frontUp = up;
            m_frontDown = down;
            m_frontJpeg = jpeg;
        }
        if (countersChanged) {
            broadcastStatus();
        }
        if (hasVideoSubscribers(CameraRole::Front)) {
            broadcastVideoFrame(CameraRole::Front, jpeg);
        }
        return;
    }

    bool countersChanged = false;
    {
        QMutexLocker lock(&m_dataMutex);
        countersChanged = (m_rearUp != up || m_rearDown != down);
        m_rearUp = up;
        m_rearDown = down;
        m_rearJpeg = jpeg;
    }
    if (countersChanged) {
        broadcastStatus();
    }
    if (hasVideoSubscribers(CameraRole::Rear)) {
        broadcastVideoFrame(CameraRole::Rear, jpeg);
    }
}

void WebRemoteServer::onWebSocketConnected()
{
    if (!m_wsServer) {
        return;
    }
    while (m_wsServer->hasPendingConnections()) {
        QWebSocket *socket = m_wsServer->nextPendingConnection();
        if (!socket) {
            continue;
        }

        fprintf(stderr, "[Web] 客户端已连接 %s\n",
                qPrintable(socket->peerAddress().toString()));
        fflush(stderr);
        ensureStatusPulseTimer();

        WsClientInfo info;
        info.socket = socket;
        info.subscribeFront = false;
        info.subscribeRear = false;
        m_wsClients.append(info);

        connect(socket, &QWebSocket::textMessageReceived,
                this, &WebRemoteServer::onWebSocketTextMessageReceived);
        connect(socket, &QWebSocket::disconnected,
                this, &WebRemoteServer::onWebSocketDisconnected);

        // 先完成握手/accept，再异步发 snapshot，避免首包大 JSON 堵在 accept 回调里
        QPointer<WebRemoteServer> self(this);
        QPointer<QWebSocket> sockGuard(socket);
        QTimer::singleShot(0, this, [self, sockGuard]() {
            if (!self || !sockGuard) {
                return;
            }
            self->sendSnapshot(sockGuard.data());
        });

        // 日期列表在后台扫盘，避免堵 Web 线程；回投用 Queued invoke（勿在线程池里 QTimer::singleShot）
        QtConcurrent::run([self]() {
            const QStringList dates = WebDownloadHelper::availableDates();
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(self.data(), "deliverDownloadDates", Qt::QueuedConnection,
                                      Q_ARG(QStringList, dates));
        });
    }
}

void WebRemoteServer::onWebSocketTextMessageReceived(const QString &message)
{
    auto *socket = qobject_cast<QWebSocket *>(sender());
    if (!socket) {
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QString type = obj.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("control")) {
        const QString action = obj.value(QStringLiteral("action")).toString();
        QJsonObject replyObj = QJsonDocument::fromJson(controlAction(action)).object();
        replyObj.insert(QStringLiteral("type"), QStringLiteral("control_result"));
        socket->sendTextMessage(
            QString::fromUtf8(QJsonDocument(replyObj).toJson(QJsonDocument::Compact)));
    } else if (type == QStringLiteral("refresh")) {
        sendSnapshot(socket);
    } else if (type == QStringLiteral("get_logs")) {
        // 与手动同步相同数据源；网页轮询此接口保证 CAN/RS485 自动刷新
        constexpr int kPollLogLines = 80;
        const QJsonObject msg{
            {QStringLiteral("type"), QStringLiteral("logs")},
            {QStringLiteral("logs"), logsObjectTail(kPollLogLines)},
        };
        socket->sendTextMessage(
            QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact)));
    } else if (type == QStringLiteral("download")) {
        handleDownloadRequest(socket, obj);
    } else if (type == QStringLiteral("subscribe_video")) {
        setVideoSubscription(socket,
                             obj.value(QStringLiteral("front")).toBool(true),
                             obj.value(QStringLiteral("rear")).toBool(true));
    } else if (type == QStringLiteral("count_geometry")) {
        handleCountGeometryMessage(socket, obj);
    } else {
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("error")},
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), QStringLiteral("unknown message type: ") + type},
        }).toJson(QJsonDocument::Compact)));
    }
}

void WebRemoteServer::onWebSocketDisconnected()
{
    auto *socket = qobject_cast<QWebSocket *>(sender());
    if (!socket) {
        return;
    }
    for (int i = m_wsClients.size() - 1; i >= 0; --i) {
        if (m_wsClients.at(i).socket == socket) {
            m_wsClients.removeAt(i);
            break;
        }
    }
    syncVideoSubscriptionsToWorker();
    socket->deleteLater();
}

bool WebRemoteServer::downloadKindFromString(const QString &text, WebDownloadHelper::Kind *kindOut)
{
    if (!kindOut) {
        return false;
    }
    const QString kind = text.trimmed().toLower();
    if (kind == QStringLiteral("app")) {
        *kindOut = WebDownloadHelper::Kind::AppLog;
        return true;
    }
    if (kind == QStringLiteral("rs485")) {
        *kindOut = WebDownloadHelper::Kind::Rs485Log;
        return true;
    }
    if (kind == QStringLiteral("can")) {
        *kindOut = WebDownloadHelper::Kind::CanLog;
        return true;
    }
    if (kind == QStringLiteral("images")) {
        *kindOut = WebDownloadHelper::Kind::TripImages;
        return true;
    }
    return false;
}

void WebRemoteServer::handleDownloadRequest(QWebSocket *socket, const QJsonObject &obj)
{
    if (!socket) {
        return;
    }

    WebDownloadHelper::Kind kind = WebDownloadHelper::Kind::AppLog;
    if (!downloadKindFromString(obj.value(QStringLiteral("kind")).toString(), &kind)) {
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("download_end")},
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), QStringLiteral("unknown download kind")},
        }).toJson(QJsonDocument::Compact)));
        return;
    }

    QDate day;
    WebDownloadHelper::parseDateQuery(obj.value(QStringLiteral("date")).toString(), &day);
    QPointer<QWebSocket> socketGuard(socket);

    socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("download_preparing")},
        {QStringLiteral("ok"), true},
    }).toJson(QJsonDocument::Compact)));

    QPointer<WebRemoteServer> self(this);
    QtConcurrent::run([self, socketGuard, kind, day]() {
        const WebDownloadHelper::FileResult file = WebDownloadHelper::resolve(kind, day);
        if (!self) {
            if (file.temporary && !file.path.isEmpty()) QFile::remove(file.path);
            return;
        }
        if (!file.ok) {
            QTimer::singleShot(0, self, [socketGuard, file]() {
                if (!socketGuard) {
                    if (file.temporary && !file.path.isEmpty()) {
                        QFile::remove(file.path);
                    }
                    return;
                }
                socketGuard->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("download_end")},
                    {QStringLiteral("ok"), false},
                    {QStringLiteral("error"), file.error},
                }).toJson(QJsonDocument::Compact)));
            });
            return;
        }

        const QString path = file.path;
        const QString downloadName = file.downloadName;
        const QString contentType = file.contentType;
        const bool temporary = file.temporary;

        QFile fp(path);
        if (!fp.open(QIODevice::ReadOnly)) {
            QTimer::singleShot(0, self, [socketGuard]() {
                if (!socketGuard) {
                    return;
                }
                socketGuard->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("download_end")},
                    {QStringLiteral("ok"), false},
                    {QStringLiteral("error"), QStringLiteral("open file failed")},
                }).toJson(QJsonDocument::Compact)));
            });
            return;
        }

        const qint64 fileSize = fp.size();
        const int totalChunks =
            fileSize <= 0 ? 0
                          : static_cast<int>((fileSize + kDownloadChunkSize - 1) / kDownloadChunkSize);
        QVector<QByteArray> chunks;
        chunks.reserve(qMax(1, totalChunks));
        for (int index = 0; index < totalChunks; ++index) {
            const QByteArray chunk = fp.read(kDownloadChunkSize);
            if (chunk.isEmpty()) {
                break;
            }
            chunks.append(chunk);
        }
        fp.close();

        QTimer::singleShot(0, self, [self, socketGuard, downloadName, contentType, chunks,
                                     temporary, path]() {
            if (!self) {
                if (temporary) QFile::remove(path);
                return;
            }
            if (!socketGuard) {
                if (temporary) {
                    QFile::remove(path);
                }
                return;
            }
            self->deliverDownloadChunks(socketGuard, downloadName, contentType, chunks,
                                        temporary, path);
        });
    });
}

void WebRemoteServer::deliverDownloadChunks(QWebSocket *socket, const QString &filename,
                                            const QString &contentType,
                                            const QVector<QByteArray> &chunks, bool temporary,
                                            const QString &tempPath)
{
    if (!socket) {
        if (temporary) {
            QFile::remove(tempPath);
        }
        return;
    }

    qint64 fileSize = 0;
    for (const QByteArray &chunk : chunks) {
        fileSize += chunk.size();
    }

    socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("download_start")},
        {QStringLiteral("ok"), true},
        {QStringLiteral("filename"), filename},
        {QStringLiteral("contentType"), contentType},
        {QStringLiteral("size"), fileSize},
        {QStringLiteral("totalChunks"), chunks.size()},
    }).toJson(QJsonDocument::Compact)));

    for (int index = 0; index < chunks.size(); ++index) {
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("download_chunk")},
            {QStringLiteral("index"), index},
            {QStringLiteral("data"), QString::fromLatin1(chunks.at(index).toBase64())},
        }).toJson(QJsonDocument::Compact)));
    }

    socket->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("download_end")},
        {QStringLiteral("ok"), true},
        {QStringLiteral("filename"), filename},
    }).toJson(QJsonDocument::Compact)));

    if (temporary) {
        QFile::remove(tempPath);
    }
}

bool WebRemoteServer::dualVideoStreamActive() const
{
    return hasVideoSubscribers(CameraRole::Front) && hasVideoSubscribers(CameraRole::Rear);
}

int WebRemoteServer::webVideoMaxPendingBytes() const
{
    if (dualVideoStreamActive()) {
        return 160 * 1024;
    }
    return 0;
}

bool WebRemoteServer::hasVideoSubscribers(CameraRole role) const
{
    for (const WsClientInfo &client : m_wsClients) {
        if (!client.socket || client.socket->state() != QAbstractSocket::ConnectedState) {
            continue;
        }
        if (role == CameraRole::Front && client.subscribeFront) {
            return true;
        }
        if (role == CameraRole::Rear && client.subscribeRear) {
            return true;
        }
    }
    return false;
}

void WebRemoteServer::sendVideoFrame(QWebSocket *socket, CameraRole role,
                                     const QByteArray &jpeg) const
{
    if (!socket || jpeg.isEmpty()) {
        return;
    }
    QByteArray packet;
    packet.reserve(1 + jpeg.size());
    packet.append(static_cast<char>(role == CameraRole::Front ? 0 : 1));
    packet.append(jpeg);
    socket->sendBinaryMessage(packet);
}

void WebRemoteServer::broadcastVideoFrame(CameraRole role, const QByteArray &jpeg, bool force)
{
    if (jpeg.isEmpty()) {
        return;
    }
    QByteArray packet;
    packet.reserve(1 + jpeg.size());
    packet.append(static_cast<char>(role == CameraRole::Front ? 0 : 1));
    packet.append(jpeg);

    const int maxPending = webVideoMaxPendingBytes();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qint64 &lastSent = role == CameraRole::Front ? m_frontLastSentMs : m_rearLastSentMs;
    const qint64 stallMs = lastSent > 0 ? (now - lastSent) : 0;
    const bool dual = dualVideoStreamActive();
    const bool forceSend = force || (dual && stallMs >= 450);

    for (const WsClientInfo &client : m_wsClients) {
        if (!client.socket || client.socket->state() != QAbstractSocket::ConnectedState) {
            continue;
        }
        if (role == CameraRole::Front && !client.subscribeFront) {
            continue;
        }
        if (role == CameraRole::Rear && !client.subscribeRear) {
            continue;
        }
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        const qint64 pending = client.socket->bytesToWrite();
#else
        const qint64 pending = 0;
#endif
        if (!forceSend) {
            if (maxPending == 0) {
                if (pending > 0) {
                    continue;
                }
            } else if (pending > maxPending) {
                continue;
            }
        } else if (pending > qMax(qint64(maxPending), qint64(256 * 1024))) {
            continue;
        }
        client.socket->sendBinaryMessage(packet);
    }
    lastSent = now;
}

QByteArray WebRemoteServer::controlAction(const QString &action)
{
    if (action == QStringLiteral("refresh")) {
        if (m_flow) {
            m_flow->refreshVehicleStatusUi();
        }
        broadcastSnapshot();
        return QByteArrayLiteral("{\"ok\":true}");
    }
    if (action == QStringLiteral("clear_logs")) {
        {
            QMutexLocker lock(&m_dataMutex);
            m_appLogs.clear();
            m_canRxLogs.clear();
            m_canTxLogs.clear();
            m_rs485Logs.clear();
        }
        broadcastSnapshot();
        return QByteArrayLiteral("{\"ok\":true}");
    }
    return QByteArrayLiteral("{\"ok\":false,\"error\":\"unknown action\"}");
}
