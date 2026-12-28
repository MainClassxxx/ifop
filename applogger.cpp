#include "applogger.h"
#include "appconfig.h"
#include "apppaths.h"
#include "appversion.h"
#include "logthread.h"
#include "vehiclegobals.h"
#include <QDateTime>
#include <QMutex>
#include <QMutexLocker>
#include <QMetaObject>
#include <QThread>
#include <QtGlobal>

AppLogger *AppLogger::s_instance = nullptr;

namespace {

QMutex g_logMutex;

QString levelTag(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return QStringLiteral("DBG");
    case QtInfoMsg:
        return QStringLiteral("INF");
    case QtWarningMsg:
        return QStringLiteral("WRN");
    case QtCriticalMsg:
        return QStringLiteral("CRT");
    case QtFatalMsg:
        return QStringLiteral("FTL");
    }
    return QStringLiteral("LOG");
}

void dispatchToLogger(AppLogger *logger, const QString &line)
{
    if (!logger) {
        return;
    }
    if (QThread::currentThread() == logger->thread()) {
        logger->append(line);
        return;
    }
    QMetaObject::invokeMethod(logger, "appendFromHandler", Qt::QueuedConnection,
                              Q_ARG(QString, line));
}

} // namespace

AppLogger::AppLogger(QObject *parent)
    : QObject(parent)
{
}

AppLogger *AppLogger::instance()
{
    return s_instance;
}

void AppLogger::info(const QString &msg)
{
    messageHandler(QtInfoMsg, QMessageLogContext(), msg);
}

void AppLogger::warn(const QString &msg)
{
    messageHandler(QtWarningMsg, QMessageLogContext(), msg);
}

QString AppLogger::uiBufferText() const
{
    return m_uiBuffer;
}

void AppLogger::install()
{
    LogThread::instance();
    if (!s_instance) {
        s_instance = new AppLogger;
    }
    qInstallMessageHandler(AppLogger::messageHandler);
    info(QStringLiteral("[App] 程序启动 v%1  data=%2")
             .arg(AppVersion::string(), AppPaths::dataRoot()));
}

void AppLogger::messageHandler(QtMsgType type, const QMessageLogContext &context,
                               const QString &msg)
{
    Q_UNUSED(context);

    if (type == QtFatalMsg) {
        fprintf(stderr, "[FTL] %s\n", qPrintable(msg));
        fflush(stderr);
        abort();
    }

    if (!AppConfig::instance().logAppEnabled()) {
        return;
    }

    const QDateTime canNow = VehicleGlobals::canDateTime();
    const QString line =
        QStringLiteral("[%1][%2] %3")
            .arg(canNow.isValid() ? canNow.toString(QStringLiteral("yyyy-MM-dd hh:mm:ss"))
                                  : QStringLiteral("----no-can-time----"),
                 levelTag(type),
                 msg);

    QMutexLocker lock(&g_logMutex);
    if (s_instance) {
        LogThread::instance()->appendApp(line);
        dispatchToLogger(s_instance, line);
    }
}

void AppLogger::appendFromHandler(const QString &line)
{
    append(line);
}

namespace {

int nthNewlineIndex(const QString &text, int n)
{
    if (n <= 0) {
        return -1;
    }
    int count = 0;
    for (int i = 0; i < text.size(); ++i) {
        if (text.at(i) == QLatin1Char('\n') && ++count == n) {
            return i;
        }
    }
    return -1;
}

} // namespace

void AppLogger::append(const QString &line)
{
    m_uiBuffer.append(line);
    m_uiBuffer.append(QLatin1Char('\n'));

    int lineCount = 0;
    for (int i = 0; i < m_uiBuffer.size(); ++i) {
        if (m_uiBuffer.at(i) == QLatin1Char('\n')) {
            ++lineCount;
        }
    }
    if (lineCount > kMaxUiLines) {
        const int cut = nthNewlineIndex(m_uiBuffer, lineCount - kMaxUiLines);
        if (cut >= 0) {
            m_uiBuffer = m_uiBuffer.mid(cut + 1);
        }
    }

    emit lineAppended(line);
}

void AppLogger::clearUiBuffer()
{
    m_uiBuffer.clear();
}
