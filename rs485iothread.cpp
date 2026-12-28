#include "rs485iothread.h"
#include "serialportmanager.h"
#include "rs485receiver.h"
#include "passengercaningress.h"
#include "passengervehiclestatemachine.h"
#include <QMetaObject>

Rs485IoThread::Rs485IoThread(PassengerVehicleStateMachine *stateMachine, QObject *parent)
    : QObject(parent)
    , m_stateMachine(stateMachine)
{
}

Rs485IoThread::~Rs485IoThread()
{
    stop();
}

Rs485Receiver *Rs485IoThread::receiver() const
{
    return m_worker ? m_worker->receiver() : nullptr;
}

void Rs485IoThread::start()
{
    if (m_running) {
        return;
    }

    m_worker = new Rs485IoWorker(m_stateMachine);
    m_worker->moveToThread(&m_thread);

    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &Rs485IoWorker::portOpened, this, &Rs485IoThread::portOpened);
    connect(m_worker, &Rs485IoWorker::logMessage, this, &Rs485IoThread::logMessage);

    connect(m_worker, &Rs485IoWorker::ready, this, [this]() {
        m_ready = true;
        emit ready();
    }, Qt::QueuedConnection);

    m_running = true;
    connect(&m_thread, &QThread::started, m_worker, &Rs485IoWorker::setup, Qt::DirectConnection);
    m_thread.start();
}

void Rs485IoThread::stop()
{
    if (!m_running) {
        return;
    }
    if (m_worker) {
        QMetaObject::invokeMethod(m_worker, "shutdown", Qt::QueuedConnection);
    }
    // wait() 仅在应用退出/析构 stop 路径使用。
    m_thread.quit();
    m_thread.wait(5000);
    m_worker = nullptr;
    m_running = false;
    m_ready = false;
}

void Rs485IoThread::openPort(const QString &device)
{
    if (!m_worker) {
        emit portOpened(false, QStringLiteral("RS485 worker 未就绪"));
        return;
    }
    QMetaObject::invokeMethod(m_worker, "openPort", Qt::QueuedConnection, Q_ARG(QString, device));
}

void Rs485IoThread::syncLinkMode()
{
    if (!m_worker) {
        return;
    }
    QMetaObject::invokeMethod(m_worker, "syncLinkMode", Qt::QueuedConnection);
}

Rs485IoWorker::Rs485IoWorker(PassengerVehicleStateMachine *stateMachine, QObject *parent)
    : QObject(parent)
    , m_stateMachine(stateMachine)
{
}

void Rs485IoWorker::setup()
{
    m_serial = new SerialPortManager();
    m_receiver = new Rs485Receiver(m_serial);
    m_ingress = new PassengerRs485Ingress(m_receiver, m_stateMachine, this);
    m_ingress->attach();

    connect(m_ingress, &PassengerRs485Ingress::logMessage, this, &Rs485IoWorker::logMessage);

    emit ready();
}

void Rs485IoWorker::shutdown()
{
    delete m_ingress;
    m_ingress = nullptr;
    if (m_serial) {
        m_serial->closePort();
    }
    delete m_receiver;
    m_receiver = nullptr;
    delete m_serial;
    m_serial = nullptr;
}

void Rs485IoWorker::openPort(const QString &device)
{
    if (!m_serial) {
        emit portOpened(false, QStringLiteral("SerialPortManager 未创建"));
        return;
    }
    const bool ok = m_serial->openRs485Port(device);
    if (ok && m_receiver) {
        m_receiver->syncLinkModeFromSerial();
    }
    const QString detail =
        ok ? device
           : (m_serial->getErrorString().isEmpty() ? QStringLiteral("打开失败")
                                                   : m_serial->getErrorString());
    emit portOpened(ok, detail);
}

void Rs485IoWorker::syncLinkMode()
{
    if (m_receiver) {
        m_receiver->syncLinkModeFromSerial();
    }
}
