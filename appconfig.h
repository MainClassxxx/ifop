#ifndef APPCONFIG_H
#define APPCONFIG_H

#include "types.h"
#include <QString>
#include <QtGlobal>

/** 应用运行参数，统一从 param/config.yaml 加载（可用环境变量 APP_CONFIG 指定路径） */
class AppConfig
{
public:
    static AppConfig &instance();

    /** 确保 param 目录存在，缺省时生成 config.yaml 并加载 */
    void ensureReady();
    QString configFilePath() const;
    bool reload();

    int dataRetentionDays() const;

    QString rs485DeviceName() const;
    QString canInterfaceName() const;
    QString cameraFrontDeviceName() const;
    QString cameraRearDeviceName() const;

    qint32 rs485BaudRate() const;
    Rs485ProtocolMode rs485ProtocolMode() const;
    void setRs485BaudRate(qint32 baudRate);
    void setRs485ProtocolMode(Rs485ProtocolMode mode);
    bool rs485BaudLocked() const;
    /**
     * 锁定 RS485 波特率/协议：立即更新内存，YAML 经 DataIoWorker 异步落盘，
     * 避免在串口 RX 回调里同步写 eMMC。
     */
    void lockRs485Link(qint32 baudRate, Rs485ProtocolMode mode);

    int captureFps() const;
    int rearCameraStartDelayMs() const;

    int tboxTimeMaxGapMs() const;
    int terminalNextStopTimeoutMs() const;

    float inferConfThreshold() const;
    int inferFrameSkip() const;
    int inferWarmupMs() const;
    QString inferFrontModelFileName() const;
    QString inferRearModelFileName() const;

    quint16 webSocketPort() const;
    int webStatusBroadcastIntervalMs() const;

    /** CAN RX/TX 日志（Web / data/logs/can_*.log） */
    bool logCanEnabled() const;
    /** RS485 原始/站点日志（Web / data/logs/rs485_rx_*.log） */
    bool logRs485Enabled() const;
    /** 程序运行日志（AppLogger / Web 运行日志 / data/logs/app.log） */
    bool logAppEnabled() const;

    struct Values {
        int dataRetentionDays = 3;

        QString rs485Device = QStringLiteral("ttyS6");
        QString canInterface = QStringLiteral("can0");
        QString cameraFront = QStringLiteral("video11");
        QString cameraRear = QStringLiteral("video14");

        qint32 rs485BaudRate = 19200;
        Rs485ProtocolMode rs485Protocol = Rs485ProtocolMode::Tuohua;
        bool rs485BaudLocked = false;

        int captureFps = 15;
        int rearCameraStartDelayMs = 2000;

        int tboxMaxGapMs = 5000;
        int terminalNextStopTimeoutMs = 5 * 60 * 1000;

        float inferConfThreshold = 0.25f;
        int inferFrameSkip = 1;
        int inferWarmupMs = 800;
        QString inferFrontModel = QStringLiteral("head_int8_front.rknn");
        QString inferRearModel = QStringLiteral("head_int8_rear.rknn");

        quint16 webSocketPort = 8081;
        int webStatusBroadcastIntervalMs = 200;

        bool logCanEnabled = true;
        bool logRs485Enabled = true;
        bool logAppEnabled = true;
    };

private:
    AppConfig();

    void loadFromFile();
    bool writeDefaultIfMissing() const;
    void saveConfigFile() const;
    void scheduleSaveConfigFile() const;

    Values m_values;
    bool m_loaded = false;
};

#endif // APPCONFIG_H
