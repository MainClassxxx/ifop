#ifndef LOGTHREAD_H
#define LOGTHREAD_H

#include "applogger.h"
#include <QObject>
#include <QString>
#include <QThread>

class LogWorker : public QObject
{
    Q_OBJECT
public slots:
    void appendApp(const QString &line);
    void appendCanRx(const QString &line);
    void appendCanTx(const QString &line);
    void appendRs485Rx(const QString &line);
private:
    void appendChannel(const QString &channel, const QString &line);
};

/** 四通道异步日志门面；所有文件 IO 均在专用线程。 */
class LogThread : public QObject
{
    Q_OBJECT
public:
    static LogThread *instance();
    explicit LogThread(QObject *parent = nullptr);
    ~LogThread() override;
    void start();
    void stop();
public slots:
    void appendApp(const QString &line);
    void appendCanRx(const QString &line);
    void appendCanTx(const QString &line);
    void appendRs485Rx(const QString &line);
private:
    QThread m_thread;
    LogWorker *m_worker = nullptr;
};

#endif // LOGTHREAD_H
