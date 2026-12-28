#ifndef APPMAIN_H
#define APPMAIN_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QTimer>

class CanIoThread;
class Rs485IoThread;
class VehicleLogicThread;
class PassengerFlowController;
class WebRemoteServer;
class OdPpThread;
class VideoOutputThread;
class ScreenshotThread;
class LogThread;

/**
 * RS485 站点命令 + CAN 门状态驱动的 RKNN 双路实时客流（无头 Web 推流）。
 */
class m_main : public QObject
{
    Q_OBJECT
public:
    explicit m_main(QObject *parent = nullptr);
    ~m_main();

    /** 连接 Web 视频/日志，并在 IO 就绪后创建 Flow */
    void attachHeadless();

signals:
    void ready();

public slots:
    void startDeferred();

private slots:
    void onVehicleLogicReady();
    void onIoModuleReady();
    void onEngineReady(bool ok);
    void onPipelineWorkersStarted();
    void runOdPpScanAsync();
    void onOdPpScanFinished(const QString &skip, const QStringList &lines, int count,
                            const QStringList &odSuccessFolders);

private:
    void connectFlowLogs();
    void connectRs485TrafficLog();
    void connectVideoStreams();
    void startOdPpPeriodicScan();
    void resumePendingOdCanSends();
    void tryCreateFlowController();
    void tryStartDeferred();
    void tryOpenRs485Port();
    void tryOpenCanInterface();
    void webAppendAppLog(const QString &line);
    void webAppendCanLog(const QString &line);
    void webAppendRs485Log(const QString &line);

    Rs485IoThread *m_rs485Io = nullptr;
    CanIoThread *m_canIo = nullptr;
    VehicleLogicThread *m_vehicleLogic = nullptr;
    PassengerFlowController *m_flow = nullptr;
    QTimer *timCleanup = nullptr;
    QTimer *timOdPpScan = nullptr;
    bool m_odPpScanRunning = false;
    OdPpThread *m_odPp = nullptr;
    QThread *m_webThread = nullptr;
    WebRemoteServer *m_web = nullptr;
    VideoOutputThread *m_videoOutput = nullptr;
    ScreenshotThread *m_screenshot = nullptr;
    LogThread *m_logThread = nullptr;
    bool m_videoStreamsConnected = false;
    bool m_headlessAttached = false;
    bool m_deferredStarted = false;
    bool m_rs485Ready = false;
    bool m_canReady = false;
    bool m_flowLogsConnected = false;
    bool m_rs485TrafficLogConnected = false;
    bool m_rs485PortSignalConnected = false;
    bool m_rs485PortOpenRequested = false;
    bool m_canInterfaceOpenRequested = false;
    bool m_webStatusConnected = false;
};

#endif // APPMAIN_H
