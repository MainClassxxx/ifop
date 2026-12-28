#include "cameratrackworker.h"
#include "apppaths.h"
#include "bytetracker.h"
#include "personcounter.h"
#include "rknninferservice.h"
#include "screenshotthread.h"
#include "systemhealth.h"
#include "trackoverlay.h"
#include "visionstatesnapshot.h"
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QSet>
#include <QThread>
#include <QWaitCondition>
#include <cstdio>

#ifndef HAVE_OPENCV
#error "CameraTrackWorker requires OpenCV (HAVE_OPENCV)"
#endif

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <vector>

namespace {

class LanePipelineState
{
public:
    struct FrameOutput {
        QImage frame;
        int up = 0;
        int down = 0;
    };

    explicit LanePipelineState(CameraRole role);

    void reset();
    void setInferLoaded(bool loaded);
    void setInferAlways(bool always);

    FrameOutput processFrame(QImage frame, RknnInferenceService *inferService,
                             VisionStateSnapshot *visionState);

private:
    static void mergeTrackHistory(QVector<Track> &tracks, const QVector<Track> &previous);
    static float inferConfThres();
    void initByteTracker();
    void applyTrackingResult(const QImage &frame, const QVector<Detection> &detections,
                             VisionStateSnapshot *visionState);
    bool shouldRunInference(VisionStateSnapshot *visionState) const;

    CameraRole m_role;
    ByteTracker m_byteTracker;
    PersonCounter m_counter;
    QVector<Track> m_lastTracks;
    QVector<Track> m_lastCountingTracks;
    bool m_inferLoaded = false;
    bool m_inferAlways = true;
    QElapsedTimer m_inferWarmupTimer;
    bool m_inferWarmupStarted = false;
    int m_displayFrameIdx = 0;
};

int inferFrameSkipValue()
{
    return AppPaths::inferFrameSkip();
}

float inferConfThresValue()
{
    return AppPaths::inferConfThreshold();
}

int inferWarmupMsValue()
{
    return AppPaths::inferWarmupMs();
}

float LanePipelineState::inferConfThres()
{
    return inferConfThresValue();
}

LanePipelineState::LanePipelineState(CameraRole role)
    : m_role(role)
{
    initByteTracker();
    m_counter.setCameraRole(role);
}

void LanePipelineState::reset()
{
    m_counter.reset();
    m_byteTracker.reset();
    m_lastTracks.clear();
    m_lastCountingTracks.clear();
    m_displayFrameIdx = 0;
}

void LanePipelineState::setInferLoaded(bool loaded)
{
    m_inferLoaded = loaded;
    if (loaded && !m_inferWarmupStarted) {
        m_inferWarmupStarted = true;
        m_inferWarmupTimer.start();
    }
}

void LanePipelineState::setInferAlways(bool always)
{
    m_inferAlways = always;
}

void LanePipelineState::initByteTracker()
{
    const ByteTrackerConfig cfg = ByteTracker::configFromEnvironment(inferConfThres());
    m_byteTracker.setConfig(cfg);
    m_byteTracker.setFrameRate(static_cast<float>(AppPaths::captureFps()));
}

void LanePipelineState::mergeTrackHistory(QVector<Track> &tracks, const QVector<Track> &previous)
{
    QHash<int, Track> prevById;
    prevById.reserve(previous.size());
    for (const Track &p : previous) {
        if (p.id > 0) {
            prevById.insert(p.id, p);
        }
    }
    for (Track &t : tracks) {
        const auto it = prevById.constFind(t.id);
        if (it != prevById.constEnd()) {
            t.trajectory = it->trajectory;
            t.countedUp = it->countedUp;
            t.countedDown = it->countedDown;
            t.signPoint = it->signPoint;
        }
        // 每帧追加中心点；缺失时轨迹永远 <2，PersonCounter 不会过线计数
        t.trajectory.append(t.box.center());
        constexpr int kMaxTraj = 48;
        if (t.trajectory.size() > kMaxTraj) {
            t.trajectory.remove(0, t.trajectory.size() - kMaxTraj);
        }
        if (t.signPoint.isNull()) {
            t.signPoint = t.box.center();
        }
    }
}

void LanePipelineState::applyTrackingResult(const QImage &frame,
                                            const QVector<Detection> &detections,
                                            VisionStateSnapshot *visionState)
{
    m_counter.setFrameSize(frame.width(), frame.height());

    QVector<Track> activeTracks = m_byteTracker.update(detections);
    QVector<Track> countingTracks = activeTracks;
    mergeTrackHistory(countingTracks, m_lastCountingTracks);
    const bool countingActive =
        visionState ? visionState->inferSessionActive(m_role) : false;
    if (countingActive) {
        m_counter.updateTracks(countingTracks);
    }
    m_lastCountingTracks = countingTracks;
    m_lastTracks = ByteTracker::attachTrackIds(detections, activeTracks);
}

bool LanePipelineState::shouldRunInference(VisionStateSnapshot *visionState) const
{
    if (!m_inferLoaded) {
        return false;
    }
    if (m_inferWarmupStarted) {
        if (m_inferWarmupTimer.isValid()
            && m_inferWarmupTimer.elapsed() < inferWarmupMsValue()) {
            return false;
        }
    }
    if (m_inferAlways) {
        return true;
    }
    if (visionState) {
        return visionState->inferSessionActive(m_role);
    }
    return false;
}

LanePipelineState::FrameOutput LanePipelineState::processFrame(
    QImage frame, RknnInferenceService *inferService,
    VisionStateSnapshot *visionState)
{
    FrameOutput out;
    if (frame.isNull()) {
        return out;
    }

    const bool doInfer =
        (m_displayFrameIdx % inferFrameSkipValue() == 0) && shouldRunInference(visionState);

    if (doInfer && inferService) {
        const QVector<Detection> detections =
            inferService->detect(frame, inferConfThres(), 0.45f);
        applyTrackingResult(frame, detections, visionState);
        if (ScreenshotThread *screenshots = ScreenshotThread::active()) {
            // QImage 隐式共享，仅把 const SharedFrame 与轨迹候选投入每路有界 mailbox。
            const SharedFrame candidateFrame = std::make_shared<const QImage>(frame);
            screenshots->postCandidate(m_role, candidateFrame, m_lastCountingTracks, visionState);
        }
    }

    out.up = m_counter.totalUp();
    out.down = m_counter.totalDown();
    ++m_displayFrameIdx;

    frame.detach();
    TrackOverlay::draw(frame, m_role, m_lastTracks, out.up, out.down);
    out.frame = std::move(frame);
    return out;
}

/**
 * 采集：捕获线程直接 GStreamer open。
 * 分辨率/格式与原来一致：NV12 1080p30 → BGR appsink（drop 最新帧）。
 */
QString gstCapturePipeline(const QString &device)
{
    return QStringLiteral(
               "v4l2src device=%1 ! "
               "video/x-raw,format=NV12,width=1920,height=1080,framerate=30/1 ! "
               "videoconvert ! video/x-raw,format=BGR ! "
               "appsink drop=true max-buffers=1 sync=false")
        .arg(device);
}

cv::Mat frameToBgr(const cv::Mat &frame);

/** OpenCV BGR → Qt RGB888，直接写入 QImage 缓冲，避免 Mat→QImage 二次 copy */
QImage bgrMatToQImageRgb(const cv::Mat &bgr)
{
    if (bgr.empty() || bgr.type() != CV_8UC3) {
        return QImage();
    }
    QImage img(bgr.cols, bgr.rows, QImage::Format_RGB888);
    cv::Mat rgb(bgr.rows, bgr.cols, CV_8UC3, img.bits(), static_cast<size_t>(img.bytesPerLine()));
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return img;
}

cv::Mat frameToBgr(const cv::Mat &frame)
{
    if (frame.empty()) {
        return cv::Mat();
    }
    if (frame.type() == CV_8UC3) {
        return frame;
    }
    cv::Mat out;
    if (frame.channels() == 1) {
        cv::cvtColor(frame, out, cv::COLOR_GRAY2BGR);
    } else if (frame.channels() == 4) {
        cv::cvtColor(frame, out, cv::COLOR_BGRA2BGR);
    } else if (frame.channels() == 2) {
        cv::Mat u8;
        if (frame.depth() != CV_8U) {
            frame.convertTo(u8, CV_8UC2);
        } else {
            u8 = frame;
        }
        cv::cvtColor(u8, out, cv::COLOR_YUV2BGR_YUY2);
    } else {
        return cv::Mat();
    }
    return out;
}

} // namespace

class CameraTrackWorker::InferThread : public QThread
{
public:
    explicit InferThread(CameraTrackWorker *owner)
        : QThread(nullptr)
        , m_owner(owner)
    {
    }

protected:
    void run() override
    {
        if (m_owner) {
            m_owner->inferenceLoop();
        }
    }

private:
    CameraTrackWorker *m_owner = nullptr;
};

CameraTrackWorker::CameraTrackWorker(const QString &device, CameraRole role, QObject *parent)
    : QThread(parent)
    , m_device(device)
    , m_role(role)
{
    const char *roleTag = role == CameraRole::Front ? "Front" : "Rear";
    setObjectName(QStringLiteral("CaptureThread-%1").arg(QLatin1String(roleTag)));
}

void CameraTrackWorker::setModelPath(const QString &path)
{
    m_modelPath = path;
}

void CameraTrackWorker::setVisionSnapshot(VisionStateSnapshot *snapshot)
{
    m_visionSnapshot = snapshot;
}

void CameraTrackWorker::resetLaneState()
{
    m_resetLaneRequested.store(true);
}

void CameraTrackWorker::resetSavedCropIds()
{
    m_resetCropIdsRequested.store(true);
}

void CameraTrackWorker::setInferLoaded(bool loaded)
{
    m_inferLoaded.store(loaded);
}

void CameraTrackWorker::setInferAlways(bool always)
{
    m_inferAlways.store(always);
}

CameraTrackWorker::~CameraTrackWorker()
{
    requestStopAndWait();
}

void CameraTrackWorker::requestStop()
{
    m_running = false;
    wakeFrameWaiters();
}

void CameraTrackWorker::requestStopAndWait(int timeoutMs)
{
    m_running = false;
    wakeFrameWaiters();
    if (isRunning()) {
        wait(timeoutMs);
    }
}

void CameraTrackWorker::publishLatestFrame(QImage frame)
{
    {
        QMutexLocker locker(&m_frameMutex);
        m_pendingFrame = std::move(frame);
        m_pendingFrameReady = true;
    }
    m_frameCond.wakeOne();
}

bool CameraTrackWorker::takeLatestFrame(QImage *out)
{
    if (!out) {
        return false;
    }
    QMutexLocker locker(&m_frameMutex);
    while (!m_pendingFrameReady && m_running.load()) {
        m_frameCond.wait(&m_frameMutex, 50);
    }
    if (!m_pendingFrameReady) {
        return false;
    }
    *out = std::move(m_pendingFrame);
    m_pendingFrameReady = false;
    return true;
}

void CameraTrackWorker::wakeFrameWaiters()
{
    QMutexLocker locker(&m_frameMutex);
    m_frameCond.wakeAll();
}

void CameraTrackWorker::run()
{
    m_running = true;
    {
        QMutexLocker locker(&m_frameMutex);
        m_pendingFrame = QImage();
        m_pendingFrameReady = false;
    }

    const char *roleTag = m_role == CameraRole::Front ? "前" : "后";
    InferThread inferThread(this);
    inferThread.setObjectName(
        QStringLiteral("InferenceThread-%1")
            .arg(QLatin1String(m_role == CameraRole::Front ? "Front" : "Rear")));

    fprintf(stderr, "[CameraPipeline] %s %s 捕获/推理线程隔离启动（不绑定 NPU 核心）\n",
            roleTag, m_device.toUtf8().constData());
    fflush(stderr);

    inferThread.start();
    captureLoop();
    m_running = false;
    wakeFrameWaiters();
    inferThread.wait();
}

void CameraTrackWorker::captureLoop()
{
    const char *roleTag = m_role == CameraRole::Front ? "前" : "后";
    const QString pipe = gstCapturePipeline(m_device);
    qputenv("GST_REGISTRY_FORK", "no");

    fprintf(stderr, "[CameraPipeline] %s %s 保持 STREAMON，空帧等待、不关流\n",
            roleTag, m_device.toUtf8().constData());
    fflush(stderr);

    cv::VideoCapture cap;
    bool opened = false;
    int openFailCount = 0;
    int frameCount = 0;

    while (m_running.load()) {
        if (!opened) {
            if (!cap.open(pipe.toStdString(), cv::CAP_GSTREAMER) || !cap.isOpened()) {
                SystemHealth::setCameraOpen(m_role, false);
                if (openFailCount == 0 || (openFailCount % 10) == 0) {
                    fprintf(stderr, "[CameraPipeline] %s GStreamer 打开失败，将重试: %s\n",
                            roleTag, qPrintable(pipe));
                    fflush(stderr);
                    if (openFailCount == 0) {
                        emit errorOccurred(
                            QStringLiteral("Failed to open camera: %1 (retrying)").arg(m_device));
                    }
                }
                ++openFailCount;
                cap.release();
                QThread::msleep(1000);
                continue;
            }
            opened = true;
            openFailCount = 0;
            SystemHealth::setCameraOpen(m_role, true);
            fprintf(stderr, "[CameraPipeline] %s %s 捕获线程已打开\n", roleTag,
                    m_device.toUtf8().constData());
            fflush(stderr);
        }

        cv::Mat frame;
        cap >> frame;
        if (frame.empty()) {
            QThread::msleep(5);
            continue;
        }

        const cv::Mat bgr = frameToBgr(frame);
        if (bgr.empty()) {
            continue;
        }

        QImage img = bgrMatToQImageRgb(bgr);
        if (img.isNull()) {
            continue;
        }

        publishLatestFrame(std::move(img));

        if (frameCount < 3) {
            fprintf(stderr, "[CameraPipeline] %s %s 捕获帧 #%d %dx%d\n", roleTag,
                    m_device.toUtf8().constData(), frameCount, bgr.cols, bgr.rows);
            fflush(stderr);
        }
        ++frameCount;
    }

    cap.release();
    SystemHealth::setCameraOpen(m_role, false);
    fprintf(stderr, "[CameraPipeline] %s %s 捕获线程退出\n", roleTag,
            m_device.toUtf8().constData());
    fflush(stderr);
}

void CameraTrackWorker::inferenceLoop()
{
    const char *roleTag = m_role == CameraRole::Front ? "前" : "后";
    auto inferService = new RknnInferenceService();
    bool modelOk = false;
    QString modelError;
    if (!m_modelPath.isEmpty()) {
        modelOk = inferService->loadModel(m_modelPath);
        if (!modelOk) {
            modelError = QStringLiteral("模型加载失败: %1").arg(m_modelPath);
        }
    }
    emit modelLoadFinished(modelOk, modelError);
    m_inferLoaded.store(modelOk);
    if (modelOk) {
        m_inferAlways.store(true);
    }

    RknnInferenceService *activeInfer = modelOk ? inferService : nullptr;
    LanePipelineState lane(m_role);
    lane.setInferLoaded(modelOk);
    lane.setInferAlways(m_inferAlways.load());

    fprintf(stderr, "[CameraPipeline] %s %s 推理线程就绪 RKNN=%s\n", roleTag,
            m_device.toUtf8().constData(), modelOk ? "OK" : "未加载");
    fflush(stderr);

    int frameCount = 0;
    while (m_running.load()) {
        if (m_resetLaneRequested.exchange(false)) {
            lane.reset();
        }
        if (m_resetCropIdsRequested.exchange(false)) {
            if (ScreenshotThread *screenshots = ScreenshotThread::active()) {
                screenshots->requestReset(m_role);
            }
        }
        lane.setInferLoaded(m_inferLoaded.load());
        lane.setInferAlways(m_inferAlways.load());

        QImage img;
        if (!takeLatestFrame(&img) || img.isNull()) {
            continue;
        }

        const LanePipelineState::FrameOutput out =
            lane.processFrame(std::move(img), activeInfer, m_visionSnapshot);
        if (!out.frame.isNull()) {
            emit laneCountsReady(out.up, out.down);
            const SharedFrame sharedFrame = std::make_shared<QImage>(std::move(out.frame));
            emit laneFrameReady(sharedFrame, out.up, out.down);
        }

        if (frameCount < 3) {
            fprintf(stderr, "[CameraPipeline] %s %s 推理帧 #%d\n", roleTag,
                    m_device.toUtf8().constData(), frameCount);
            fflush(stderr);
        }
        ++frameCount;
    }

    delete inferService;
    fprintf(stderr, "[CameraPipeline] %s %s 推理线程退出\n", roleTag,
            m_device.toUtf8().constData());
    fflush(stderr);
}
