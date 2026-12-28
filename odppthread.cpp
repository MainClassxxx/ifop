#include "odppthread.h"
#include "odrunner.h"
#include "apppaths.h"
#include <QDebug>
#include <QMetaObject>

OdPpScanWorker::OdPpScanWorker(QObject *parent)
    : QObject(parent)
{
}

void OdPpScanWorker::requestCancel()
{
    m_cancel.store(true, std::memory_order_release);
}

void OdPpScanWorker::scanPendingTrips()
{
    m_cancel.store(false, std::memory_order_release);
    const QString skip = OdPpRunner::latestActiveTripFolderName();
    QStringList lines;
    QStringList odSuccessFolders;
    const int count =
        OdPpRunner::processPendingTrips(&lines, &odSuccessFolders, skip, &m_cancel);
    emit scanFinished(skip, lines, count, odSuccessFolders);
}

OdPpThread::OdPpThread(QObject *parent)
    : QObject(parent)
{
}

OdPpThread::~OdPpThread()
{
    stop();
}

void OdPpThread::start()
{
    if (m_worker) return;
    m_worker = new OdPpScanWorker;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &OdPpScanWorker::scanFinished, this, &OdPpThread::scanFinished,
            Qt::QueuedConnection);
    m_thread.setObjectName(QStringLiteral("OdPpThread"));
    m_thread.start();
}

void OdPpThread::scan()
{
    if (m_worker && m_thread.isRunning()) {
        QMetaObject::invokeMethod(m_worker, "scanPendingTrips", Qt::QueuedConnection);
    }
}

void OdPpThread::stop(int timeoutMs)
{
    if (!m_worker) return;
    m_worker->requestCancel();
    m_thread.quit();
    if (!m_thread.wait(timeoutMs)) {
        qWarning() << "[od_pp] 线程未在限定时间内退出";
        m_thread.terminate(); // 仅进程退出兜底；正常取消会在 250 ms 轮询内完成
        m_thread.wait(1000);
    }
    m_worker = nullptr;
}
