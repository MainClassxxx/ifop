#include "serialportmanager.h"
#include "appconfig.h"
#include "rs485protocol.h"
#include "systemhealth.h"
#include <QDateTime>
#include <QDebug>
#include <QEventLoop>
#include <QMetaObject>
#include <cstdio>
#include <QtGlobal>

#if defined(Q_OS_LINUX)
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {
constexpr qint32 kRs485DefaultBaud = 19200;
constexpr qint32 kRs485AlternateBaud = 9600;

qint32 normalizedRs485Baud(qint32 baudRate)
{
    if (baudRate == kRs485DefaultBaud || baudRate == kRs485AlternateBaud) {
        return baudRate;
    }
    return 0;
}

qint32 persistedRs485BaudRate()
{
    AppConfig::instance().ensureReady();
    return AppConfig::instance().rs485BaudRate();
}

Rs485ProtocolMode persistedRs485ProtocolMode()
{
    AppConfig::instance().ensureReady();
    return AppConfig::instance().rs485ProtocolMode();
}

Rs485ProtocolMode initialRs485ProtocolMode()
{
    return persistedRs485ProtocolMode();
}

qint32 initialRs485BaudRate()
{
    const qint32 persisted = persistedRs485BaudRate();
    if (persisted > 0) {
        return persisted;
    }

    return kRs485DefaultBaud;
}
} // namespace

SerialPortManager::SerialPortManager(QObject *parent)
    : QObject(parent),
      m_rs485BaudRate(0)
{
    connect(&serial, &QSerialPort::readyRead, this, &SerialPortManager::handleReadyRead);
    connect(&serial, &QSerialPort::errorOccurred, this, &SerialPortManager::handleError);
}

SerialPortManager::~SerialPortManager()
{
    closePort();
}

bool SerialPortManager::openPort(const QString& portName, QSerialPort::OpenMode mode)
{
    if (serial.isOpen())
        serial.close();

    serial.setPortName(portName);
    if (!serial.open(mode)) {
        qWarning() << "[Serial] 打开失败" << portName << serial.errorString();
        return false;
    }
    return true;
}

bool SerialPortManager::openRs485Port(const QString &portName)
{
    const Rs485ProtocolMode protocolMode = initialRs485ProtocolMode();
    return openRs485Port(portName, initialRs485BaudRate(), protocolMode);
}

bool SerialPortManager::openRs485Port(const QString &portName, qint32 baudRate)
{
    return openRs485Port(portName, baudRate, initialRs485ProtocolMode());
}

bool SerialPortManager::openRs485Port(const QString &portName, qint32 baudRate,
                                 Rs485ProtocolMode protocolMode)
{
    const qint32 normalized = normalizedRs485Baud(baudRate);
    if (normalized == 0) {
        qWarning() << "[RS485] 不支持的波特率:" << baudRate << "仅支持 9600/19200";
        SystemHealth::setRs485Open(false);
        return false;
    }

    if (serial.isOpen())
        serial.close();
    SystemHealth::setRs485Open(false);

    serial.setPortName(portName);
    serial.setBaudRate(normalized);
    serial.setDataBits(QSerialPort::Data8);
    serial.setParity(QSerialPort::NoParity);
    serial.setStopBits(QSerialPort::OneStop);
    serial.setFlowControl(QSerialPort::NoFlowControl);

    serial.clearError();
    // 部分板载 UART 驱动在 O_RDONLY 下不报 readyRead，需 ReadWrite
    if (!serial.open(QIODevice::ReadWrite)) {
        fprintf(stderr, "[RS485] 打开失败 %s: %s\n", qPrintable(portName),
                qPrintable(serial.errorString()));
        fflush(stderr);
        qWarning() << "[RS485] 打开失败" << portName << serial.errorString();
        SystemHealth::setRs485Open(false);
        return false;
    }

    // 半双工 RS485：默认拉低 RTS，把收发器放在接收侧（cat O_RDONLY 能收、程序收不到时常见原因）
    serial.setDataTerminalReady(true);
    serial.setRequestToSend(false);
    // 0 = Qt 不限制应用层读缓冲，避免长站报帧被截
    serial.setReadBufferSize(0);

    // 只清输入残留，避免触碰输出方向控制
    serial.clear(QSerialPort::Input);

    m_rs485PortName = portName;
    m_rs485BaudRate = normalized;
    m_rs485ProtocolMode = protocolMode;
    m_rxByteTotal = 0;
    m_lastRxHeartbeatMs = 0;
    Rs485ProtocolRegistry::setActiveProtocolMode(protocolMode);
    startRxPollTimer();
    fprintf(stderr, "[RS485] 已打开 %s %d 8N1 %s isOpen=%d\n",
            qPrintable(portName), static_cast<int>(normalized),
            qPrintable(Rs485ProtocolRegistry::protocolLabel()),
            serial.isOpen() ? 1 : 0);
    fflush(stderr);
    qDebug() << "[RS485] 已打开" << portName << normalized << "8N1"
             << Rs485ProtocolRegistry::protocolLabel();
    SystemHealth::setRs485Open(true);
    return true;
}

bool SerialPortManager::reopenRs485Port(qint32 baudRate)
{
    const QString portName = !m_rs485PortName.isEmpty() ? m_rs485PortName : serial.portName();
    if (portName.isEmpty()) {
        qWarning() << "[RS485] 无串口名称，无法重开波特率" << baudRate;
        return false;
    }

    qDebug() << "[RS485] 重新打开" << portName << "波特率" << baudRate
            << Rs485ProtocolRegistry::protocolModeToken(m_rs485ProtocolMode);
    return openRs485Port(portName, baudRate, m_rs485ProtocolMode);
}

void SerialPortManager::persistRs485BaudRate(qint32 baudRate)
{
    const qint32 normalized = normalizedRs485Baud(baudRate);
    if (normalized == 0) {
        return;
    }

    AppConfig::instance().ensureReady();
    AppConfig::instance().setRs485BaudRate(normalized);
}

void SerialPortManager::persistRs485ProtocolMode(Rs485ProtocolMode mode)
{
    AppConfig::instance().ensureReady();
    AppConfig::instance().setRs485ProtocolMode(mode);
}

void SerialPortManager::closePort()
{
    stopRxPollTimer();
    if (serial.isOpen())
        serial.close();
    SystemHealth::setRs485Open(false);
}

void SerialPortManager::startRxPollTimer()
{
    if (!m_rxPollTimer) {
        m_rxPollTimer = new QTimer(this);
        // 10ms：板端 UART notifier 不可靠时靠轮询兜底，降低半帧概率
        m_rxPollTimer->setInterval(10);
        connect(m_rxPollTimer, &QTimer::timeout, this, &SerialPortManager::pollRxBytes);
    }
    if (!m_rxPollTimer->isActive()) {
        m_rxPollTimer->start();
    }
}

void SerialPortManager::stopRxPollTimer()
{
    if (m_rxPollTimer) {
        m_rxPollTimer->stop();
    }
}

void SerialPortManager::pollRxBytes()
{
    if (!serial.isOpen()) {
        return;
    }

    // 不做 waitForReadyRead：部分 Rockchip UART 上会卡住事件循环。
    // 只用 bytesAvailable + FIONREAD 探测内核已到字节。
    qint64 avail = serial.bytesAvailable();
#if defined(Q_OS_LINUX)
    if (avail <= 0) {
        const qintptr fd = serial.handle();
        if (fd >= 0) {
            int bytes = 0;
            if (::ioctl(static_cast<int>(fd), FIONREAD, &bytes) == 0 && bytes > 0) {
                avail = bytes;
            }
        }
    }
#endif
    if (avail > 0) {
        emit readyRead();
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_lastRxHeartbeatMs == 0) {
        m_lastRxHeartbeatMs = now;
    }
    if (now - m_lastRxHeartbeatMs >= 5000) {
        m_lastRxHeartbeatMs = now;
        if (m_rxByteTotal == 0) {
            fprintf(stderr,
                    "[RS485] 仍无数据 port=%s baud=%d avail=%lld（确认设备节点/波特率，且勿 cat 抢占）\n",
                    qPrintable(serial.portName()),
                    static_cast<int>(m_rs485BaudRate),
                    static_cast<long long>(avail));
            fflush(stderr);
        } else {
            fprintf(stderr, "[RS485] RX 累计 %lld B port=%s\n",
                    static_cast<long long>(m_rxByteTotal),
                    qPrintable(serial.portName()));
            fflush(stderr);
        }
    }
}


bool SerialPortManager::isOpen() const
{
    return serial.isOpen();
}

bool SerialPortManager::writeData(const QByteArray& data)
{
    if (!serial.isOpen())
        return false;
    qint64 written = serial.write(data);
    serial.flush();
    return written == data.size();
}

QByteArray SerialPortManager::readAll()
{
    const QByteArray data = serial.readAll();
    if (!data.isEmpty()) {
        if (m_rxByteTotal == 0) {
            fprintf(stderr, "[RS485] 首包 RX %d B hex=%s\n",
                    data.size(),
                    qPrintable(QString::fromLatin1(data.left(32).toHex(' ').toUpper())));
            fflush(stderr);
        }
        m_rxByteTotal += static_cast<qint64>(data.size());
    }
    return data;
}

void SerialPortManager::setBaudRate(qint32 baudRate)
{
    serial.setBaudRate(baudRate);
}

void SerialPortManager::setDataBits(QSerialPort::DataBits dataBits)
{
    serial.setDataBits(dataBits);
}

void SerialPortManager::setParity(QSerialPort::Parity parity)
{
    serial.setParity(parity);
}

void SerialPortManager::setStopBits(QSerialPort::StopBits stopBits)
{
    serial.setStopBits(stopBits);
}

void SerialPortManager::setFlowControl(QSerialPort::FlowControl flowControl)
{
    serial.setFlowControl(flowControl);
}

void SerialPortManager::flush()
{
    serial.flush();
}

void SerialPortManager::drainRs485Input()
{
    if (!serial.isOpen()) {
        return;
    }
    while (serial.waitForReadyRead(0)) {
        serial.readAll();
    }
}

void SerialPortManager::handleReadyRead()
{
    emit readyRead();
}

void SerialPortManager::handleError(QSerialPort::SerialPortError error)
{
    if (error != QSerialPort::NoError) {
        qWarning() << "[Serial]" << serial.portName() << serial.errorString();
    }
    SystemHealth::setRs485Open(serial.isOpen());
    emit errorOccurred(error);
}
