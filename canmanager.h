#ifndef CANMANAGER_H
#define CANMANAGER_H

#include <QByteArray>
#include <QCanBusDevice>
#include <QObject>
#include <QString>
#include <QStringList>

/** SocketCAN 链路配置（ip link，RX/TX 共享）。 */
class CanLinkHelper
{
public:
    static constexpr int DefaultBitrate = 250000;

    static bool ensureLinkUp(const QString &interfaceName, int bitrate, QString *detail,
                             QString *statusLine = nullptr);
    static bool isInterfaceOperUp(const QString &interfaceName);

private:
    static bool runIpCommand(const QStringList &args, QString *detail);
    static bool setupSocketCanLink(const QString &interfaceName, int bitrate, QString *detail);
    static bool isInterfacePresent(const QString &interfaceName);
    static QString linkShowSummary(const QString &interfaceName);
};

/** 只读 SocketCAN：独立 QCanBusDevice，运行于 CanRxThread。 */
class CanRxManager : public QObject
{
    Q_OBJECT
public:
    explicit CanRxManager(QObject *parent = nullptr);
    ~CanRxManager() override;

    bool openSocket(const QString &interfaceName);
    void closeSocket();
    bool reconnectSocket();
    bool isOpen() const;
    QString lastError() const { return m_lastError; }

signals:
    void frameReceived(quint32 canId, QByteArray payload, bool extended);
    void logMessage(const QString &message);
    void errorOccurred(const QString &error);
    void socketOpened(bool ok, const QString &detail);

private slots:
    void onFramesReceived();
    void drainFrames();
    void onError(QCanBusDevice::CanBusError error);

private:
    bool createAndConnectDevice();

    QCanBusDevice *m_device = nullptr;
    QString m_interfaceName = QStringLiteral("can0");
    QString m_lastError;
    qint64 m_lastRxLogMs = 0;
    int m_rxMonitoredCount = 0;
};

/** 只写 SocketCAN：独立 QCanBusDevice，运行于 CanTxThread。 */
class CanTxManager : public QObject
{
    Q_OBJECT
public:
    explicit CanTxManager(QObject *parent = nullptr);
    ~CanTxManager() override;

    void setInterfaceName(const QString &interfaceName) { m_interfaceName = interfaceName; }
    void setBitrate(int bitrate) { m_bitrate = bitrate; }

    bool openSocket(const QString &interfaceName);
    void closeSocket();
    bool reconnectSocket();
    bool isOpen() const;
    QString lastError() const { return m_lastError; }

    bool sendFrame(quint32 canId, const QByteArray &payload, bool extended = false,
                   bool emitError = true);

signals:
    void logMessage(const QString &message);
    void errorOccurred(const QString &error);
    void linkRestored(const QString &interfaceName);
    void socketOpened(bool ok, const QString &detail);

private slots:
    void onError(QCanBusDevice::CanBusError error);

private:
    bool createAndConnectDevice();
    bool tryRecoverLinkAndReconnect();

    QCanBusDevice *m_device = nullptr;
    QString m_interfaceName = QStringLiteral("can0");
    QString m_lastError;
    int m_bitrate = CanLinkHelper::DefaultBitrate;
};

#endif // CANMANAGER_H
