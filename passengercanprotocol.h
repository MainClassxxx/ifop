#ifndef PASSENGERCANPROTOCOL_H
#define PASSENGERCANPROTOCOL_H

#include "passengerstationreport.h"
#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QtGlobal>

class CanTxManager;

/** 客流 CAN 协议：接收整车 CAN3 状态帧，并按扩展帧上报客流汇总。 */
class PassengerCanProtocol : public QObject
{
    Q_OBJECT
public:
    /** CAN3（整车）接收 ID */
    static constexpr quint32 kTco1SpeedId = 0x0CFE6CEEu;
    static constexpr quint32 kIpkSwitchId = 0x180BEF28u;
    static constexpr quint32 kDisplayGearId = 0x181528EFu;
    static constexpr quint32 kDoorStateId = 0x180AEF28u;
    static constexpr quint32 kTimeId = 0x18FF0F0Fu;

    /** 客流业务关心的 CAN3 接收 ID（过滤总线其它 ECU 帧，避免主线程事件队列被淹没）。 */
    static bool isMonitoredVehicleRxId(quint32 canId);

    static constexpr quint32 kFrontSummaryId = 0x18F72187u;
    static constexpr quint32 kRearSummaryId = 0x18F72287u;
    static constexpr quint32 kPfsStatusId = 0x18F72387u;
    /** 运行状态心跳：不受 T-Box 门控，1 Hz 单帧。 */
    static constexpr quint32 kHealthId = 0x18F72487u;
    static constexpr quint32 kOdInfo1Id = 0x18F72C87u;
    static constexpr quint32 kOdInfo2Id = 0x18F72D87u;

    struct OdResultPair {
        QByteArray info1;
        QByteArray info2;
    };

    struct TripSummaryRequest {
        quint8 sxx = 0;
        quint8 zdxh = 0;
        int frontUp = 0;
        int frontDown = 0;
        int rearUp = 0;
        int rearDown = 0;
        int totalNum = 0;
        int foH = 0;
        int foM = 0;
        int foS = 0;
        int fcH = 0;
        int fcM = 0;
        int fcS = 0;
        int roH = 0;
        int roM = 0;
        int roS = 0;
        int rcH = 0;
        int rcM = 0;
        int rcS = 0;
    };

    /** 解析 od_pp 输出的 2.txt（od_info1/od_info2 行） */
    static QList<OdResultPair> parseOdResultFile(const QString &path, QString *errorOut = nullptr);

    struct ParsedDoorState {
        bool valid = false;
        int frontState = 0;
        int rearState = 0;
    };

    struct ParsedTBoxTime {
        bool valid = false;
        int year = 0;
        int month = 0;
        int day = 0;
        int hour = 0;
        int minute = 0;
        int second = 0;
    };

    explicit PassengerCanProtocol(CanTxManager *can, QObject *parent = nullptr);

    void setStationInfo(quint8 sxx, quint8 zdxh) { m_sxx = sxx; m_zdxh = zdxh; }

    bool sendTripSummary(int frontUp, int frontDown, int rearUp, int rearDown,
                         int totalNum,
                         int foH, int foM, int foS, int fcH, int fcM, int fcS,
                         int roH, int roM, int roS, int rcH, int rcM, int rcS);

    /** 按 2.txt 顺序发送 OD：一组（od_info1→10ms→od_info2）连发 5 次、间隔 20ms，组间隔 5s */
    int sendOdResultFile(const QString &tripFolderName, const QString &path, int repeatEach = 1);

    /** 运行状态心跳（仅 CAN TX 线程调用，单帧、不连发、不刷 TX 日志）。 */
    bool sendHealthHeartbeat();

public slots:
    void postTripSummaryRequest(PassengerCanProtocol::TripSummaryRequest request);
    void postOdResultFile(const QString &tripFolderName, const QString &path, int repeatEach);

    /** J1939 TCO1：SPN1624  tachograph vehicle speed，1/256 km/h */
    static bool parseTco1Speed(const QByteArray &payload, double *speedKmhOut);
    /** IPK_switch：byte0 bit0=左转向 bit1=右转向（1=有效） */
    static bool parseIpkTurnSignals(const QByteArray &payload, bool *leftOut, bool *rightOut);
    /** DISPLAY：byte0 档位编码，见 gearTextFromRaw */
    static bool parseDisplayGear(const QByteArray &payload, quint8 *gearRawOut);
    static QString gearTextFromRaw(quint8 raw);
    /** IS：前后门状态，1=开 0=关 */
    static ParsedDoorState parseDoorState(const QByteArray &payload);
    /** T_Box_Time：年(2000+) 月 日 时 分 秒，各 1 字节 */
    static ParsedTBoxTime parseTBoxTime(const QByteArray &payload);
    static QString formatTBoxTime(const ParsedTBoxTime &time);

signals:
    void logMessage(const QString &msg);
    void tripSummarySent(bool ok);

private:
    static void setBitsLe(QByteArray *payload, int startBit, int bitLen, quint32 rawValue);
    static quint32 boundedRaw(int value, quint32 maxValue);
    QByteArray packDoorSummary(int totalIn, int totalOut, int passengerNum,
                               int oH, int oM, int oS, int cH, int cM, int cS) const;
    bool sendExtendedRepeated(quint32 canId, const QByteArray &payload, int times = 6,
                              const QString &tag = QString());
    bool sendFrontRearPairRepeated(const QByteArray &front, const QByteArray &rear, int times,
                                   int intervalMs);
    bool sendOneOdPair(const OdResultPair &pair, int repeatEach);
    bool sendOdTransferComplete(int totalPairs, int repeatEach);

    CanTxManager *m_can = nullptr;
    bool m_odPacePending = false;
    bool m_odFromPaceTimer = false;
    quint8 m_sxx = 0;
    quint8 m_zdxh = 0;
    quint8 m_healthSeq = 0;
    quint8 m_lastHealthByte0 = 0;
    bool m_healthByte0Known = false;
    qint64 m_lastHealthFailLogMs = 0;
};

Q_DECLARE_METATYPE(PassengerCanProtocol::TripSummaryRequest)

#endif // PASSENGERCANPROTOCOL_H
