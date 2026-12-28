#ifndef CANIOTHREAD_H
#define CANIOTHREAD_H

#include "canmanager.h"
#include <QObject>
#include <QString>
#include <QThread>

class PassengerCanProtocol;
class PassengerCanIngress;
class PassengerVehicleStateMachine;
class QTimer;

class CanRxWorker : public QObject
{
    Q_OBJECT
public:
    explicit CanRxWorker(PassengerVehicleStateMachine *stateMachine, QObject *parent = nullptr);

    CanRxManager *rxManager() const { return m_rx; }

public slots:
    void setup();
    void shutdown();
    void openSocket(const QString &interfaceName);
    void reconnectSocket();

signals:
    void ready();
    void logMessage(const QString &message);
    void errorOccurred(const QString &error);
    void socketOpened(bool ok, const QString &detail);

private:
    PassengerVehicleStateMachine *m_stateMachine = nullptr;
    CanRxManager *m_rx = nullptr;
    PassengerCanIngress *m_ingress = nullptr;
};

class CanTxWorker : public QObject
{
    Q_OBJECT
public:
    explicit CanTxWorker(QObject *parent = nullptr);

    CanTxManager *txManager() const { return m_tx; }
    PassengerCanProtocol *protocol() const { return m_proto; }

public slots:
    void setup();
    void shutdown();
    /** 在 TX 线程执行 ip link up（避免阻塞主线程 / WebSocket）后打开 TX socket */
    void prepareLinkAndOpen(const QString &interfaceName, int bitrate);
    void openSocket(const QString &interfaceName, int bitrate);
    void reconnectSocket();
    void onHealthTick();

signals:
    void ready();
    void logMessage(const QString &message);
    void errorOccurred(const QString &error);
    void tripSummarySent(bool ok);
    void socketOpened(bool ok, const QString &detail);
    void linkRestored(const QString &interfaceName);
    void linkPrepared(bool ok, const QString &linkDetail, const QString &statusLine,
                      const QString &interfaceName, int bitrate);

private:
    void startHealthTimer();
    void stopHealthTimer();

    CanTxManager *m_tx = nullptr;
    PassengerCanProtocol *m_proto = nullptr;
    QTimer *m_healthTimer = nullptr;
    QString m_interfaceName;
};

/** CAN 门面：RX/TX 双线程双 socket，对外 API 与原先 CanIoThread 兼容。 */
class CanIoThread : public QObject
{
    Q_OBJECT
public:
    explicit CanIoThread(PassengerVehicleStateMachine *stateMachine, QObject *parent = nullptr);
    ~CanIoThread() override;

    void start();
    void stop();

    bool isReady() const { return m_ready; }
    CanRxManager *canRxManager() const;
    /** @deprecated 使用 canRxManager() */
    CanRxManager *canManager() const { return canRxManager(); }
    PassengerCanProtocol *protocol() const;

public slots:
    void openInterface(const QString &interfaceName, int bitrate);

signals:
    void ready();
    void logMessage(const QString &message);
    void rxLogMessage(const QString &message);
    void txLogMessage(const QString &message);
    void errorOccurred(const QString &error);
    void tripSummarySent(bool ok);
    void interfaceOpened(bool ok, const QString &detail);

private slots:
    void onWorkerReady();
    void onLinkPrepared(bool ok, const QString &linkDetail, const QString &statusLine,
                         const QString &interfaceName, int bitrate);
    void onRxSocketOpened(bool ok, const QString &detail);
    void onTxSocketOpened(bool ok, const QString &detail);
    void onTxLinkRestored(const QString &interfaceName);

private:
    void tryEmitReady();
    void tryFinishInterfaceOpen();

    PassengerVehicleStateMachine *m_stateMachine = nullptr;
    QThread m_rxThread;
    QThread m_txThread;
    CanRxWorker *m_rxWorker = nullptr;
    CanTxWorker *m_txWorker = nullptr;
    bool m_running = false;
    bool m_ready = false;
    bool m_rxWorkerReady = false;
    bool m_txWorkerReady = false;
    bool m_rxSocketReported = false;
    bool m_txSocketReported = false;
    bool m_rxSocketOk = false;
    bool m_txSocketOk = false;
    bool m_lastLinkOk = false;
    QString m_openInterfaceName;
    int m_openBitrate = CanLinkHelper::DefaultBitrate;
    QString m_rxOpenError;
    QString m_txOpenError;
};

#endif // CANIOTHREAD_H
