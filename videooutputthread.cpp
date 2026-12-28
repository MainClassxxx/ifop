#include "videooutputthread.h"
#include <QBuffer>
#include <QImageWriter>
#include <QDateTime>
#include <QMetaObject>
#include <QMutexLocker>
#include <QTimer>
#include <memory>

QByteArray encodeJpegForWeb(QImage img, int maxW, int quality, bool smoothScale)
{
    if (img.isNull()) {
        return QByteArray();
    }
    if (img.format() != QImage::Format_RGB888 && img.format() != QImage::Format_Grayscale8) {
        img = img.convertToFormat(QImage::Format_RGB888);
    }
    if (maxW <= 0) {
        maxW = 480;
    }
    if (img.width() > maxW) {
        const Qt::TransformationMode mode =
            smoothScale ? Qt::SmoothTransformation : Qt::FastTransformation;
        img = img.scaledToWidth(maxW, mode);
    }
    if (quality <= 0 || quality > 100) {
        quality = 50;
    }

    QByteArray data;
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::WriteOnly)) {
        return QByteArray();
    }
    QImageWriter writer(&buffer, "JPEG");
    writer.setQuality(quality);
    if (!writer.write(img)) {
        return QByteArray();
    }
    return data;
}

namespace {

constexpr int kLaneWatchdogMs = 400;
constexpr int kStallResendMs = 500;
constexpr int kWebEncodeMaxWidth = 640;
constexpr int kWebEncodeQuality = 65;

} // namespace

LaneVideoOutputThread::LaneVideoOutputThread(CameraRole role, QObject *parent)
    : QObject(parent)
    , m_role(role)
{
}

LaneVideoOutputThread::~LaneVideoOutputThread()
{
    stop();
}

void LaneVideoOutputThread::start()
{
    if (m_running) {
        return;
    }

    m_worker = new LaneVideoOutputWorker();
    m_worker->setOwner(this);
    m_worker->moveToThread(&m_thread);

    connect(m_worker, &LaneVideoOutputWorker::webJpegReady, this,
            &LaneVideoOutputThread::webJpegReady, Qt::DirectConnection);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &LaneVideoOutputWorker::ready, this, [this]() {
        m_ready = true;
        emit ready();
    }, Qt::QueuedConnection);

    m_running = true;
    connect(&m_thread, &QThread::started, m_worker, &LaneVideoOutputWorker::setup,
            Qt::DirectConnection);
    m_thread.setObjectName(m_role == CameraRole::Front ? QStringLiteral("VideoFront")
                                                       : QStringLiteral("VideoRear"));
    m_thread.start();
}

void LaneVideoOutputThread::stop()
{
    if (!m_running) {
        return;
    }
    if (m_worker) {
        QMetaObject::invokeMethod(m_worker, "shutdown", Qt::QueuedConnection);
    }
    m_thread.quit();
    m_thread.wait(5000);
    m_worker = nullptr;
    m_running = false;
    m_ready = false;

    {
        QMutexLocker lock(&m_mailMutex);
        m_mail.reset();
    }
    m_drainQueued.store(false);
}

void LaneVideoOutputThread::postFrame(SharedFrame frame, int up, int down)
{
    if (!m_worker || !frame || frame->isNull()) {
        return;
    }
    {
        QMutexLocker lock(&m_mailMutex);
        m_mail = std::move(frame);
        m_mailUp = up;
        m_mailDown = down;
    }
    if (!m_drainQueued.exchange(true)) {
        QMetaObject::invokeMethod(m_worker, "drainMailbox", Qt::QueuedConnection);
    }
}

bool LaneVideoOutputThread::takeMailbox(SharedFrame *frame, int *up, int *down)
{
    if (!frame || !up || !down) {
        return false;
    }
    QMutexLocker lock(&m_mailMutex);
    if (!m_mail || m_mail->isNull()) {
        return false;
    }
    *frame = std::move(m_mail);
    *up = m_mailUp;
    *down = m_mailDown;
    m_mail.reset();
    return true;
}

bool LaneVideoOutputThread::mailPending()
{
    QMutexLocker lock(&m_mailMutex);
    return m_mail && !m_mail->isNull();
}

void LaneVideoOutputThread::clearDrainQueued()
{
    m_drainQueued.store(false);
}

bool LaneVideoOutputThread::tryQueueDrain()
{
    return !m_drainQueued.exchange(true);
}

void LaneVideoOutputThread::setWebSubscribed(bool subscribed)
{
    if (!m_worker) {
        return;
    }
    QMetaObject::invokeMethod(m_worker, "setWebSubscribed", Qt::QueuedConnection,
                              Q_ARG(bool, subscribed));
}

void LaneVideoOutputThread::setOnline(bool online)
{
    if (online) {
        return;
    }
    {
        QMutexLocker lock(&m_mailMutex);
        m_mail.reset();
        m_mailUp = 0;
        m_mailDown = 0;
    }
    if (m_worker) {
        QMetaObject::invokeMethod(m_worker, "clearStale", Qt::QueuedConnection);
    }
}

void LaneVideoOutputWorker::setup()
{
    m_alive.store(true);
    m_role = m_owner ? m_owner->role() : CameraRole::Front;

    m_pumpTimer = new QTimer(this);
    m_pumpTimer->setSingleShot(true);
    m_pumpTimer->setTimerType(Qt::CoarseTimer);
    connect(m_pumpTimer, &QTimer::timeout, this, &LaneVideoOutputWorker::schedulePump);

    m_watchdogTimer = new QTimer(this);
    m_watchdogTimer->setInterval(kLaneWatchdogMs);
    connect(m_watchdogTimer, &QTimer::timeout, this, &LaneVideoOutputWorker::onWatchdog);

    emit ready();
}

void LaneVideoOutputWorker::shutdown()
{
    m_alive.store(false);
    if (m_pumpTimer) {
        m_pumpTimer->stop();
    }
    if (m_watchdogTimer) {
        m_watchdogTimer->stop();
    }
    m_pendingFrame = QImage();
    m_latestDisplay.reset();
}

void LaneVideoOutputWorker::drainMailbox()
{
    if (!m_owner) {
        return;
    }
    m_owner->clearDrainQueued();

    SharedFrame frame;
    int up = 0;
    int down = 0;
    if (!m_owner->takeMailbox(&frame, &up, &down)) {
        return;
    }
    applyFrame(std::move(frame), up, down);

    if (m_owner->mailPending() && m_owner->tryQueueDrain()) {
        QMetaObject::invokeMethod(this, "drainMailbox", Qt::QueuedConnection);
    }
}

void LaneVideoOutputWorker::applyFrame(SharedFrame frame, int up, int down)
{
    if (!m_alive.load() || !frame || frame->isNull()) {
        return;
    }

    m_up = up;
    m_down = down;
    m_latestDisplay = frame;

    if (m_webSubscribed.load()) {
        ++m_generation;
        m_pendingFrame = *frame;
        schedulePump();
    }
}

void LaneVideoOutputWorker::setWebSubscribed(bool subscribed)
{
    m_webSubscribed.store(subscribed);
    if (!subscribed) {
        m_pendingFrame = QImage();
        if (m_pumpTimer) {
            m_pumpTimer->stop();
        }
    } else if (m_latestDisplay && !m_latestDisplay->isNull()) {
        ++m_generation;
        m_pendingFrame = *m_latestDisplay;
        schedulePump();
    }
    syncWatchdogTimer();
}

void LaneVideoOutputWorker::clearStale()
{
    ++m_generation;
    m_pendingFrame = QImage();
    m_latestDisplay.reset();
    m_lastJpeg.clear();
    m_lastEmitMs = 0;
    if (m_pumpTimer) {
        m_pumpTimer->stop();
    }
}

void LaneVideoOutputWorker::syncWatchdogTimer()
{
    if (!m_watchdogTimer) {
        return;
    }
    if (m_webSubscribed.load()) {
        if (!m_watchdogTimer->isActive()) {
            m_watchdogTimer->start();
        }
    } else if (m_watchdogTimer->isActive()) {
        m_watchdogTimer->stop();
    }
}

void LaneVideoOutputWorker::schedulePump()
{
    if (!m_alive.load() || !m_webSubscribed.load()) {
        return;
    }
    if (m_pendingFrame.isNull()) {
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_lastPumpMs <= 0 || (now - m_lastPumpMs) >= 0) {
        pump();
        if (!m_pendingFrame.isNull()) {
            schedulePump();
        }
        return;
    }

    if (m_pumpTimer && !m_pumpTimer->isActive()) {
        const int delay = qMax(1, static_cast<int>(now - m_lastPumpMs));
        m_pumpTimer->start(delay);
    }
}

void LaneVideoOutputWorker::pump()
{
    if (m_pendingFrame.isNull() || !m_webSubscribed.load()) {
        return;
    }
    const quint64 generation = m_generation;
    QImage frame = std::move(m_pendingFrame);
    m_pendingFrame = QImage();

    const QByteArray jpeg =
        encodeJpegForWeb(std::move(frame), kWebEncodeMaxWidth, kWebEncodeQuality, true);
    if (!m_alive.load() || generation != m_generation || jpeg.isEmpty()) {
        schedulePump();
        return;
    }

    m_lastJpeg = jpeg;
    m_lastPumpMs = QDateTime::currentMSecsSinceEpoch();
    m_lastEmitMs = m_lastPumpMs;
    emit webJpegReady(m_role, jpeg, m_up, m_down);
}

void LaneVideoOutputWorker::onWatchdog()
{
    if (!m_webSubscribed.load() || m_lastJpeg.isEmpty() || m_lastEmitMs <= 0) {
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if ((now - m_lastEmitMs) >= kStallResendMs) {
        emit webJpegReady(m_role, m_lastJpeg, m_up, m_down);
        m_lastEmitMs = now;
        if (m_pendingFrame.isNull()) {
            schedulePump();
        }
    }
}

VideoOutputThread::VideoOutputThread(QObject *parent)
    : QObject(parent)
    , m_frontLane(new LaneVideoOutputThread(CameraRole::Front, this))
    , m_rearLane(new LaneVideoOutputThread(CameraRole::Rear, this))
{
    connect(m_frontLane, &LaneVideoOutputThread::webJpegReady, this,
            &VideoOutputThread::webJpegReady, Qt::DirectConnection);
    connect(m_rearLane, &LaneVideoOutputThread::webJpegReady, this,
            &VideoOutputThread::webJpegReady, Qt::DirectConnection);

    auto readyCountPtr = std::make_shared<int>(0);
    auto onLaneReady = [this, readyCountPtr]() {
        if (++(*readyCountPtr) >= 2) {
            emit ready();
        }
    };
    connect(m_frontLane, &LaneVideoOutputThread::ready, this, onLaneReady);
    connect(m_rearLane, &LaneVideoOutputThread::ready, this, onLaneReady);
}

VideoOutputThread::~VideoOutputThread()
{
    stop();
}

bool VideoOutputThread::isReady() const
{
    return m_frontLane && m_rearLane && m_frontLane->isReady() && m_rearLane->isReady();
}

void VideoOutputThread::start()
{
    if (m_frontLane) {
        m_frontLane->start();
    }
    if (m_rearLane) {
        m_rearLane->start();
    }
}

void VideoOutputThread::stop()
{
    if (m_frontLane) {
        m_frontLane->stop();
    }
    if (m_rearLane) {
        m_rearLane->stop();
    }
}

void VideoOutputThread::postFrontFrame(SharedFrame frame, int up, int down)
{
    if (m_frontLane) {
        m_frontLane->postFrame(std::move(frame), up, down);
    }
}

void VideoOutputThread::postRearFrame(SharedFrame frame, int up, int down)
{
    if (m_rearLane) {
        m_rearLane->postFrame(std::move(frame), up, down);
    }
}

void VideoOutputThread::submitFrontFrame(SharedFrame frame, int up, int down)
{
    postFrontFrame(std::move(frame), up, down);
}

void VideoOutputThread::submitRearFrame(SharedFrame frame, int up, int down)
{
    postRearFrame(std::move(frame), up, down);
}

void VideoOutputThread::setWebFrontSubscribed(bool subscribed)
{
    if (m_frontLane) {
        m_frontLane->setWebSubscribed(subscribed);
    }
}

void VideoOutputThread::setWebRearSubscribed(bool subscribed)
{
    if (m_rearLane) {
        m_rearLane->setWebSubscribed(subscribed);
    }
}

void VideoOutputThread::setLaneOnline(CameraRole role, bool online)
{
    LaneVideoOutputThread *lane =
        role == CameraRole::Front ? m_frontLane : m_rearLane;
    if (lane) {
        lane->setOnline(online);
    }
}

