#include "appconfig.h"
#include "apppaths.h"
#include "dataioworker.h"
#include "rs485protocol.h"
#include "yamlparam.h"
#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QMetaObject>
#include <QTextStream>
#include <QVariant>
#include <QDebug>

namespace {

constexpr char kConfigFileName[] = "config.yaml";
constexpr char kExampleConfigFileName[] = "config.yaml.example";

QString configPathFromEnv(const QString &appRoot)
{
    const QByteArray env = qgetenv("APP_CONFIG");
    if (!env.isEmpty()) {
        const QFileInfo info(QString::fromLocal8Bit(env));
        if (info.isDir()) {
            return AppPaths::joinPath(info.absoluteFilePath(),
                                      QString::fromUtf8(kConfigFileName));
        }
        return info.absoluteFilePath();
    }
    return AppPaths::joinPath(
        AppPaths::joinPath(appRoot, QString::fromUtf8(AppPaths::Dir::Param)),
        QString::fromUtf8(kConfigFileName));
}

qint32 normalizedRs485Baud(qint32 baudRate)
{
    if (baudRate == 19200 || baudRate == 9600) {
        return baudRate;
    }
    return 0;
}

QString valuesToYaml(const AppConfig::Values &values)
{
    return QStringLiteral(
               "# ifop_module 运行配置\n"
               "# 模型目录 model/；检测框/检测线见 count_geometry.yaml\n"
               "\n"
               "general:\n"
               "  data_retention_days: %1\n"
               "\n"
               "device:\n"
               "  rs485_device: %2\n"
               "  can_interface: %3\n"
               "  camera_front: %4\n"
               "  camera_rear: %5\n"
               "\n"
               "rs485:\n"
               "  baud_rate: %6\n"
               "  baud_locked: %7\n"
               "  protocol: %8\n"
               "\n"
               "capture:\n"
               "  fps: %9\n"
               "  rear_camera_start_delay_ms: %10\n"
               "\n"
               "tbox:\n"
               "  max_gap_ms: %11\n"
               "\n"
               "trip:\n"
               "  terminal_next_stop_timeout_ms: %12\n"
               "\n"
               "inference:\n"
               "  conf_threshold: %13\n"
               "  frame_skip: %14\n"
               "  warmup_ms: %15\n"
               "  front_model: %16\n"
               "  rear_model: %17\n"
               "\n"
               "web:\n"
               "  port: %18\n"
               "  status_broadcast_interval_ms: %19\n"
               "\n"
               "logging:\n"
               "  # false 关闭对应通道：Web 面板与 data/logs 落盘\n"
               "  can: %20\n"
               "  rs485: %21\n"
               "  app: %22\n")
        .arg(values.dataRetentionDays)
        .arg(values.rs485Device, values.canInterface, values.cameraFront, values.cameraRear)
        .arg(values.rs485BaudRate)
        .arg(values.rs485BaudLocked ? QStringLiteral("true") : QStringLiteral("false"))
        .arg(Rs485ProtocolRegistry::protocolModeToken(values.rs485Protocol))
        .arg(values.captureFps)
        .arg(values.rearCameraStartDelayMs)
        .arg(values.tboxMaxGapMs)
        .arg(values.terminalNextStopTimeoutMs)
        .arg(values.inferConfThreshold, 0, 'g', 6)
        .arg(values.inferFrameSkip)
        .arg(values.inferWarmupMs)
        .arg(values.inferFrontModel, values.inferRearModel)
        .arg(values.webSocketPort)
        .arg(values.webStatusBroadcastIntervalMs)
        .arg(values.logCanEnabled ? QStringLiteral("true") : QStringLiteral("false"))
        .arg(values.logRs485Enabled ? QStringLiteral("true") : QStringLiteral("false"))
        .arg(values.logAppEnabled ? QStringLiteral("true") : QStringLiteral("false"));
}

AppConfig::Values valuesFromFlatMap(const QMap<QString, QVariant> &flat)
{
    AppConfig::Values next;

    next.dataRetentionDays =
        qMax(1, YamlParam::intVal(flat, QStringLiteral("general.data_retention_days"),
                                 next.dataRetentionDays));

    next.rs485Device =
        YamlParam::stringVal(flat, QStringLiteral("device.rs485_device"), next.rs485Device);
    next.canInterface =
        YamlParam::stringVal(flat, QStringLiteral("device.can_interface"), next.canInterface);
    next.cameraFront =
        YamlParam::stringVal(flat, QStringLiteral("device.camera_front"), next.cameraFront);
    next.cameraRear =
        YamlParam::stringVal(flat, QStringLiteral("device.camera_rear"), next.cameraRear);

    const qint32 baud =
        normalizedRs485Baud(YamlParam::intVal(flat, QStringLiteral("rs485.baud_rate"),
                                             next.rs485BaudRate));
    if (baud > 0) {
        next.rs485BaudRate = baud;
    }
    next.rs485Protocol = Rs485ProtocolRegistry::protocolModeFromToken(
        YamlParam::stringVal(flat, QStringLiteral("rs485.protocol"),
                             Rs485ProtocolRegistry::protocolModeToken(next.rs485Protocol)));
    next.rs485BaudLocked =
        YamlParam::boolVal(flat, QStringLiteral("rs485.baud_locked"), next.rs485BaudLocked);

    next.captureFps = qMax(1, YamlParam::intVal(flat, QStringLiteral("capture.fps"), next.captureFps));
    next.rearCameraStartDelayMs =
        qMax(0, YamlParam::intVal(flat, QStringLiteral("capture.rear_camera_start_delay_ms"),
                                  next.rearCameraStartDelayMs));

    next.tboxMaxGapMs =
        qMax(1000, YamlParam::intVal(flat, QStringLiteral("tbox.max_gap_ms"), next.tboxMaxGapMs));
    next.terminalNextStopTimeoutMs = qMax(
        60000, YamlParam::intVal(flat, QStringLiteral("trip.terminal_next_stop_timeout_ms"),
                                 next.terminalNextStopTimeoutMs));

    next.inferConfThreshold =
        YamlParam::floatVal(flat, QStringLiteral("inference.conf_threshold"), next.inferConfThreshold);
    if (next.inferConfThreshold <= 0.f || next.inferConfThreshold > 1.f) {
        next.inferConfThreshold = 0.25f;
    }
    next.inferFrameSkip =
        qMax(1, YamlParam::intVal(flat, QStringLiteral("inference.frame_skip"), next.inferFrameSkip));
    next.inferWarmupMs =
        qMax(0, YamlParam::intVal(flat, QStringLiteral("inference.warmup_ms"), next.inferWarmupMs));
    next.inferFrontModel =
        YamlParam::stringVal(flat, QStringLiteral("inference.front_model"), next.inferFrontModel);
    next.inferRearModel =
        YamlParam::stringVal(flat, QStringLiteral("inference.rear_model"), next.inferRearModel);

    const int port = YamlParam::intVal(flat, QStringLiteral("web.port"), next.webSocketPort);
    next.webSocketPort = static_cast<quint16>(qBound(1, port, 65535));
    next.webStatusBroadcastIntervalMs = qMax(
        50, YamlParam::intVal(flat, QStringLiteral("web.status_broadcast_interval_ms"),
                              next.webStatusBroadcastIntervalMs));

    next.logCanEnabled =
        YamlParam::boolVal(flat, QStringLiteral("logging.can"), next.logCanEnabled);
    next.logRs485Enabled =
        YamlParam::boolVal(flat, QStringLiteral("logging.rs485"), next.logRs485Enabled);
    next.logAppEnabled =
        YamlParam::boolVal(flat, QStringLiteral("logging.app"), next.logAppEnabled);

    return next;
}

bool writeYamlFile(const QString &path, const AppConfig::Values &values)
{
    AppPaths::ensureDir(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        return false;
    }
    QTextStream stream(&file);
    stream << valuesToYaml(values);
    return true;
}

} // namespace

AppConfig &AppConfig::instance()
{
    static AppConfig s;
    return s;
}

AppConfig::AppConfig() = default;

QString AppConfig::configFilePath() const
{
    return configPathFromEnv(AppPaths::appRoot());
}

void AppConfig::ensureReady()
{
    if (m_loaded) {
        return;
    }
    AppPaths::ensureDir(AppPaths::paramDir());
    AppPaths::ensureDir(AppPaths::modelDir());
    writeDefaultIfMissing();
    loadFromFile();
    m_loaded = true;
}

bool AppConfig::reload()
{
    loadFromFile();
    m_loaded = true;
    return true;
}

bool AppConfig::writeDefaultIfMissing() const
{
    const QString path = configFilePath();
    if (QFileInfo::exists(path)) {
        return false;
    }

    const QString examplePath = AppPaths::joinPath(AppPaths::paramDir(),
                                                   QString::fromUtf8(kExampleConfigFileName));
    if (QFileInfo::exists(examplePath)) {
        return QFile::copy(examplePath, path);
    }

    return writeYamlFile(path, Values{});
}

void AppConfig::loadFromFile()
{
    QMap<QString, QVariant> flat;
    const QString path = configFilePath();
    if (YamlParam::loadFlat(path, &flat)) {
        m_values = valuesFromFlatMap(flat);
        return;
    }
    m_values = Values{};
}

void AppConfig::saveConfigFile() const
{
    writeYamlFile(configFilePath(), m_values);
}

void AppConfig::scheduleSaveConfigFile() const
{
    const QString path = configFilePath();
    const QString content = valuesToYaml(m_values);
    DataIoWorker *io = DataIoWorker::instance();
    if (!QMetaObject::invokeMethod(io, "writeTextFile", Qt::QueuedConnection,
                                   Q_ARG(QString, path), Q_ARG(QString, content))) {
        qWarning() << "[AppConfig] 异步写配置失败，改为同步写入" << path;
        writeYamlFile(path, m_values);
    }
}

int AppConfig::dataRetentionDays() const { return m_values.dataRetentionDays; }

QString AppConfig::rs485DeviceName() const { return m_values.rs485Device; }
QString AppConfig::canInterfaceName() const { return m_values.canInterface; }
QString AppConfig::cameraFrontDeviceName() const { return m_values.cameraFront; }
QString AppConfig::cameraRearDeviceName() const { return m_values.cameraRear; }

qint32 AppConfig::rs485BaudRate() const { return m_values.rs485BaudRate; }

Rs485ProtocolMode AppConfig::rs485ProtocolMode() const { return m_values.rs485Protocol; }

bool AppConfig::rs485BaudLocked() const { return m_values.rs485BaudLocked; }

void AppConfig::setRs485BaudRate(qint32 baudRate)
{
    const qint32 normalized = normalizedRs485Baud(baudRate);
    if (normalized == 0) {
        return;
    }
    m_values.rs485BaudRate = normalized;
    m_values.rs485BaudLocked = true;
    saveConfigFile();
}

void AppConfig::setRs485ProtocolMode(Rs485ProtocolMode mode)
{
    m_values.rs485Protocol = mode;
    saveConfigFile();
}

void AppConfig::lockRs485Link(qint32 baudRate, Rs485ProtocolMode mode)
{
    ensureReady();
    const qint32 normalized = normalizedRs485Baud(baudRate);
    if (normalized == 0) {
        return;
    }
    if (m_values.rs485BaudLocked && m_values.rs485BaudRate == normalized
        && m_values.rs485Protocol == mode) {
        return;
    }

    m_values.rs485BaudRate = normalized;
    m_values.rs485Protocol = mode;
    m_values.rs485BaudLocked = true;
    scheduleSaveConfigFile();
}

int AppConfig::captureFps() const { return m_values.captureFps; }
int AppConfig::rearCameraStartDelayMs() const { return m_values.rearCameraStartDelayMs; }
int AppConfig::tboxTimeMaxGapMs() const { return m_values.tboxMaxGapMs; }
int AppConfig::terminalNextStopTimeoutMs() const { return m_values.terminalNextStopTimeoutMs; }
float AppConfig::inferConfThreshold() const { return m_values.inferConfThreshold; }
int AppConfig::inferFrameSkip() const { return m_values.inferFrameSkip; }
int AppConfig::inferWarmupMs() const { return m_values.inferWarmupMs; }
QString AppConfig::inferFrontModelFileName() const { return m_values.inferFrontModel; }
QString AppConfig::inferRearModelFileName() const { return m_values.inferRearModel; }
quint16 AppConfig::webSocketPort() const { return m_values.webSocketPort; }
int AppConfig::webStatusBroadcastIntervalMs() const
{
    return m_values.webStatusBroadcastIntervalMs;
}
bool AppConfig::logCanEnabled() const { return m_values.logCanEnabled; }
bool AppConfig::logRs485Enabled() const { return m_values.logRs485Enabled; }
bool AppConfig::logAppEnabled() const { return m_values.logAppEnabled; }
