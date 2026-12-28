#include "passengervisioncoordinator.h"
#include "apppaths.h"
#include "videooutputthread.h"
#include <QFileInfo>
#include <QPair>
#include <QTimer>
#include <cstdio>

#if defined(__linux__)
#include <unistd.h>
#endif

namespace {

constexpr int kLaneRknnTimeoutMs = 120000;

QString laneLabel(bool isFront)
{
    return isFront ? QStringLiteral("前") : QStringLiteral("后");
}

} // namespace

PassengerVisionCoordinator::PassengerVisionCoordinator(PassengerVehicleStateMachine *stateMachine,
                                                       QObject *parent)
    : QObject(parent)
    , m_stateMachine(stateMachine)
{
}

PassengerVisionCoordinator::~PassengerVisionCoordinator()
{
    stopCameras();
}

void PassengerVisionCoordinator::setVideoOutput(VideoOutputThread *videoOutput)
{
    m_videoOutput = videoOutput;
}

PassengerVisionCoordinator::CounterSnapshot PassengerVisionCoordinator::counterSnapshot() const
{
    CounterSnapshot snapshot;
    snapshot.frontUp = m_frontUp.load(std::memory_order_relaxed);
    snapshot.frontDown = m_frontDown.load(std::memory_order_relaxed);
    snapshot.rearUp = m_rearUp.load(std::memory_order_relaxed);
    snapshot.rearDown = m_rearDown.load(std::memory_order_relaxed);
    return snapshot;
}

void PassengerVisionCoordinator::resetCountingState()
{
    m_frontUp.store(0, std::memory_order_relaxed);
    m_frontDown.store(0, std::memory_order_relaxed);
    m_rearUp.store(0, std::memory_order_relaxed);
    m_rearDown.store(0, std::memory_order_relaxed);
    // 仅写 atomic，DirectConnection 可在任意线程调用
    if (m_frontWorker) {
        m_frontWorker->resetLaneState();
        m_frontWorker->resetSavedCropIds();
    }
    if (m_rearWorker) {
        m_rearWorker->resetLaneState();
        m_rearWorker->resetSavedCropIds();
    }
}

void PassengerVisionCoordinator::onFrontLaneCounts(int up, int down)
{
    m_frontUp.store(up, std::memory_order_relaxed);
    m_frontDown.store(down, std::memory_order_relaxed);
}

void PassengerVisionCoordinator::onRearLaneCounts(int up, int down)
{
    m_rearUp.store(up, std::memory_order_relaxed);
    m_rearDown.store(down, std::memory_order_relaxed);
}

CameraTrackWorker *PassengerVisionCoordinator::frontWorker() const
{
    return m_frontWorker;
}

CameraTrackWorker *PassengerVisionCoordinator::rearWorker() const
{
    return m_rearWorker;
}

void PassengerVisionCoordinator::applyInferLoaded(CameraTrackWorker *worker, bool loaded)
{
    if (!worker) {
        return;
    }
    worker->setInferLoaded(loaded);
}

void PassengerVisionCoordinator::startAsync()
{
    const QString frontModel = AppPaths::frontRknnModelPath();
    const QString rearModel = AppPaths::rearRknnModelPath();
    emit logMessage(QStringLiteral("[推理] 后端=%1 前=%2 后=%3")
                        .arg(AppPaths::inferenceBackendName(), frontModel, rearModel));

    for (const auto &entry : {qMakePair(QStringLiteral("前"), frontModel),
                              qMakePair(QStringLiteral("后"), rearModel)}) {
        if (!QFileInfo::exists(entry.second)) {
            emit logMessage(QStringLiteral("[ERR] %1路模型不存在: %2")
                                .arg(entry.first, entry.second));
        } else {
            emit logMessage(QStringLiteral("[推理] %1路模型 OK，%2 字节")
                                .arg(entry.first)
                                .arg(QFileInfo(entry.second).size()));
        }
    }

    emit logMessage(QStringLiteral(
        "[RKNN] 前/后各一套捕获+推理线程，两路同时启动"));
    if (getuid() != 0) {
        emit logMessage(QStringLiteral(
            "[RKNN] 提示: 官方 demo 使用 sudo；普通用户 rknn_init 可能一直卡住"));
    }
    emit logMessage(QStringLiteral(
        "[RKNN] 加载前请 pkill -f rknn_yolov5，确保无其他进程占用 NPU"));

    startPipelineWorkers();
}

void PassengerVisionCoordinator::startPipelineWorkers()
{
    if (m_frontWorker || m_rearWorker) {
        return;
    }

    m_frontLoadDone = false;
    m_rearLoadDone = false;
    m_frontLoadOk = false;
    m_rearLoadOk = false;

    const QString cam0 = AppPaths::camera0Device();
    const QString cam3 = AppPaths::camera3Device();
    const QString frontModel = AppPaths::frontRknnModelPath();
    const QString rearModel = AppPaths::rearRknnModelPath();

    auto wireLane = [this](bool isFront, CameraTrackWorker *&workerOut, const QString &device,
                           const QString &modelPath) {
        CameraTrackWorker *worker = new CameraTrackWorker(device,
                                                          isFront ? CameraRole::Front
                                                                  : CameraRole::Rear,
                                                          this);
        worker->setModelPath(modelPath);
        if (m_stateMachine) {
            worker->setVisionSnapshot(m_stateMachine->visionSnapshot());
        }
        connect(worker, &CameraTrackWorker::errorOccurred, this,
                [this, isFront](const QString &err) {
                    const QString msg =
                        QStringLiteral("[%1路] %2").arg(laneLabel(isFront), err);
                    emit errorOccurred(msg);
                    if (isFront) {
                        emit frontLaneError(err);
                    } else {
                        emit rearLaneError(err);
                    }
                });
        connect(worker, &CameraTrackWorker::modelLoadFinished, this,
                [this, isFront](bool ok, const QString &err) {
                    onLaneLoadFinished(isFront, ok, err);
                });
        if (isFront) {
            connect(worker, &CameraTrackWorker::laneCountsReady, this,
                    &PassengerVisionCoordinator::onFrontLaneCounts, Qt::DirectConnection);
            if (m_videoOutput) {
                connect(worker, &CameraTrackWorker::laneFrameReady, m_videoOutput,
                        &VideoOutputThread::postFrontFrame, Qt::DirectConnection);
            }
        } else {
            connect(worker, &CameraTrackWorker::laneCountsReady, this,
                    &PassengerVisionCoordinator::onRearLaneCounts, Qt::DirectConnection);
            if (m_videoOutput) {
                connect(worker, &CameraTrackWorker::laneFrameReady, m_videoOutput,
                        &VideoOutputThread::postRearFrame, Qt::DirectConnection);
            }
        }
        workerOut = worker;
    };

    auto armLoadTimeout = [this](bool isFront) {
        QTimer *&timer = isFront ? m_frontLoadTimeoutTimer : m_rearLoadTimeoutTimer;
        if (timer) {
            timer->stop();
            timer->deleteLater();
        }
        timer = new QTimer(this);
        timer->setSingleShot(true);
        timer->setInterval(kLaneRknnTimeoutMs);
        connect(timer, &QTimer::timeout, this, [this, isFront]() { onLaneLoadTimeout(isFront); });
        timer->start();
    };

    fprintf(stderr, "[RKNN] 前模型 %s exists=%d\n", qPrintable(frontModel),
            QFileInfo::exists(frontModel) ? 1 : 0);
    fprintf(stderr, "[RKNN] 后模型 %s exists=%d\n", qPrintable(rearModel),
            QFileInfo::exists(rearModel) ? 1 : 0);
    fflush(stderr);
    emit logMessage(QStringLiteral("[RKNN] 两路同时打开 前=%1 后=%2")
                        .arg(cam0, cam3));
    startInferLoadProgressTimer(QStringLiteral("[RKNN] 仍在 rknn_init，请稍候…"));

    wireLane(true, m_frontWorker, cam0, frontModel);
    wireLane(false, m_rearWorker, cam3, rearModel);

    m_frontWorker->start();
    m_rearWorker->start();
    armLoadTimeout(true);
    armLoadTimeout(false);

    emit pipelineWorkersStarted();
    emit logMessage(QStringLiteral("[客流] 两路已同时启动 前=%1 后=%2").arg(cam0, cam3));
}

void PassengerVisionCoordinator::onLaneLoadFinished(bool isFront, bool ok, const QString &error)
{
    if (isFront) {
        if (m_frontLoadDone) {
            return;
        }
        m_frontLoadDone = true;
        m_frontLoadOk = ok;
        if (m_frontLoadTimeoutTimer) {
            m_frontLoadTimeoutTimer->stop();
        }
    } else {
        if (m_rearLoadDone) {
            return;
        }
        m_rearLoadDone = true;
        m_rearLoadOk = ok;
        if (m_rearLoadTimeoutTimer) {
            m_rearLoadTimeoutTimer->stop();
        }
    }

    CameraTrackWorker *worker = isFront ? m_frontWorker : m_rearWorker;
    applyInferLoaded(worker, ok);
    if (ok && worker) {
        worker->setInferAlways(true);
    }

    const QString lane = laneLabel(isFront);
    if (ok) {
        emit logMessage(QStringLiteral("[RKNN] %1路模型加载成功，视频就绪后自动推流").arg(lane));
    } else {
        const QString reason =
            error.isEmpty() ? QStringLiteral("模型加载失败") : error;
        emit logMessage(QStringLiteral("[RKNN] %1路模型加载失败: %2（仍尝试打开摄像头并推流）")
                            .arg(lane, reason));
        if (isFront) {
            emit frontLaneError(reason);
        } else {
            emit rearLaneError(reason);
        }
    }

    tryFinishDualLoad();
}

void PassengerVisionCoordinator::onLaneLoadTimeout(bool isFront)
{
    if (isFront ? m_frontLoadDone : m_rearLoadDone) {
        return;
    }

    const QString lane = laneLabel(isFront);
    const QString err =
        QStringLiteral("RKNN 加载超时(%1s)，请检查 NPU 占用或权限")
            .arg(kLaneRknnTimeoutMs / 1000);

    if (isFront) {
        m_frontLoadDone = true;
        m_frontLoadOk = false;
        emit frontLaneError(err);
    } else {
        m_rearLoadDone = true;
        m_rearLoadOk = false;
        emit rearLaneError(err);
    }

    emit logMessage(QStringLiteral("[RKNN] %1路 %2").arg(lane, err));
    emit errorOccurred(QStringLiteral("[%1路] %2").arg(lane, err));
    stopSingleLane(isFront);
    tryFinishDualLoad();
}

void PassengerVisionCoordinator::tryFinishDualLoad()
{
    if (!m_frontLoadDone || !m_rearLoadDone) {
        return;
    }
    stopInferLoadProgressTimer();

    const bool anyLoaded = m_frontLoadOk || m_rearLoadOk;
    if (anyLoaded) {
        emit logMessage(QStringLiteral(
            "[客流] 双路 RKNN 加载阶段结束：前=%1 后=%2；各 lane 独立推流")
                            .arg(m_frontLoadOk ? QStringLiteral("已加载")
                                               : QStringLiteral("未加载"))
                            .arg(m_rearLoadOk ? QStringLiteral("已加载")
                                              : QStringLiteral("未加载")));
    } else {
        const QString err = QStringLiteral("前/后 RKNN 模型均未加载成功");
        emit errorOccurred(err);
        emit logMessage(QStringLiteral("[客流] %1，仍可在摄像头可用时纯视频推流").arg(err));
    }

    emit engineReady(anyLoaded);
}

void PassengerVisionCoordinator::startInferLoadProgressTimer(const QString &message)
{
    if (m_inferLoadProgressTimer) {
        m_inferLoadProgressTimer->stop();
        m_inferLoadProgressTimer->deleteLater();
    }
    m_inferLoadProgressTimer = new QTimer(this);
    m_inferLoadProgressTimer->setInterval(8000);
    connect(m_inferLoadProgressTimer, &QTimer::timeout, this, [this, message]() {
        if (m_frontLoadDone && m_rearLoadDone) {
            return;
        }
        emit logMessage(message);
    });
    m_inferLoadProgressTimer->start();
}

void PassengerVisionCoordinator::stopInferLoadProgressTimer()
{
    if (!m_inferLoadProgressTimer) {
        return;
    }
    m_inferLoadProgressTimer->stop();
    m_inferLoadProgressTimer->deleteLater();
    m_inferLoadProgressTimer = nullptr;
}

void PassengerVisionCoordinator::markLaneSkipped(bool isFront, const QString &reason)
{
    const QString lane = laneLabel(isFront);
    emit logMessage(QStringLiteral("[客流] %1路 %2，禁用本路").arg(lane, reason));
    emit errorOccurred(QStringLiteral("[%1路] %2").arg(lane, reason));
    if (isFront) {
        if (m_frontLoadDone) {
            return;
        }
        m_frontLoadDone = true;
        m_frontLoadOk = false;
        if (m_frontLoadTimeoutTimer) {
            m_frontLoadTimeoutTimer->stop();
        }
        emit frontLaneError(reason);
    } else {
        if (m_rearLoadDone) {
            return;
        }
        m_rearLoadDone = true;
        m_rearLoadOk = false;
        if (m_rearLoadTimeoutTimer) {
            m_rearLoadTimeoutTimer->stop();
        }
        emit rearLaneError(reason);
    }
    tryFinishDualLoad();
}

void PassengerVisionCoordinator::stopSingleLane(bool isFront)
{
    CameraTrackWorker *worker = isFront ? m_frontWorker : m_rearWorker;
    if (!worker) {
        return;
    }

    if (isFront) {
        m_frontWorker = nullptr;
    } else {
        m_rearWorker = nullptr;
    }

    applyInferLoaded(worker, false);
    connect(worker, &QThread::finished, worker, &QObject::deleteLater, Qt::UniqueConnection);
    worker->requestStop();
}

void PassengerVisionCoordinator::abortInference()
{
    if (m_frontWorker || m_rearWorker) {
        emit logMessage(QStringLiteral("[RKNN] 停止前/后流水线线程，释放 NPU"));
    }
    applyInferLoaded(m_frontWorker, false);
    applyInferLoaded(m_rearWorker, false);
    stopCameras();
}

void PassengerVisionCoordinator::stopCameras()
{
    if (m_frontLoadTimeoutTimer) {
        m_frontLoadTimeoutTimer->stop();
    }
    if (m_rearLoadTimeoutTimer) {
        m_rearLoadTimeoutTimer->stop();
    }

    if (m_frontWorker) {
        m_frontWorker->requestStopAndWait();
        m_frontWorker->deleteLater();
        m_frontWorker = nullptr;
    }
    if (m_rearWorker) {
        m_rearWorker->requestStopAndWait();
        m_rearWorker->deleteLater();
        m_rearWorker = nullptr;
    }
}

