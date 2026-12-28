#include "apppaths.h"
#include "appconfig.h"
#include "countgeometry.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QtGlobal>

namespace {

QString s_dataRoot;

const AppConfig &cfg()
{
    AppConfig::instance().ensureReady();
    return AppConfig::instance();
}

} // namespace

QString AppPaths::appRoot()
{
    if (QCoreApplication::instance()) {
        return QCoreApplication::applicationDirPath();
    }
    return QDir::currentPath();
}

QString AppPaths::dataRoot()
{
    if (!s_dataRoot.isEmpty()) {
        return s_dataRoot;
    }
    s_dataRoot = joinPath(appRoot(), QString::fromUtf8(Dir::Data));
    return s_dataRoot;
}

QString AppPaths::joinPath(const QString &base, const QString &name)
{
    return QDir(base).filePath(name);
}

int AppPaths::dataRetentionDays()
{
    return cfg().dataRetentionDays();
}

int AppPaths::tboxTimeMaxGapMs()
{
    return cfg().tboxTimeMaxGapMs();
}

int AppPaths::terminalNextStopTimeoutMs()
{
    const QByteArray env = qgetenv("TERMINAL_NEXTSTOP_TIMEOUT_MS");
    if (!env.isEmpty()) {
        bool ok = false;
        const int ms = env.toInt(&ok);
        if (ok && ms >= 60000) {
            return ms;
        }
    }
    return cfg().terminalNextStopTimeoutMs();
}

QString AppPaths::logsDir()
{
    return joinPath(dataRoot(), QString::fromUtf8(Dir::Logs));
}

QString AppPaths::paramDir()
{
    return joinPath(appRoot(), QString::fromUtf8(Dir::Param));
}

QString AppPaths::modelDir()
{
    return joinPath(appRoot(), QString::fromUtf8(Dir::Model));
}

QString AppPaths::passengerImageRootDir()
{
    return joinPath(dataRoot(), QStringLiteral("images"));
}

QString AppPaths::inferenceOutputDir()
{
    return joinPath(joinPath(dataRoot(), QString::fromUtf8(Dir::Inference)),
                    QString::fromUtf8(Dir::InferenceOutput));
}

QString AppPaths::appLogFile()
{
    return joinPath(logsDir(), QString::fromUtf8(File::AppLog));
}

QString AppPaths::appConfigYamlPath()
{
    return joinPath(paramDir(), QString::fromUtf8(File::AppConfigYaml));
}

QString AppPaths::countGeometryYamlPath()
{
    return joinPath(paramDir(), QString::fromUtf8(File::CountGeometryYaml));
}

QString AppPaths::totalPassengerFile()
{
    return joinPath(inferenceOutputDir(), QString::fromUtf8(File::TotalPassengers));
}

QString AppPaths::tuohuaTripDirectionFile()
{
    return joinPath(dataRoot(), QString::fromUtf8(File::TuohuaTripSxx));
}

QString AppPaths::frontRknnModelPath()
{
    return joinPath(modelDir(), cfg().inferFrontModelFileName());
}

QString AppPaths::rearRknnModelPath()
{
    return joinPath(modelDir(), cfg().inferRearModelFileName());
}

QString AppPaths::inferenceBackendName()
{
    return QStringLiteral("RKNN");
}

QString AppPaths::odResultsRoot()
{
    // 与 od_pp 可执行文件同级：<app>/od_pp/od_results/
    return joinPath(odPpDir(), QString::fromUtf8(Dir::OdResultsDir));
}

QString AppPaths::odPpDir()
{
    return joinPath(appRoot(), QString::fromUtf8(Dir::OdPp));
}

QString AppPaths::odPpExecutable()
{
    const QByteArray env = qgetenv("OD_PP_BIN");
    if (!env.isEmpty()) {
        return QString::fromLocal8Bit(env);
    }
    return joinPath(odPpDir(), QStringLiteral("od_pp"));
}

QString AppPaths::odPpDoneFile()
{
    return joinPath(dataRoot(), QString::fromUtf8(File::OdPpDone));
}

QString AppPaths::odCanDoneFile()
{
    return joinPath(dataRoot(), QString::fromUtf8(File::OdCanDone));
}

QString AppPaths::odCanStateFile(const QString &tripFolderName)
{
    return joinPath(joinPath(odResultsRoot(), tripFolderName),
                    QString::fromUtf8(File::OdCanStateFileName));
}

QString AppPaths::odPpSuccessFile(const QString &tripFolderName)
{
    return joinPath(joinPath(odResultsRoot(), tripFolderName),
                    QString::fromUtf8(File::OdPpSuccessFileName));
}

QString AppPaths::devPath(const QString &devName)
{
    if (devName.startsWith(QStringLiteral("/dev/"))) {
        return devName;
    }
    return QStringLiteral("/dev/") + devName;
}

QString AppPaths::rs485Device()
{
    return devPath(cfg().rs485DeviceName());
}

QString AppPaths::camera0Device()
{
    return devPath(cfg().cameraFrontDeviceName());
}

QString AppPaths::camera3Device()
{
    return devPath(cfg().cameraRearDeviceName());
}

int AppPaths::rearCameraStartDelayMs()
{
    return cfg().rearCameraStartDelayMs();
}

int AppPaths::captureFps()
{
    return cfg().captureFps();
}

QString AppPaths::canInterface()
{
    return cfg().canInterfaceName();
}

float AppPaths::inferConfThreshold()
{
    return cfg().inferConfThreshold();
}

int AppPaths::inferFrameSkip()
{
    return cfg().inferFrameSkip();
}

int AppPaths::inferWarmupMs()
{
    return cfg().inferWarmupMs();
}

quint16 AppPaths::webSocketPort()
{
    return cfg().webSocketPort();
}

int AppPaths::webStatusBroadcastIntervalMs()
{
    return cfg().webStatusBroadcastIntervalMs();
}

bool AppPaths::ensureDir(const QString &absoluteDir)
{
    return QDir().mkpath(absoluteDir);
}

void AppPaths::ensureLayout()
{
    ensureDir(dataRoot());
    ensureDir(paramDir());
    ensureDir(modelDir());
    AppConfig::instance().ensureReady();
    CountGeometryConfig::instance().ensureReady();
    ensureDir(logsDir());
    ensureDir(inferenceOutputDir());
    ensureDir(passengerImageRootDir());
    ensureDir(odResultsRoot());
}
