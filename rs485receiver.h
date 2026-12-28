#ifndef RS485RECEIVER_H
#define RS485RECEIVER_H

#include "types.h"
#include <QByteArray>
#include <QObject>
#include <QSerialPort>

class SerialPortManager;

/**
 * RS485 接收（替代原 STM32 USART1 从总线侧收数）。
 * 默认 19200 + 拓华；收到完整拓华帧(7E)或连续两帧非拓华后切 9600/巴士通，
 * 锁定当前波特率/协议并异步写入 config.yaml（重启后仍生效）。
 */
class SerialPortManager;

class Rs485Receiver : public QObject
{
    Q_OBJECT
public:
    explicit Rs485Receiver(SerialPortManager *serial, QObject *parent = nullptr);
    /** 串口 open 后同步持久化协议（构造时串口可能尚未打开） */
    Q_INVOKABLE void syncLinkModeFromSerial();

signals:
    void rawDataReceived(const QByteArray &data);
    void bastongStationReceived(const Rs485ParsedStationInfo &station);
    void trafficLog(const QString &direction, const QByteArray &data);

private slots:
    void onSerialReadyRead();
    void onSerialError(QSerialPort::SerialPortError error);

private:
    enum class LinkMode {
        AutoDetect,
        Bastong,
        Tuohua,
    };

    static LinkMode linkModeForProtocol(Rs485ProtocolMode mode);
    LinkMode linkModeFromSerial() const;
    bool shouldParseBastong() const;
    bool shouldParseTuohua() const;
    bool shouldTrackNonTuohuaFrames() const;
    void noteNonTuohuaFrame(const QByteArray &sample);
    bool consumeNonTuohuaFrame();
    bool discardLeadingGarbageForBastong();
    void resetRxPipelineAfterLinkSwitch();
    SerialPortManager *m_serial = nullptr;
    LinkMode m_linkMode = LinkMode::AutoDetect;
    QByteArray m_rxBuffer;
    int m_nonTuohuaFrameStreak = 0;
    int m_garbledBytesSinceValid = 0;
    bool m_baudAutoSwitched = false;
    bool m_baudLocked = false;

    bool processBuffer();
    bool processBastongFrames(bool *sawValidFrameOut);
    bool processTuohuaFrames(bool *sawValidFrameOut);
    void emitStation(const Rs485ParsedStationInfo &station,
                     const char *protocolTag);
    void markValidLink();
    void lockBaudAfterCompleteFrame(const QByteArray &frame);
    void persistLinkConfig();
    void maybeSwitchBaudForGarbled(int chunkSize, bool sawValidFrame);
    bool switchToAlternateBaud();
    bool activateBastongLink();
};

#endif // RS485RECEIVER_H
