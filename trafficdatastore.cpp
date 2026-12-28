#include "trafficdatastore.h"
#include "apppaths.h"
#include "dataioworker.h"
#include "vehiclegobals.h"
#include <QDate>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>
#include <QTextStream>
#include <QtMath>

QChar TrafficDataStore::lineDirectionChar(quint8 sxx, bool waiting)
{
    if (waiting) {
        return QLatin1Char('W');
    }
    return (sxx & 0x01) ? QLatin1Char('D') : QLatin1Char('U');
}

QString TrafficDataStore::buildTripFolderName(quint8 sxx, const QDateTime &departureTime)
{
    Q_UNUSED(sxx);
    return departureTime.toString(QStringLiteral("yyyyMMddHHmm"));
}

bool TrafficDataStore::isTripFolderName(const QString &name)
{
    if (name.startsWith(QStringLiteral("Line")) && name.size() >= 11) {
        return true;
    }
    if (name.size() != 12) {
        return false;
    }
    for (const QChar c : name) {
        if (!c.isDigit()) {
            return false;
        }
    }
    return true;
}

QString TrafficDataStore::tripHmmFromFolderName(const QString &folderName)
{
    if (folderName.size() == 12) {
        return folderName.mid(8, 4);
    }
    if (folderName.startsWith(QStringLiteral("Line")) && folderName.size() >= 11) {
        return folderName.right(4);
    }
    return QString();
}

QString TrafficDataStore::tripSummaryFileName(const QString &folderName)
{
    const QString hmm = tripHmmFromFolderName(folderName);
    if (hmm.isEmpty() || folderName.size() != 12) {
        return QString();
    }
    return QStringLiteral("%1_%2.txt").arg(hmm, folderName);
}

QString TrafficDataStore::buildPassengerImageFileName(quint8 sxx, quint8 zdxh, bool isBoarding,
                                                      bool isFrontCamera,
                                                      const QDateTime &captureTime, int trackId,
                                                      const QString &tripHmm,
                                                      int boxX1, int boxY1, int boxX2, int boxY2,
                                                      bool waiting)
{
    const QChar lineDir = lineDirectionChar(sxx, waiting);
    const QString stationPart =
        QStringLiteral("%1%2")
            .arg(lineDir)
            .arg(static_cast<int>(zdxh), 3, 10, QLatin1Char('0'));
    const QChar boardChar = isBoarding ? QLatin1Char('N') : QLatin1Char('F');
    const QChar doorChar = isFrontCamera ? QLatin1Char('F') : QLatin1Char('R');
    const QString timePart = captureTime.toString(QStringLiteral("yyMMddHHmmss"));
    const QString idHex =
        QStringLiteral("%1").arg(trackId & 0xFFFF, 4, 16, QLatin1Char('0')).toLower();
    const QString hmm = tripHmm.isEmpty() ? captureTime.toString(QStringLiteral("HHmm")) : tripHmm;
    return QStringLiteral("%1_%2_%3_%4_%5_%6_%7_%8_%9.png")
        .arg(hmm, stationPart, QString(boardChar) + QString(doorChar), timePart, idHex,
             QString::number(boxX1), QString::number(boxY1), QString::number(boxX2),
             QString::number(boxY2));
}

TrafficDataStore *TrafficDataStore::instance()
{
    static TrafficDataStore s;
    DataIoWorker::instance()->start();
    return &s;
}

TrafficDataStore::TrafficDataStore(QObject *parent)
    : QObject(parent)
{
}

QString TrafficDataStore::dailyStationFlowLogFile(const QDate &day) const
{
    return AppPaths::joinPath(AppPaths::logsDir(),
                              QString(AppPaths::File::StationFlowLogPrefix)
                                  + day.toString(QStringLiteral("yyyyMMdd"))
                                  + QStringLiteral(".log"));
}

QString TrafficDataStore::escapeFlowField(const QString &value) const
{
    QString escaped = value;
    escaped.replace(QLatin1Char('|'), QLatin1Char('_'));
    escaped.replace(QLatin1Char('\n'), QLatin1Char(' '));
    escaped.replace(QLatin1Char('\r'), QLatin1Char(' '));
    return escaped.trimmed();
}

qint64 TrafficDataStore::appendStationFlowRecord(const StationFlowRecord &record,
                                                 const QString &canStatus,
                                                 const QString &canReason)
{
    QMutexLocker lock(&m_mutex);
    const QDateTime now =
        record.loggedAt.isValid() ? record.loggedAt : VehicleGlobals::canDateTime();
    if (!now.isValid()) {
        qWarning() << "[TrafficDataStore] 无 CAN 时间，跳过站点客流落盘";
        return 0;
    }
    const qint64 recordId =
        record.recordId > 0 ? record.recordId : now.toMSecsSinceEpoch();
    const QString line =
        QStringLiteral("[%1] FLOW id=%2 sxx=%3 zdxh=%4 fu=%5 fd=%6 ru=%7 rd=%8 total=%9 trip=%10 name=%11 ann=%12 can_time=%13 can=%14 reason=%15")
            .arg(now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")))
            .arg(recordId)
            .arg(record.sxx)
            .arg(record.zdxh)
            .arg(record.frontUp)
            .arg(record.frontDown)
            .arg(record.rearUp)
            .arg(record.rearDown)
            .arg(record.totalNum)
            .arg(escapeFlowField(record.tripFolder))
            .arg(escapeFlowField(record.stationName))
            .arg(escapeFlowField(record.announcement))
            .arg(escapeFlowField(record.canTimeText))
            .arg(escapeFlowField(canStatus))
            .arg(escapeFlowField(canReason));
    appendLineToDailyFile(dailyStationFlowLogFile(now.date()), line);
    appendTripStationLine(record);
    return recordId;
}

void TrafficDataStore::updateStationFlowCanStatus(qint64 recordId, const QString &canStatus,
                                                  const QString &canReason)
{
    if (recordId <= 0) {
        return;
    }
    QMutexLocker lock(&m_mutex);
    const QDateTime now = VehicleGlobals::canDateTime();
    if (!now.isValid()) {
        qWarning() << "[TrafficDataStore] 无 CAN 时间，跳过 CAN 状态更新落盘";
        return;
    }
    const QString line =
        QStringLiteral("[%1] CAN id=%2 status=%3 reason=%4")
            .arg(now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")))
            .arg(recordId)
            .arg(escapeFlowField(canStatus))
            .arg(escapeFlowField(canReason));
    appendLineToDailyFile(dailyStationFlowLogFile(now.date()), line);
}

void TrafficDataStore::appendLineToDailyFile(const QString &filePath, const QString &line)
{
    DataIoWorker *io = DataIoWorker::instance();
    QMetaObject::invokeMethod(io, "appendTextLine", Qt::QueuedConnection, Q_ARG(QString, filePath),
                              Q_ARG(QString, line));
}

void TrafficDataStore::initTripSummaryUnlocked(const QString &sessionRoot, quint8 sxx,
                                               const QDateTime &departureTime)
{
    if (sessionRoot.isEmpty() || !departureTime.isValid()) {
        return;
    }
    const QString folderName = QFileInfo(sessionRoot).fileName();
    const QString fileName = tripSummaryFileName(folderName);
    if (fileName.isEmpty()) {
        return;
    }
    const QString stamp = departureTime.toString(QStringLiteral("yyyyMMddHHmm"));
    const int updown = (sxx & 1) ? 2 : 1;
    const QString header =
        QStringLiteral("start time:%1 updown:%2").arg(stamp).arg(updown);
    const QString path = AppPaths::joinPath(sessionRoot, fileName);
    DataIoWorker *io = DataIoWorker::instance();
    QMetaObject::invokeMethod(io, "ensureTripSummaryHeader", Qt::QueuedConnection,
                              Q_ARG(QString, path), Q_ARG(QString, header));
}

void TrafficDataStore::appendTripStationLine(const StationFlowRecord &record)
{
    if (record.tripFolder.isEmpty() || !isTripFolderName(record.tripFolder)
        || record.tripFolder.size() != 12) {
        return;
    }
    const QString fileName = tripSummaryFileName(record.tripFolder);
    if (fileName.isEmpty()) {
        return;
    }
    const QDateTime tm =
        record.loggedAt.isValid() ? record.loggedAt : VehicleGlobals::canDateTime();
    if (!tm.isValid()) {
        return;
    }
    const QString line =
        QStringLiteral("id:%1 front:%2,%3 rear:%4,%5 tm:%6")
            .arg(record.zdxh)
            .arg(record.frontUp)
            .arg(record.frontDown)
            .arg(record.rearUp)
            .arg(record.rearDown)
            .arg(tm.toString(QStringLiteral("yyyy-MM-dd-HH:mm:ss")));
    const QString path =
        AppPaths::joinPath(AppPaths::joinPath(AppPaths::passengerImageRootDir(), record.tripFolder),
                           fileName);
    appendLineToDailyFile(path, line);
}

void TrafficDataStore::beginTripSessionUnlocked(quint8 sxx, const QDateTime &departureTime)
{
    if (!departureTime.isValid()) {
        qWarning() << "[TrafficDataStore] 无 CAN 时间，跳过新建趟次目录";
        return;
    }
    if (!m_sessionRoot.isEmpty()) {
        m_previousSessionRoot = m_sessionRoot;
    }
    const QString folderName = buildTripFolderName(sxx, departureTime);
    m_sessionRoot = AppPaths::joinPath(AppPaths::passengerImageRootDir(), folderName);
    m_imageSeq = 0;
    DataIoWorker *io = DataIoWorker::instance();
    QMetaObject::invokeMethod(io, "ensureDirectory", Qt::QueuedConnection,
                              Q_ARG(QString, m_sessionRoot));
    initTripSummaryUnlocked(m_sessionRoot, sxx, departureTime);
}

void TrafficDataStore::beginTripSession(quint8 sxx, const QDateTime &departureTime)
{
    QMutexLocker lock(&m_mutex);
    beginTripSessionUnlocked(sxx, departureTime);
}

QString TrafficDataStore::sessionRootDir() const
{
    QMutexLocker lock(&m_mutex);
    return m_sessionRoot;
}

QString TrafficDataStore::previousSessionRootDir() const
{
    QMutexLocker lock(&m_mutex);
    return m_previousSessionRoot;
}

QString TrafficDataStore::prepareNextTripFolder(quint8 sxx, const QDateTime &departureTime)
{
    QMutexLocker lock(&m_mutex);
    if (!departureTime.isValid()) {
        qWarning() << "[TrafficDataStore] 无 CAN 时间，跳过预建下一趟目录";
        m_preparedNextTripRoot.clear();
        return QString();
    }
    const QString folderName = buildTripFolderName(sxx, departureTime);
    m_preparedNextTripRoot = AppPaths::joinPath(AppPaths::passengerImageRootDir(), folderName);
    DataIoWorker *io = DataIoWorker::instance();
    QMetaObject::invokeMethod(io, "ensureDirectory", Qt::QueuedConnection,
                              Q_ARG(QString, m_preparedNextTripRoot));
    initTripSummaryUnlocked(m_preparedNextTripRoot, sxx, departureTime);
    return m_preparedNextTripRoot;
}

QString TrafficDataStore::preparedNextTripRoot() const
{
    QMutexLocker lock(&m_mutex);
    return m_preparedNextTripRoot;
}

void TrafficDataStore::commitPreparedNextTripFolder()
{
    QMutexLocker lock(&m_mutex);
    if (m_preparedNextTripRoot.isEmpty()) {
        return;
    }
    if (!m_sessionRoot.isEmpty()) {
        m_previousSessionRoot = m_sessionRoot;
    }
    m_sessionRoot = m_preparedNextTripRoot;
    m_preparedNextTripRoot.clear();
    m_imageSeq = 0;
}

void TrafficDataStore::clearPreparedNextTripFolder()
{
    QMutexLocker lock(&m_mutex);
    m_preparedNextTripRoot.clear();
}

QImage TrafficDataStore::cropDetectionBox(const QImage &frame, const QRectF &box) const
{
    if (frame.isNull() || box.isEmpty()) {
        return QImage();
    }

    const int fw = frame.width();
    const int fh = frame.height();
    const int ix1 = qBound(0, static_cast<int>(qFloor(box.left())), fw - 1);
    const int iy1 = qBound(0, static_cast<int>(qFloor(box.top())), fh - 1);
    const int ix2 = qBound(ix1 + 1, static_cast<int>(qCeil(box.right())), fw);
    const int iy2 = qBound(iy1 + 1, static_cast<int>(qCeil(box.bottom())), fh);
    return frame.copy(ix1, iy1, ix2 - ix1, iy2 - iy1);
}

bool TrafficDataStore::savePassengerCrop(const QImage &frame, const QRectF &box, bool isBoarding,
                                         int trackId, quint8 zdxh, quint8 sxx,
                                         const QDateTime &captureTime, bool isFrontCamera,
                                         bool waiting, const QString &sessionRootOverride)
{
    QString root;
    QString path;
    QImage crop;
    {
        QMutexLocker lock(&m_mutex);
        root = sessionRootOverride.isEmpty() ? m_sessionRoot : sessionRootOverride;
        if (root.isEmpty()) {
            return false;
        }

        crop = cropDetectionBox(frame, box);
        if (crop.isNull()) {
            return false;
        }

        const int fw = frame.width();
        const int fh = frame.height();
        const int ix1 = qBound(0, static_cast<int>(qFloor(box.left())), fw - 1);
        const int iy1 = qBound(0, static_cast<int>(qFloor(box.top())), fh - 1);
        const int ix2 = qBound(ix1 + 1, static_cast<int>(qCeil(box.right())), fw);
        const int iy2 = qBound(iy1 + 1, static_cast<int>(qCeil(box.bottom())), fh);

        ++m_imageSeq;
        const QString tripHmm = tripHmmFromFolderName(QFileInfo(root).fileName());
        const QString fileName =
            buildPassengerImageFileName(sxx, zdxh, isBoarding, isFrontCamera, captureTime, trackId,
                                        tripHmm, ix1, iy1, ix2, iy2, waiting);
        path = AppPaths::joinPath(root, fileName);
    }

    DataIoWorker *io = DataIoWorker::instance();
    if (!io->scheduleJpegSave(path, crop, 90)) {
        return false;
    }
    return true;
}

void TrafficDataStore::purgeExpiredData(int retentionDays)
{
    if (retentionDays <= 0) {
        return;
    }
    DataIoWorker *io = DataIoWorker::instance();
    QMetaObject::invokeMethod(io, "purgeExpiredData", Qt::QueuedConnection,
                              Q_ARG(int, retentionDays));
}

int TrafficDataStore::readTuohuaSavedTripDirection()
{
    // 仅状态机启动/换程初始化读取；调用者位于 VehicleLogicThread，不阻塞主线程。
    return DataIoWorker::instance()->readTuohuaTripDirection();
}

bool TrafficDataStore::writeTuohuaSavedTripDirection(quint8 sxx)
{
    DataIoWorker *io = DataIoWorker::instance();
    QMetaObject::invokeMethod(io, "writeTuohuaTripDirection", Qt::QueuedConnection,
                              Q_ARG(quint8, sxx));
    return true;
}

