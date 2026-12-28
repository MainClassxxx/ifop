#ifndef ODPPTHREAD_H
#define ODPPTHREAD_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <atomic>

/** 专用 od_pp 扫描工作对象；仅在 OdPpScanThread 中执行，不持有 m_main。 */
class OdPpScanWorker : public QObject
{
    Q_OBJECT
public:
    explicit OdPpScanWorker(QObject *parent = nullptr);
    void requestCancel();

public slots:
    void scanPendingTrips();

signals:
    void scanFinished(const QString &skip, const QStringList &lines, int count,
                      const QStringList &odSuccessFolders);
private:
    std::atomic_bool m_cancel{false};
};

/** od_pp 专用线程门面；扫描与进程等待永不占用主线程。 */
class OdPpThread : public QObject
{
    Q_OBJECT
public:
    explicit OdPpThread(QObject *parent = nullptr);
    ~OdPpThread() override;
    void start();
    void scan();
    void stop(int timeoutMs = 5000);
    bool isRunning() const { return m_thread.isRunning(); }
signals:
    void scanFinished(const QString &skip, const QStringList &lines, int count,
                      const QStringList &odSuccessFolders);
private:
    QThread m_thread;
    OdPpScanWorker *m_worker = nullptr;
};

#endif // ODPPTHREAD_H
