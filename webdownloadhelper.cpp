#include "webdownloadhelper.h"
#include "apppaths.h"
#include "trafficdatastore.h"
#include "vehiclegobals.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>
#include <algorithm>
#include <functional>

namespace {

QString kindBaseName(WebDownloadHelper::Kind kind)
{
    switch (kind) {
    case WebDownloadHelper::Kind::AppLog:
        return QStringLiteral("app");
    case WebDownloadHelper::Kind::Rs485Log:
        return QStringLiteral("rs485");
    case WebDownloadHelper::Kind::CanLog:
        return QStringLiteral("can_tx");
    case WebDownloadHelper::Kind::TripImages:
        return QStringLiteral("trip_images");
    }
    return QStringLiteral("download");
}

} // namespace

bool WebDownloadHelper::parseDateQuery(const QString &text, QDate *dayOut)
{
    if (!dayOut) {
        return false;
    }
    const QString trimmed = text.trimmed();
    QDate day = QDate::fromString(trimmed, Qt::ISODate);
    if (!day.isValid() && trimmed.size() == 8) {
        day = QDate::fromString(trimmed, QStringLiteral("yyyyMMdd"));
    }
    if (!day.isValid()) {
        day = VehicleGlobals::canDate();
    }
    *dayOut = day;
    return day.isValid();
}

QString WebDownloadHelper::exportCacheDir()
{
    const QString dir = AppPaths::joinPath(AppPaths::logsDir(), QStringLiteral(".web_export"));
    AppPaths::ensureDir(dir);
    return dir;
}

QString WebDownloadHelper::dailyRs485Path(const QDate &day)
{
    return AppPaths::joinPath(AppPaths::logsDir(),
                              QStringLiteral("rs485_rx_%1.log")
                                  .arg(day.toString(QStringLiteral("yyyyMMdd"))));
}

QString WebDownloadHelper::dailyCanPath(const QDate &day)
{
    const QString key = day.toString(QStringLiteral("yyyyMMdd"));
    const QString rxPath =
        AppPaths::joinPath(AppPaths::logsDir(), QStringLiteral("can_rx_%1.log").arg(key));
    const QString txPath =
        AppPaths::joinPath(AppPaths::logsDir(), QStringLiteral("can_tx_%1.log").arg(key));
    if (!QFileInfo::exists(rxPath) && !QFileInfo::exists(txPath)) {
        return QString();
    }
    const QString merged =
        AppPaths::joinPath(exportCacheDir(), QStringLiteral("can_%1.log").arg(key));
    QFile out(merged);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return QString();
    }
    for (const auto &source : {qMakePair(QStringLiteral("CAN RX"), rxPath),
                               qMakePair(QStringLiteral("CAN TX"), txPath)}) {
        QFile in(source.second);
        if (in.open(QIODevice::ReadOnly)) {
            out.write(("=== " + source.first + " ===\n").toUtf8());
            out.write(in.readAll());
            out.write("\n");
        }
    }
    return merged;
}

QString WebDownloadHelper::filterAppLogByDate(const QDate &day, QString *error)
{
    const QString src = AppPaths::appLogFile();
    if (!QFileInfo::exists(src)) {
        if (error) {
            *error = QStringLiteral("app.log 不存在");
        }
        return QString();
    }

    const QString dayTag = day.toString(QStringLiteral("yyyy-MM-dd"));
    const QString outPath = AppPaths::joinPath(
        exportCacheDir(),
        QStringLiteral("app_%1.log").arg(day.toString(QStringLiteral("yyyyMMdd"))));

    QFile inFile(src);
    if (!inFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error) {
            *error = QStringLiteral("无法读取 app.log");
        }
        return QString();
    }

    QFile outFile(outPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) {
            *error = QStringLiteral("无法创建临时导出文件");
        }
        return QString();
    }

    QTextStream in(&inFile);
    QTextStream out(&outFile);
    const QRegularExpression lineDate(QStringLiteral("^\\[(\\d{4}-\\d{2}-\\d{2})"));
    int matched = 0;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        const QRegularExpressionMatch match = lineDate.match(line);
        if (match.hasMatch()) {
            if (match.captured(1) == dayTag) {
                out << line << '\n';
                ++matched;
            }
            continue;
        }
        if (matched > 0) {
            out << line << '\n';
        }
    }

    if (matched == 0) {
        out << QStringLiteral("# %1 无 app.log 记录\n").arg(dayTag);
    }
    return outPath;
}

QStringList WebDownloadHelper::tripFoldersForDate(const QDate &day)
{
    QStringList folders;
    const QString yyyyMMdd = day.toString(QStringLiteral("yyyyMMdd"));
    const QString yyMMdd = day.toString(QStringLiteral("yyMMdd"));
    QDir root(AppPaths::passengerImageRootDir());
    if (!root.exists()) {
        return folders;
    }

    const QFileInfoList entries =
        root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &fi : entries) {
        const QString name = fi.fileName();
        if (!TrafficDataStore::isTripFolderName(name)) {
            continue;
        }
        if (name.size() == 12 && name.left(8) == yyyyMMdd) {
            folders.append(name);
            continue;
        }
        if (name.startsWith(QStringLiteral("Line")) && name.size() >= 11
            && name.mid(5, 6) == yyMMdd) {
            folders.append(name);
        }
    }
    return folders;
}

bool WebDownloadHelper::runZipCreate(const QString &archivePath, const QString &workDir,
                                     const QStringList &entries)
{
    if (entries.isEmpty()) {
        return false;
    }
    QProcess proc;
    proc.setProgram(QStringLiteral("zip"));
    QStringList args;
    args << QStringLiteral("-qr") << archivePath << entries;
    proc.setArguments(args);
    proc.setWorkingDirectory(workDir);
    proc.start();
    if (!proc.waitForFinished(180000)) {
        return false;
    }
    return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0
        && QFileInfo::exists(archivePath);
}

bool WebDownloadHelper::runTarCreate(const QString &archivePath, const QString &parentDir,
                                     const QStringList &entries)
{
    if (entries.isEmpty()) {
        return false;
    }
    QProcess proc;
    proc.setProgram(QStringLiteral("tar"));
    QStringList args;
    args << QStringLiteral("-czf") << archivePath << QStringLiteral("-C") << parentDir;
    args << entries;
    proc.setArguments(args);
    proc.start();
    if (!proc.waitForFinished(180000)) {
        return false;
    }
    return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0
        && QFileInfo::exists(archivePath);
}

QString WebDownloadHelper::buildTripImagesArchive(const QDate &day, QString *error)
{
    const QStringList folders = tripFoldersForDate(day);
    if (folders.isEmpty()) {
        if (error) {
            *error = QStringLiteral("该日期无行程截图目录");
        }
        return QString();
    }

    const QString imagesRoot = AppPaths::passengerImageRootDir();
    const QString dayKey = day.toString(QStringLiteral("yyyyMMdd"));
    const QString zipPath = AppPaths::joinPath(
        exportCacheDir(),
        QStringLiteral("trip_images_%1.zip").arg(dayKey));
    const QString tarPath = AppPaths::joinPath(
        exportCacheDir(),
        QStringLiteral("trip_images_%1.tar.gz").arg(dayKey));

    if (QFile::exists(zipPath)) {
        QFile::remove(zipPath);
    }
    if (QFile::exists(tarPath)) {
        QFile::remove(tarPath);
    }

    if (runZipCreate(zipPath, imagesRoot, folders)) {
        return zipPath;
    }
    if (runTarCreate(tarPath, imagesRoot, folders)) {
        return tarPath;
    }

    if (error) {
        *error = QStringLiteral("打包失败，请确认板端已安装 zip 或 tar");
    }
    return QString();
}

void WebDownloadHelper::collectDatesFromLogs(QSet<QDate> *dates)
{
    if (!dates) {
        return;
    }
    const QDate canToday = VehicleGlobals::canDate();
    if (canToday.isValid()) {
        dates->insert(canToday);
    }

    QDir dir(AppPaths::logsDir());
    if (!dir.exists()) {
        return;
    }

    const QRegularExpression dayRe(QStringLiteral("_(\\d{8})\\.log$"));
    const QFileInfoList files = dir.entryInfoList(QDir::Files);
    for (const QFileInfo &fi : files) {
        const QString name = fi.fileName();
        if (!name.startsWith(QStringLiteral("rs485_")) && !name.startsWith(QStringLiteral("can_"))
            && !name.startsWith(QStringLiteral("station_flow_"))) {
            continue;
        }
        const QRegularExpressionMatch match = dayRe.match(name);
        if (match.hasMatch()) {
            const QDate day = QDate::fromString(match.captured(1), QStringLiteral("yyyyMMdd"));
            if (day.isValid()) {
                dates->insert(day);
            }
        }
    }

    // 不再逐行扫描 app.log（体积大时会拖慢首次连接后的日期列表）
}

void WebDownloadHelper::collectDatesFromImages(QSet<QDate> *dates)
{
    if (!dates) {
        return;
    }
    QDir root(AppPaths::passengerImageRootDir());
    if (!root.exists()) {
        return;
    }
    const QFileInfoList entries =
        root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &fi : entries) {
        const QString name = fi.fileName();
        if (name.size() == 12) {
            bool digits = true;
            for (const QChar c : name) {
                if (!c.isDigit()) {
                    digits = false;
                    break;
                }
            }
            if (digits) {
                const QDate day = QDate::fromString(name.left(8), QStringLiteral("yyyyMMdd"));
                if (day.isValid()) {
                    dates->insert(day);
                }
                continue;
            }
        }
        if (!name.startsWith(QStringLiteral("Line")) || name.size() < 11) {
            continue;
        }
        const QDate day = QDate::fromString(name.mid(5, 6), QStringLiteral("yyMMdd"));
        if (day.isValid()) {
            dates->insert(day);
        }
    }
}

QStringList WebDownloadHelper::availableDates()
{
    QSet<QDate> dates;
    collectDatesFromLogs(&dates);
    collectDatesFromImages(&dates);

    QList<QDate> sorted = dates.values();
    std::sort(sorted.begin(), sorted.end(), std::greater<QDate>());

    QStringList out;
    out.reserve(sorted.size());
    for (const QDate &day : sorted) {
        out.append(day.toString(Qt::ISODate));
    }
    return out;
}

WebDownloadHelper::FileResult WebDownloadHelper::resolve(Kind kind, const QDate &day)
{
    FileResult result;
    if (!day.isValid()) {
        result.error = QStringLiteral("日期无效");
        return result;
    }

    const QString dayKey = day.toString(QStringLiteral("yyyyMMdd"));
    switch (kind) {
    case Kind::AppLog: {
        const QString path = filterAppLogByDate(day, &result.error);
        if (path.isEmpty()) {
            return result;
        }
        result.ok = true;
        result.path = path;
        result.downloadName = QStringLiteral("app_%1.log").arg(dayKey);
        result.contentType = QStringLiteral("text/plain; charset=utf-8");
        result.temporary = true;
        return result;
    }
    case Kind::Rs485Log: {
        const QString path = dailyRs485Path(day);
        if (!QFileInfo::exists(path)) {
            result.error = QStringLiteral("该日期无 RS485 日志文件");
            return result;
        }
        result.ok = true;
        result.path = path;
        result.downloadName = QFileInfo(path).fileName();
        result.contentType = QStringLiteral("text/plain; charset=utf-8");
        return result;
    }
    case Kind::CanLog: {
        const QString path = dailyCanPath(day);
        if (path.isEmpty() || !QFileInfo::exists(path)) {
            result.error = QStringLiteral("该日期无 CAN 日志文件");
            return result;
        }
        result.ok = true;
        result.path = path;
        result.downloadName = QFileInfo(path).fileName();
        result.contentType = QStringLiteral("text/plain; charset=utf-8");
        result.temporary = true;
        return result;
    }
    case Kind::TripImages: {
        const QString path = buildTripImagesArchive(day, &result.error);
        if (path.isEmpty()) {
            return result;
        }
        result.ok = true;
        result.path = path;
        result.downloadName = QFileInfo(path).fileName();
        result.contentType = path.endsWith(QStringLiteral(".zip"))
            ? QStringLiteral("application/zip")
            : QStringLiteral("application/gzip");
        result.temporary = true;
        return result;
    }
    }

    result.error = QStringLiteral("未知下载类型: %1").arg(kindBaseName(kind));
    return result;
}
