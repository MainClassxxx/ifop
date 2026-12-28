#ifndef SERIALPORTMANAGER_H
#define SERIALPORTMANAGER_H

#include "apppaths.h"
#include "types.h"
#include <QObject>
#include <QSerialPort>
#include <QString>
#include <QTimer>

class SerialPortManager : public QObject
{
    Q_OBJECT
public:
    explicit SerialPortManager(QObject *parent = nullptr);
    ~SerialPortManager();

    bool openPort(const QString& portName, QSerialPort::OpenMode mode = QIODevice::ReadWrite);

    /** RS485 接收，自动选择 9600/19200 8N1；devName 可为 ttyS3 或 /dev/ttyS3 */
    Q_INVOKABLE bool openRs485Port(const QString &portName = AppPaths::rs485Device());
    Q_INVOKABLE bool openRs485Port(const QString &portName, qint32 baudRate);
    Q_INVOKABLE bool openRs485Port(const QString &portName, qint32 baudRate,
                                   Rs485ProtocolMode protocolMode);
    Q_INVOKABLE bool reopenRs485Port(qint32 baudRate);
    qint32 rs485BaudRate() const { return m_rs485BaudRate; }
    Rs485ProtocolMode rs485ProtocolMode() const { return m_rs485ProtocolMode; }
    void persistRs485BaudRate(qint32 baudRate);
    void persistRs485ProtocolMode(Rs485ProtocolMode mode);

    Q_INVOKABLE void closePort();
    bool isOpen() const;

    bool writeData(const QByteArray& data);
    QByteArray readAll();

    void setBaudRate(qint32 baudRate);
    void setDataBits(QSerialPort::DataBits dataBits);
    void setParity(QSerialPort::Parity parity);
    void setStopBits(QSerialPort::StopBits stopBits);
    void setFlowControl(QSerialPort::FlowControl flowControl);
    void flush();
    /** 丢弃串口驱动 RX 缓冲中尚未触发 readyRead 的字节 */
    void drainRs485Input();

    QString getPortName() const { return serial.portName(); }
    QString getErrorString() const { return serial.errorString(); }

signals:
    void readyRead();
    void errorOccurred(QSerialPort::SerialPortError error);

private:
    void startRxPollTimer();
    void stopRxPollTimer();

    QSerialPort serial;
    QTimer *m_rxPollTimer = nullptr;
    QString m_rs485PortName;
    qint32 m_rs485BaudRate;
    Rs485ProtocolMode m_rs485ProtocolMode = Rs485ProtocolMode::Bastong;
    qint64 m_rxByteTotal = 0;
    qint64 m_lastRxHeartbeatMs = 0;

private slots:
    void handleReadyRead();
    void handleError(QSerialPort::SerialPortError error);
    void pollRxBytes();
};

#endif // SERIALPORTMANAGER_H
