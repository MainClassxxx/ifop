#include "logthread.h"
#include "appconfig.h"
#include "apppaths.h"
#include "vehiclegobals.h"
#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QMetaObject>
#include <QTextStream>
#include <QThread>

void LogWorker::appendChannel(const QString &channel, const QString &line)
{
    AppPaths::ensureDir(AppPaths::logsDir());
    QString path;
    if (channel == QStringLiteral("app")) {
        path = AppPaths::appLogFile();
    } else {
        const QDate canDay = VehicleGlobals::canDate();
        // 尚无 CAN 日期时写入 pending，避免落到系统时钟错误日期的文件名。
        const QString dayKey =
            canDay.isValid() ? canDay.toString(QStringLiteral("yyyyMMdd"))
                             : QStringLiteral("pending");
        path = AppPaths::joinPath(AppPaths::logsDir(),
                                  QStringLiteral("%1_%2.log").arg(channel, dayKey));
    }
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        QTextStream(&file) << line << '\n';
    }
}

void LogWorker::appendApp(const QString &line) { appendChannel(QStringLiteral("app"), line); }
void LogWorker::appendCanRx(const QString &line) { appendChannel(QStringLiteral("can_rx"), line); }
void LogWorker::appendCanTx(const QString &line) { appendChannel(QStringLiteral("can_tx"), line); }
void LogWorker::appendRs485Rx(const QString &line) { appendChannel(QStringLiteral("rs485_rx"), line); }

LogThread *LogThread::instance()
{
    static LogThread logger;
    logger.start();
    return &logger;
}

LogThread::LogThread(QObject *parent) : QObject(parent) {}
LogThread::~LogThread() { stop(); }
void LogThread::start()
{
    if (m_worker) return;
    m_worker = new LogWorker;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.setObjectName(QStringLiteral("LogThread"));
    m_thread.start();
}
void LogThread::stop()
{
    if (!m_worker) return;
    m_thread.quit();
    m_thread.wait(3000); // process-exit teardown only
    m_worker = nullptr;
}
void LogThread::appendApp(const QString &line)
{
    if (!AppConfig::instance().logAppEnabled()) {
        return;
    }
    if (m_worker) QMetaObject::invokeMethod(m_worker, "appendApp", Qt::QueuedConnection,
                                             Q_ARG(QString, line));
}
void LogThread::appendCanRx(const QString &line)
{
    if (!AppConfig::instance().logCanEnabled()) {
        return;
    }
    if (m_worker) QMetaObject::invokeMethod(m_worker, "appendCanRx", Qt::QueuedConnection,
                                             Q_ARG(QString, line));
}
void LogThread::appendCanTx(const QString &line)
{
    if (!AppConfig::instance().logCanEnabled()) {
        return;
    }
    if (m_worker) QMetaObject::invokeMethod(m_worker, "appendCanTx", Qt::QueuedConnection,
                                             Q_ARG(QString, line));
}
void LogThread::appendRs485Rx(const QString &line)
{
    if (!AppConfig::instance().logRs485Enabled()) {
        return;
    }
    if (m_worker) QMetaObject::invokeMethod(m_worker, "appendRs485Rx", Qt::QueuedConnection,
                                             Q_ARG(QString, line));
}
