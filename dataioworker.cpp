#include "dataioworker.h"
#include "apppaths.h"
#include "vehiclegobals.h"
#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QTextStream>

namespace {

/** 从 can_tx_yyyyMMdd.log / rs485_rx_yyyyMMdd.log / station_flow_yyyyMMdd.log 解析日期。 */
QDate dateFromDailyLogFileName(const QString &fileName)
{
    static const QRegularExpression re(QStringLiteral("_(\\d{8})\\.log$"));
    const QRegularExpressionMatch match = re.match(fileName);
    if (!match.hasMatch()) {
        return QDate();
    }
    return QDate::fromString(match.captured(1), QStringLiteral("yyyyMMdd"));
}

/** 趟次目录名 yyyyMMddHHmm → 日期。 */
QDate dateFromSessionDirName(const QString &name)
{
    if (name.size() == 12) {
        bool ok = true;
        for (const QChar c : name) {
            if (!c.isDigit()) {
                ok = false;
                break;
            }
        }
        if (ok) {
            return QDate::fromString(name.left(8), QStringLiteral("yyyyMMdd"));
        }
    }
    if (name.startsWith(QStringLiteral("Line")) && name.size() >= 19) {
        // 兼容旧名 Line*_yyyyMMddHHmm
        return QDate::fromString(name.right(12).left(8), QStringLiteral("yyyyMMdd"));
    }
    return QDate();
}

} // namespace

DataIoWorker *DataIoWorker::instance()
{
    static DataIoWorker s;
    return &s;
}

DataIoWorker::DataIoWorker(QObject *parent)
    : QObject(parent)
{
    moveToThread(&m_thread);
}

DataIoWorker::~DataIoWorker()
{
    stop();
}

void DataIoWorker::start()
{
    if (m_started) {
        return;
    }
    m_started = true;
    m_thread.start();
}

void DataIoWorker::stop()
{
    if (!m_started) {
        return;
    }
    m_thread.quit();
    m_thread.wait(5000);
    m_started = false;
}

void DataIoWorker::appendTextLine(const QString &filePath, const QString &line)
{
    AppPaths::ensureDir(QFileInfo(filePath).absolutePath());
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        qWarning() << "[DataIoWorker] 写入失败" << filePath << file.errorString();
        return;
    }
    QTextStream out(&file);
    out << line << '\n';
}

void DataIoWorker::writeTextFile(const QString &filePath, const QString &content)
{
    AppPaths::ensureDir(QFileInfo(filePath).absolutePath());
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        qWarning() << "[DataIoWorker] 覆盖写入失败" << filePath << file.errorString();
        return;
    }
    QTextStream out(&file);
    out << content;
}

void DataIoWorker::ensureDirectory(const QString &path)
{
    AppPaths::ensureDir(path);
}

void DataIoWorker::ensureTripSummaryHeader(const QString &filePath, const QString &headerLine)
{
    AppPaths::ensureDir(QFileInfo(filePath).absolutePath());
    QFile file(filePath);
    if (file.exists() && file.size() > 0) {
        return;
    }
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        qWarning() << "[DataIoWorker] 写入趟次汇总失败" << filePath << file.errorString();
        return;
    }
    QTextStream out(&file);
    out << headerLine << '\n';
}

bool DataIoWorker::scheduleJpegSave(const QString &path, const QImage &image, int quality)
{
    if (image.isNull()) {
        return false;
    }
    {
        QMutexLocker lock(&m_jpegMutex);
        if (m_pendingJpegs.size() >= kMaxPendingJpegs) {
            return false;
        }
        m_pendingJpegs.enqueue(PendingJpeg{path, image, quality});
    }
    bool expected = false;
    if (m_jpegFlushPosted.compare_exchange_strong(expected, true)) {
        QMetaObject::invokeMethod(this, "flushPendingJpegSave", Qt::QueuedConnection);
    }
    return true;
}

void DataIoWorker::flushPendingJpegSave()
{
    m_jpegFlushPosted.store(false);
    PendingJpeg pending;
    {
        QMutexLocker lock(&m_jpegMutex);
        if (m_pendingJpegs.isEmpty()) {
            return;
        }
        pending = m_pendingJpegs.dequeue();
    }
    if (!pending.image.isNull()) {
        saveJpegImage(pending.path, pending.image, pending.quality);
    }
    {
        QMutexLocker lock(&m_jpegMutex);
        if (!m_pendingJpegs.isEmpty()) {
            bool expected = false;
            if (m_jpegFlushPosted.compare_exchange_strong(expected, true)) {
                QMetaObject::invokeMethod(this, "flushPendingJpegSave", Qt::QueuedConnection);
            }
        }
    }
}

void DataIoWorker::saveJpegImage(const QString &path, const QImage &image, int quality)
{
    if (image.isNull()) {
        return;
    }
    AppPaths::ensureDir(QFileInfo(path).absolutePath());
    QByteArray fmt = QFileInfo(path).suffix().toUpper().toLatin1();
    if (fmt.isEmpty()) {
        fmt = QByteArrayLiteral("PNG");
    }
    if (!image.save(path, fmt.constData(), quality)) {
        qWarning() << "[DataIoWorker] 保存截图失败" << path;
    }
}

void DataIoWorker::purgeFilesInDir(const QString &dirPath, int retentionDays,
                                   const QStringList &namePrefixes)
{
    QDir dir(dirPath);
    if (!dir.exists()) {
        return;
    }
    const QDate canToday = VehicleGlobals::canDate();
    if (!canToday.isValid()) {
        return;
    }
    const QFileInfoList files = dir.entryInfoList(QDir::Files);
    for (const QFileInfo &fi : files) {
        bool matched = namePrefixes.isEmpty();
        for (const QString &prefix : namePrefixes) {
            if (fi.fileName().startsWith(prefix)) {
                matched = true;
                break;
            }
        }
        if (!matched) {
            continue;
        }
        // 无 RTC：不用 lastModified，只信文件名中的 CAN 日历日。
        const QDate fileDay = dateFromDailyLogFileName(fi.fileName());
        if (!fileDay.isValid()) {
            continue;
        }
        // 保留含今天共 retentionDays 天（例：保留 3 天 → 删掉距今 ≥3 天的日期）。
        if (fileDay.daysTo(canToday) >= retentionDays) {
            QFile::remove(fi.absoluteFilePath());
        }
    }
}

void DataIoWorker::purgeSessionDirs(int retentionDays)
{
    QDir root(AppPaths::passengerImageRootDir());
    if (!root.exists()) {
        return;
    }
    const QDate canToday = VehicleGlobals::canDate();
    if (!canToday.isValid()) {
        return;
    }
    const QFileInfoList entries =
        root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &fi : entries) {
        const QDate dirDay = dateFromSessionDirName(fi.fileName());
        if (!dirDay.isValid()) {
            continue;
        }
        if (dirDay.daysTo(canToday) >= retentionDays) {
            QDir(fi.absoluteFilePath()).removeRecursively();
        }
    }
}

void DataIoWorker::purgeExpiredData(int retentionDays)
{
    if (retentionDays <= 0) {
        return;
    }
    if (!VehicleGlobals::canDate().isValid()) {
        qDebug() << "[DataIoWorker] 尚未收到 CAN 时间，跳过过期清理";
        return;
    }

    purgeFilesInDir(AppPaths::logsDir(), retentionDays,
                    {QStringLiteral("can_tx_"), QStringLiteral("can_rx_"),
                     QStringLiteral("rs485_"),
                     QString(AppPaths::File::StationFlowLogPrefix)});
    purgeSessionDirs(retentionDays);

    // 旧版目录名无法可靠解析 CAN 日期，且板端无 RTC，不用 mtime，保留不删。
}

int DataIoWorker::readTuohuaTripDirection()
{
    QFile file(AppPaths::tuohuaTripDirectionFile());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return -1;
    }
    const QString line = QString::fromUtf8(file.readAll()).trimmed();
    if (line == QLatin1String("0")) {
        return 0;
    }
    if (line == QLatin1String("1")) {
        return 1;
    }
    return -1;
}

void DataIoWorker::writeTuohuaTripDirection(quint8 sxx)
{
    AppPaths::ensureDir(QFileInfo(AppPaths::tuohuaTripDirectionFile()).absolutePath());
    QFile file(AppPaths::tuohuaTripDirectionFile());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return;
    }
    QTextStream out(&file);
    out << (sxx & 1);
}

int DataIoWorker::readTotalPassengers()
{
    QFile file(AppPaths::totalPassengerFile());
    if (!file.open(QIODevice::ReadOnly)) {
        return -1;
    }
    bool ok = false;
    const int saved = file.readAll().trimmed().toInt(&ok);
    if (!ok || saved < 0) {
        return -1;
    }
    return saved;
}

void DataIoWorker::writeTotalPassengers(int value)
{
    AppPaths::ensureDir(QFileInfo(AppPaths::totalPassengerFile()).absolutePath());
    QFile file(AppPaths::totalPassengerFile());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        qWarning() << "[DataIoWorker] 总客流写入失败" << AppPaths::totalPassengerFile();
        return;
    }
    file.write(QByteArray::number(value));
}
