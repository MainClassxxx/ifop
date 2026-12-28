#ifndef WEBDOWNLOADHELPER_H
#define WEBDOWNLOADHELPER_H

#include "types.h"
#include <QDate>
#include <QSet>
#include <QString>
#include <QStringList>

/** 网页控制台：按日期导出日志与行程截图压缩包 */
class WebDownloadHelper
{
public:
    enum class Kind {
        AppLog,
        Rs485Log,
        CanLog,
        TripImages
    };

    struct FileResult {
        bool ok = false;
        QString path;
        QString downloadName;
        QString contentType;
        QString error;
        bool temporary = false;
    };

    static bool parseDateQuery(const QString &text, QDate *dayOut);
    static QStringList availableDates();
    static FileResult resolve(Kind kind, const QDate &day);

private:
    static QString exportCacheDir();
    static QString dailyRs485Path(const QDate &day);
    static QString dailyCanPath(const QDate &day);
    static QString filterAppLogByDate(const QDate &day, QString *error);
    static QStringList tripFoldersForDate(const QDate &day);
    static QString buildTripImagesArchive(const QDate &day, QString *error);
    static bool runZipCreate(const QString &archivePath, const QString &workDir,
                             const QStringList &entries);
    static bool runTarCreate(const QString &archivePath, const QString &parentDir,
                             const QStringList &entries);
    static void collectDatesFromLogs(QSet<QDate> *dates);
    static void collectDatesFromImages(QSet<QDate> *dates);
};

#endif // WEBDOWNLOADHELPER_H
