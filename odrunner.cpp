#include "odrunner.h"
#include "apppaths.h"
#include "trafficdatastore.h"
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QSet>
#include <QTextStream>
#include <QtGlobal>

namespace {

QMutex g_doneFileMutex;

int odPpTimeoutMs()
{
    return 600000;
}

bool ensureOdPpExecutablePermission(const QString &executable)
{
    QFileInfo fi(executable);
    if (!fi.exists()) {
        return false;
    }
    if (fi.isExecutable()) {
        return true;
    }
    QFile f(executable);
    // 部署/cp 后常丢 +x，启动前补可执行位
    if (!f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeGroup
                          | QFileDevice::ExeOther)) {
        return false;
    }
    return QFileInfo(executable).isExecutable();
}

OdPpRunner::Result makeResult(OdPpRunner::Status status, const QString &folderName,
                              const QString &message)
{
    OdPpRunner::Result result;
    result.status = status;
    result.tripFolderName = folderName;
    result.message = message;
    return result;
}

/** od_pp 常直接写 od_pp/od_results/2.txt（无趟次子目录），需认领到 <趟次>/2.txt。 */
QStringList odPpAlternateSuccessCandidates(const QString &tripDir, const QString &folderName)
{
    Q_UNUSED(folderName);
    const QString name = QString::fromUtf8(AppPaths::File::OdPpSuccessFileName);
    return QStringList{
        AppPaths::joinPath(AppPaths::odResultsRoot(), name), // od_pp/od_results/2.txt
        AppPaths::joinPath(tripDir, name),
    };
}

bool adoptOdPpSuccessOutput(const QString &tripDir, const QString &folderName, QString *adoptedFrom)
{
    const QString dest = AppPaths::odPpSuccessFile(folderName);
    if (QFile::exists(dest)) {
        return true;
    }

    for (const QString &src : odPpAlternateSuccessCandidates(tripDir, folderName)) {
        if (src == dest || !QFile::exists(src)) {
            continue;
        }
        AppPaths::ensureDir(QFileInfo(dest).absolutePath());
        QFile::remove(dest);
        if (QFile::rename(src, dest) || QFile::copy(src, dest)) {
            if (adoptedFrom) {
                *adoptedFrom = src;
            }
            // copy 留下源文件时删掉，避免下趟误认领同一份
            if (QFile::exists(src)) {
                QFile::remove(src);
            }
            return QFile::exists(dest);
        }
    }
    return false;
}

QString truncateForLog(const QString &text, int maxLen = 240)
{
    const QString t = text.trimmed();
    if (t.size() <= maxLen) {
        return t;
    }
    return t.left(maxLen) + QStringLiteral("…");
}

QSet<QString> loadDoneSet()
{
    QSet<QString> done;
    QFile file(AppPaths::odPpDoneFile());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return done;
    }
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (!line.isEmpty()) {
            done.insert(line);
        }
    }
    return done;
}

bool tripHasImages(const QString &tripDir)
{
    QDir dir(tripDir);
    if (!dir.exists()) {
        return false;
    }
    return !dir.entryList(QStringList() << QStringLiteral("*.png") << QStringLiteral("*.jpg")
                                        << QStringLiteral("*.jpeg"),
                        QDir::Files)
                .isEmpty();
}

bool isTripFolderName(const QString &name)
{
    return TrafficDataStore::isTripFolderName(name);
}

} // namespace

QString OdPpRunner::tripFolderNameFromPath(const QString &tripDir)
{
    return QFileInfo(tripDir).fileName();
}

QString OdPpRunner::latestActiveTripFolderName()
{
    const QString sessionDir = TrafficDataStore::instance()->sessionRootDir();
    if (!sessionDir.isEmpty()) {
        const QString name = tripFolderNameFromPath(sessionDir);
        if (isTripFolderName(name)) {
            return name;
        }
    }

    QDir root(AppPaths::passengerImageRootDir());
    if (!root.exists()) {
        return QString();
    }

    const QFileInfoList entries =
        root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
    for (const QFileInfo &fi : entries) {
        if (isTripFolderName(fi.fileName())) {
            return fi.fileName();
        }
    }
    return QString();
}

bool OdPpRunner::isMarkedDone(const QString &tripFolderName)
{
    if (tripFolderName.isEmpty()) {
        return false;
    }
    QMutexLocker lock(&g_doneFileMutex);
    return loadDoneSet().contains(tripFolderName);
}

bool OdPpRunner::hasSuccessOutput(const QString &tripFolderName)
{
    if (tripFolderName.isEmpty()) {
        return false;
    }
    return QFile::exists(AppPaths::odPpSuccessFile(tripFolderName));
}

bool OdPpRunner::markDone(const QString &tripFolderName)
{
    if (tripFolderName.isEmpty()) {
        return false;
    }

    QMutexLocker lock(&g_doneFileMutex);
    QSet<QString> done = loadDoneSet();
    if (done.contains(tripFolderName)) {
        return true;
    }

    AppPaths::ensureDir(QFileInfo(AppPaths::odPpDoneFile()).absolutePath());
    QFile file(AppPaths::odPpDoneFile());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return false;
    }
    QTextStream out(&file);
    out << tripFolderName << '\n';
    return true;
}

OdPpRunner::Result OdPpRunner::runTripFolder(const QString &tripDir, std::atomic_bool *cancel)
{
    const QString absTripDir = QFileInfo(tripDir).absoluteFilePath();
    const QString folderName = tripFolderNameFromPath(absTripDir);
    if (folderName.isEmpty() || !QDir(absTripDir).exists()) {
        return makeResult(OdPpRunner::Status::ProcessFailed, folderName,
                          QStringLiteral("行程目录不存在: %1").arg(tripDir));
    }

    if (isMarkedDone(folderName) || hasSuccessOutput(folderName)) {
        if (!isMarkedDone(folderName)) {
            markDone(folderName);
        }
        return makeResult(OdPpRunner::Status::AlreadyDone, folderName,
                          QStringLiteral("已处理，跳过 %1").arg(folderName));
    }

    if (!tripHasImages(absTripDir)) {
        markDone(folderName);
        return makeResult(OdPpRunner::Status::SkippedEmpty, folderName,
                          QStringLiteral("目录无截图，已记录跳过 %1").arg(folderName));
    }

    const QString executable = AppPaths::odPpExecutable();
    if (!QFileInfo::exists(executable)) {
        return makeResult(OdPpRunner::Status::ExecutableMissing, folderName,
                          QStringLiteral("未找到 od_pp: %1").arg(executable));
    }
    if (!ensureOdPpExecutablePermission(executable)) {
        return makeResult(OdPpRunner::Status::ProcessFailed, folderName,
                          QStringLiteral("od_pp 无执行权限且 chmod 失败: %1").arg(executable));
    }

    AppPaths::ensureDir(AppPaths::odResultsRoot());
    AppPaths::ensureDir(QFileInfo(AppPaths::odPpSuccessFile(folderName)).absolutePath());
    // 清掉扁平 2.txt，避免误认领上一趟输出
    const QString flatUnderOdPp = AppPaths::joinPath(
        AppPaths::odResultsRoot(), QString::fromUtf8(AppPaths::File::OdPpSuccessFileName));
    if (QFile::exists(flatUnderOdPp)) {
        QFile::remove(flatUnderOdPp);
    }

    QProcess proc;
    proc.setProgram(executable);
    proc.setArguments({absTripDir});
    proc.setWorkingDirectory(AppPaths::odPpDir());
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start();
    if (!proc.waitForStarted(10000)) {
        return makeResult(OdPpRunner::Status::ProcessFailed, folderName,
                          QStringLiteral("od_pp 启动失败 %1: %2")
                              .arg(folderName, proc.errorString()));
    }
    QElapsedTimer elapsed;
    elapsed.start();
    while (proc.state() != QProcess::NotRunning && elapsed.elapsed() < odPpTimeoutMs()
           && !(cancel && cancel->load(std::memory_order_acquire))) {
        proc.waitForFinished(250);
    }
    if (proc.state() != QProcess::NotRunning) {
        proc.kill();
        proc.waitForFinished(3000);
        if (cancel && cancel->load(std::memory_order_acquire)) {
            return makeResult(OdPpRunner::Status::ProcessFailed, folderName,
                              QStringLiteral("od_pp 已取消: %1").arg(folderName));
        }
        return makeResult(OdPpRunner::Status::ProcessFailed, folderName,
                          QStringLiteral("od_pp 超时 (%1 ms): %2")
                              .arg(odPpTimeoutMs())
                              .arg(folderName));
    }

    const QString output = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        return makeResult(OdPpRunner::Status::ProcessFailed, folderName,
                          QStringLiteral("od_pp 退出码 %1: %2 %3")
                              .arg(proc.exitCode())
                              .arg(folderName, truncateForLog(output)));
    }

    QString adoptedFrom;
    if (!hasSuccessOutput(folderName)
        && !adoptOdPpSuccessOutput(absTripDir, folderName, &adoptedFrom)) {
        QStringList seen;
        for (const QString &c : odPpAlternateSuccessCandidates(absTripDir, folderName)) {
            if (QFile::exists(c)) {
                seen.append(c);
            }
        }
        return makeResult(
            OdPpRunner::Status::OutputMissing, folderName,
            QStringLiteral("未生成 %1（exit=0，已查备用路径；stdout=%2%3）")
                .arg(AppPaths::odPpSuccessFile(folderName),
                     truncateForLog(output).isEmpty() ? QStringLiteral("(空)")
                                                      : truncateForLog(output),
                     seen.isEmpty() ? QStringLiteral("，均无 2.txt")
                                    : QStringLiteral("，但未能搬迁: %1").arg(seen.join(QLatin1Char(' ')))));
    }

    markDone(folderName);
    if (!adoptedFrom.isEmpty()) {
        return makeResult(OdPpRunner::Status::Success, folderName,
                          QStringLiteral("%1 → %2（自 %3 搬迁）")
                              .arg(folderName, AppPaths::odPpSuccessFile(folderName),
                                   adoptedFrom));
    }
    return makeResult(OdPpRunner::Status::Success, folderName,
                      QStringLiteral("%1 → %2")
                          .arg(folderName, AppPaths::odPpSuccessFile(folderName)));
}

QStringList OdPpRunner::listPendingTripFolders(const QString &excludeFolderName)
{
    QStringList pending;
    QDir root(AppPaths::passengerImageRootDir());
    if (!root.exists()) {
        return pending;
    }

    const QFileInfoList entries =
        root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &fi : entries) {
        const QString name = fi.fileName();
        if (!isTripFolderName(name)) {
            continue;
        }
        if (!excludeFolderName.isEmpty() && name == excludeFolderName) {
            continue;
        }
        if (isMarkedDone(name) || hasSuccessOutput(name)) {
            continue;
        }
        // 空目录也进入待处理：runTripFolder 会写入 od_pp_done 并永久跳过
        pending.append(fi.absoluteFilePath());
    }
    return pending;
}

int OdPpRunner::processPendingTrips(QStringList *logLines, QStringList *successFolderNames,
                                  const QString &excludeFolderName, std::atomic_bool *cancel)
{
    const QStringList pending = listPendingTripFolders(excludeFolderName);
    int successCount = 0;
    for (const QString &tripDir : pending) {
        if (cancel && cancel->load(std::memory_order_acquire)) {
            break;
        }
        const OdPpRunner::Result result = runTripFolder(tripDir, cancel);
        if (logLines) {
            logLines->append(result.message);
        }
        if (result.status == OdPpRunner::Status::Success) {
            ++successCount;
            if (successFolderNames && !result.tripFolderName.isEmpty()) {
                successFolderNames->append(result.tripFolderName);
            }
        }
        // AlreadyDone / SkippedEmpty 已写入 od_pp_done，下轮 listPending 会跳过
    }
    return successCount;
}

namespace odCan {

QMutex g_mutex;

QSet<QString> loadDoneSet()
{
    QSet<QString> done;
    QFile file(AppPaths::odCanDoneFile());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return done;
    }
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (!line.isEmpty()) {
            done.insert(line);
        }
    }
    return done;
}

bool parseBoolToken(const QString &value)
{
    return value == QStringLiteral("1") || value.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
}

} // namespace odCan

OdCanSendRunner::State OdCanSendRunner::loadState(const QString &tripFolderName)
{
    State state;
    if (tripFolderName.isEmpty()) {
        return state;
    }

    QFile file(AppPaths::odCanStateFile(tripFolderName));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return state;
    }

    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            continue;
        }
        const QString key = line.left(eq).trimmed();
        const QString value = line.mid(eq + 1).trimmed();
        if (key == QStringLiteral("next_index")) {
            state.nextIndex = value.toInt();
        } else if (key == QStringLiteral("total")) {
            state.totalPairs = value.toInt();
        } else         if (key == QStringLiteral("complete")) {
            state.complete = odCan::parseBoolToken(value);
        } else if (key == QStringLiteral("source_size")) {
            state.sourceSize = value.toLongLong();
        }
    }
    return state;
}

bool OdCanSendRunner::saveState(const QString &tripFolderName, const State &state)
{
    if (tripFolderName.isEmpty()) {
        return false;
    }

    AppPaths::ensureDir(QFileInfo(AppPaths::odCanStateFile(tripFolderName)).absolutePath());
    QFile file(AppPaths::odCanStateFile(tripFolderName));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        return false;
    }

    QTextStream out(&file);
    out << "next_index=" << state.nextIndex << '\n';
    out << "total=" << state.totalPairs << '\n';
    out << "complete=" << (state.complete ? 1 : 0) << '\n';
    out << "source_size=" << state.sourceSize << '\n';
    out.flush();
    file.flush();
    return true;
}

bool OdCanSendRunner::isMarkedDone(const QString &tripFolderName)
{
    if (tripFolderName.isEmpty()) {
        return false;
    }

    const State state = loadState(tripFolderName);
    if (state.complete) {
        return true;
    }

    QMutexLocker lock(&odCan::g_mutex);
    return odCan::loadDoneSet().contains(tripFolderName);
}

bool OdCanSendRunner::markDone(const QString &tripFolderName)
{
    if (tripFolderName.isEmpty()) {
        return false;
    }

    QMutexLocker lock(&odCan::g_mutex);
    QSet<QString> done = odCan::loadDoneSet();
    if (done.contains(tripFolderName)) {
        return true;
    }

    AppPaths::ensureDir(QFileInfo(AppPaths::odCanDoneFile()).absolutePath());
    QFile file(AppPaths::odCanDoneFile());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return false;
    }
    QTextStream out(&file);
    out << tripFolderName << '\n';
    out.flush();
    file.flush();
    return true;
}

QStringList OdCanSendRunner::listPendingTrips()
{
    QStringList pending;
    QDir root(AppPaths::odResultsRoot());
    if (!root.exists()) {
        return pending;
    }

    const QFileInfoList entries =
        root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &fi : entries) {
        const QString name = fi.fileName();
        if (!name.startsWith(QStringLiteral("Line"))) {
            continue;
        }
        if (!QFile::exists(AppPaths::odPpSuccessFile(name))) {
            continue;
        }
        if (isMarkedDone(name)) {
            continue;
        }
        pending.append(name);
    }
    return pending;
}
