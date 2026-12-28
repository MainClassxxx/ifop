#ifndef ODRUNNER_H
#define ODRUNNER_H

#include <QString>
#include <QStringList>
#include <atomic>

class TrafficDataStore;

class OdPpRunner
{
public:
    enum class Status {
        Success,
        AlreadyDone,
        SkippedEmpty,
        ExecutableMissing,
        ProcessFailed,
        OutputMissing,
    };

    struct Result {
        Status status = Status::ProcessFailed;
        QString tripFolderName;
        QString message;
    };

    static QString tripFolderNameFromPath(const QString &tripDir);
    static QString latestActiveTripFolderName();
    static bool isMarkedDone(const QString &tripFolderName);
    static bool hasSuccessOutput(const QString &tripFolderName);
    static bool markDone(const QString &tripFolderName);
    static Result runTripFolder(const QString &tripDir, std::atomic_bool *cancel = nullptr);
    static QStringList listPendingTripFolders(const QString &excludeFolderName = QString());
    static int processPendingTrips(QStringList *logLines = nullptr,
                                   QStringList *successFolderNames = nullptr,
                                   const QString &excludeFolderName = QString(),
                                   std::atomic_bool *cancel = nullptr);
};

class OdCanSendRunner
{
public:
    struct State {
        int nextIndex = 0;
        int totalPairs = 0;
        bool complete = false;
        qint64 sourceSize = 0;
    };

    static State loadState(const QString &tripFolderName);
    static bool saveState(const QString &tripFolderName, const State &state);
    static bool isMarkedDone(const QString &tripFolderName);
    static bool markDone(const QString &tripFolderName);
    static QStringList listPendingTrips();
};

#endif // ODRUNNER_H
