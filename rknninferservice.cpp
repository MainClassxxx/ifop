#include "rknninferservice.h"
#include "applogger.h"
#include "apppaths.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSysInfo>
#include <cstdio>

#if defined(__linux__)
#include <unistd.h>
#endif

void RknnInferenceService::logRuntimeEnvironment()
{
    AppLogger::info(QStringLiteral("[RKNN] CPU=%1 uid=%2 euid=%3")
                        .arg(QSysInfo::currentCpuArchitecture())
                        .arg(getuid())
                        .arg(geteuid()));

    if (geteuid() != 0) {
        AppLogger::warn(QStringLiteral(
            "[RKNN] 当前非 root。官方 rknn_yolov5_video_demo 使用 sudo 才能访问 NPU；"
            "若 rknn_init 长时间无返回，请用 sudo 启动本程序"));
        AppLogger::warn(QStringLiteral(
            "[RKNN] 示例: cd deploy/bin && sudo -E ./ifop_module"));
        AppLogger::warn(QStringLiteral(
            "[RKNN] 或把用户加入 video 组: sudo usermod -aG video $USER 后重新登录"));
    }

    const char *devNodes[] = {"/dev/rknpu", "/dev/rknpu0", "/dev/galcore",
                              "/dev/dri/renderD128", "/dev/dri/card0", nullptr};
    for (int i = 0; devNodes[i]; ++i) {
        const QFileInfo fi(QString::fromUtf8(devNodes[i]));
        if (!fi.exists()) {
            continue;
        }
        AppLogger::info(QStringLiteral("[RKNN] %1 权限 owner=%2:%3 readable=%4")
                            .arg(devNodes[i])
                            .arg(fi.ownerId())
                            .arg(fi.groupId())
                            .arg(fi.isReadable() ? QStringLiteral("Y") : QStringLiteral("N")));
    }

    QFile cpuInfo(QStringLiteral("/proc/cpuinfo"));
    if (cpuInfo.open(QIODevice::ReadOnly)) {
        const QByteArray cpu = cpuInfo.readAll();
        if (cpu.contains("QEMU") || cpu.contains("qemu")) {
            AppLogger::warn(QStringLiteral(
                "[RKNN] 检测到 QEMU 环境，无真实 NPU，rknn_init 会卡住；请在 RV1126B 真机上运行"));
        }
    }
}

RknnInferenceService::RknnInferenceService(QObject *parent)
    : QObject(parent)
    , m_rknnDetector(new RknnYoloDetector())
{
}

RknnInferenceService::~RknnInferenceService()
{
    delete m_rknnDetector;
}

bool RknnInferenceService::loadModel(const QString &modelPath)
{
    fprintf(stderr, "[Boot] loadModel 开始 path=%s\n", qPrintable(modelPath));
    fflush(stderr);

    const QFileInfo fi(modelPath);
    if (!fi.exists() || !fi.isFile()) {
        QString listed;
        const QDir modelDir(AppPaths::modelDir());
        const QStringList rknnFiles =
            modelDir.entryList(QStringList() << QStringLiteral("*.rknn"), QDir::Files);
        listed = rknnFiles.isEmpty() ? QStringLiteral("(无)") : rknnFiles.join(QLatin1Char(' '));
        const QString err =
            QStringLiteral("模型文件不存在: %1（modelDir=%2 现有: %3）")
                .arg(modelPath, AppPaths::modelDir(), listed);
        fprintf(stderr, "[Boot] loadModel 失败 %s\n", qPrintable(err));
        fflush(stderr);
        AppLogger::warn(QStringLiteral("[推理] %1").arg(err));
        emit loadFinished(false, err);
        fprintf(stderr, "[Boot] loadModel 结束 ok=0\n");
        fflush(stderr);
        return false;
    }

    const qint64 modelBytes = fi.size();
    AppLogger::info(QStringLiteral("[推理] RKNN 线程开始加载: %1 (%2 字节)")
                        .arg(modelPath)
                        .arg(modelBytes));
    fprintf(stderr, "[Boot] loadModel 文件 OK %lld 字节，rknn_init…\n",
            static_cast<long long>(modelBytes));
    fflush(stderr);

    logRuntimeEnvironment();
    AppLogger::info(QStringLiteral("[RKNN] 推理线程 rknn_init…"));
    const bool ok = m_rknnDetector->load(modelPath);
    const QString err = ok ? QString() : m_rknnDetector->lastError();
    if (!ok && !err.isEmpty()) {
        AppLogger::warn(QStringLiteral("[RKNN] 推理线程加载失败: %1").arg(err));
        fprintf(stderr, "[Boot] loadModel 失败: %s\n", qPrintable(err));
        fflush(stderr);
    }

    emit loadFinished(ok, err);
    fprintf(stderr, "[Boot] loadModel 结束 ok=%d\n", ok ? 1 : 0);
    fflush(stderr);
    return ok;
}

QVector<Detection> RknnInferenceService::detect(QImage image, float confThres, float iouThres)
{
    if (!m_rknnDetector || !m_rknnDetector->isLoaded() || image.isNull()) {
        return {};
    }
    const RknnPreparedInput prep = m_rknnDetector->prepareInput(image);
    if (prep.rgbNhwc.isEmpty()) {
        return {};
    }
    return m_rknnDetector->runInference(prep, image, confThres, iouThres);
}
