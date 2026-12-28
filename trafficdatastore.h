#ifndef TRAFFICDATASTORE_H
#define TRAFFICDATASTORE_H

#include <QDateTime>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QRectF>
#include <QString>

/**
 * 客流相关本地持久化：CAN 发送日志、RS485 原始数据、乘客截图、站点客流汇总。
 * 默认保留 3 天（见 AppPaths::dataRetentionDays；截止日期用 CAN/T-Box 时间）。
 *
 * 图片目录（一趟一文件夹）：{yyyyMMddHHmm}/
 * 趟次汇总：{HHmm}_{yyyyMMddHHmm}.txt
 * 图片命名：{HHmm}_{U|D}{站序3}_{N|F}{F|R}_{yyMMddHHmmss}_{目标ID4位hex}_{x1}_{y1}_{x2}_{y2}.png
 * 例：202608170906/0906_D002_FF_260817091112_000e_286_19_473_274.png
 */
class TrafficDataStore : public QObject
{
    Q_OBJECT
public:
    static TrafficDataStore *instance();

    struct StationFlowRecord {
        qint64 recordId = 0;
        QDateTime loggedAt;
        QString canTimeText;
        quint8 sxx = 0;
        quint8 zdxh = 0;
        QString stationName;
        QString announcement;
        QString tripFolder;
        int frontUp = 0;
        int frontDown = 0;
        int rearUp = 0;
        int rearDown = 0;
        int totalNum = 0;
    };

    /** 写入站点客流记录，canStatus: pending/sent/failed/skipped */
    qint64 appendStationFlowRecord(const StationFlowRecord &record, const QString &canStatus,
                                   const QString &canReason = QString());

    /** 追加 CAN 发送结果更新行（同一 recordId） */
    void updateStationFlowCanStatus(qint64 recordId, const QString &canStatus,
                                    const QString &canReason = QString());

    /** 新开一趟：仅由站序 1 触发，目录 {yyyyMMddHHmm} */
    void beginTripSession(quint8 sxx, const QDateTime &departureTime);

    QString sessionRootDir() const;
    /** 站序 1 新建趟次前的上一趟目录（供首站下车截图归档） */
    QString previousSessionRootDir() const;
    /** 终点站换程：预创建下一趟目录（不切换当前 session） */
    QString prepareNextTripFolder(quint8 sxx, const QDateTime &departureTime);
    QString preparedNextTripRoot() const;
    /** 下一站时正式切换：上一趟←当前，当前←预备目录 */
    void commitPreparedNextTripFolder();
    void clearPreparedNextTripFolder();
    bool hasActiveSession() const { return !m_sessionRoot.isEmpty(); }

    /**
     * 在检测框竖直中轴线附近裁剪并保存。
     * isBoarding=true → N(上车)，false → F(下车)
     * sessionRootOverride 非空时写入指定趟次目录（否则为当前趟次）
     */
    bool savePassengerCrop(const QImage &frame, const QRectF &box, bool isBoarding, int trackId,
                           quint8 zdxh, quint8 sxx, const QDateTime &captureTime,
                           bool isFrontCamera, bool waiting = false,
                           const QString &sessionRootOverride = QString());


    /** 删除 data 下超过 retentionDays 的 CAN/485 日志与会话图片目录（按 CAN 日历与文件名日期判断） */
    void purgeExpiredData(int retentionDays);

    /** 生成规范文件名（不含路径） */
    static QString buildPassengerImageFileName(quint8 sxx, quint8 zdxh, bool isBoarding,
                                               bool isFrontCamera, const QDateTime &captureTime,
                                               int trackId, const QString &tripHmm,
                                               int boxX1, int boxY1, int boxX2, int boxY2,
                                               bool waiting = false);

    /** 生成趟次目录名：{yyyyMMddHHmm} */
    static QString buildTripFolderName(quint8 sxx, const QDateTime &departureTime);
    static bool isTripFolderName(const QString &name);
    static QString tripHmmFromFolderName(const QString &folderName);
    static QString tripSummaryFileName(const QString &folderName);

    /** 拓华：读取已保存上下行（0/1），无文件或无效返回 -1 */
    static int readTuohuaSavedTripDirection();
    /** 拓华：覆盖写入单行上下行 0 或 1（sxx&1） */
    static bool writeTuohuaSavedTripDirection(quint8 sxx);

private:
    explicit TrafficDataStore(QObject *parent = nullptr);

    static QChar lineDirectionChar(quint8 sxx, bool waiting);
    QString dailyStationFlowLogFile(const QDate &day) const;
    QString escapeFlowField(const QString &value) const;
    void appendLineToDailyFile(const QString &filePath, const QString &line);
    void beginTripSessionUnlocked(quint8 sxx, const QDateTime &departureTime);
    void initTripSummaryUnlocked(const QString &sessionRoot, quint8 sxx,
                                 const QDateTime &departureTime);
    void appendTripStationLine(const StationFlowRecord &record);
    QImage cropDetectionBox(const QImage &frame, const QRectF &box) const;

    mutable QMutex m_mutex;
    QString m_sessionRoot;
    QString m_previousSessionRoot;
    QString m_preparedNextTripRoot;
    int m_imageSeq = 0;
};

#endif // TRAFFICDATASTORE_H
