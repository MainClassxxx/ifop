#include "vehiclelogicthread.h"
#include "passengervehiclestatemachine.h"
#include <QMetaObject>

VehicleLogicThread::VehicleLogicThread(QObject *parent)
    : QObject(parent)
{
}

VehicleLogicThread::~VehicleLogicThread()
{
    stop();
}

PassengerVehicleStateMachine *VehicleLogicThread::stateMachine() const
{
    return m_worker ? m_worker->stateMachine() : nullptr;
}

void VehicleLogicThread::start()
{
    if (m_running) {
        return;
    }

    m_worker = new VehicleLogicWorker();
    m_worker->moveToThread(&m_thread);

    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);

    connect(m_worker, &VehicleLogicWorker::ready, this, [this]() {
        m_ready = true;
        emit ready();
    }, Qt::QueuedConnection);

    m_running = true;
    connect(&m_thread, &QThread::started, m_worker, &VehicleLogicWorker::setup,
            Qt::DirectConnection);
    m_thread.start();
}

void VehicleLogicThread::stop()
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

void VehicleLogicWorker::setup()
{
    m_state = new PassengerVehicleStateMachine();
    m_state->loadTotalPassengersFromFile();
    m_state->refreshVisionSnapshot();
    emit ready();
}

void VehicleLogicWorker::shutdown()
{
    delete m_state;
    m_state = nullptr;
}
