#ifndef VEHICLELOGICTHREAD_H
#define VEHICLELOGICTHREAD_H

#include <QObject>
#include <QThread>

class PassengerVehicleStateMachine;

/** 整车状态机宿主线程（定时器归属）；CAN/RS485 入站 Direct 写各自全局字段。 */
class VehicleLogicWorker : public QObject
{
    Q_OBJECT
public:
    PassengerVehicleStateMachine *stateMachine() const { return m_state; }

public slots:
    void setup();
    void shutdown();

signals:
    void ready();

private:
    PassengerVehicleStateMachine *m_state = nullptr;
};

class VehicleLogicThread : public QObject
{
    Q_OBJECT
public:
    explicit VehicleLogicThread(QObject *parent = nullptr);
    ~VehicleLogicThread() override;

    void start();
    void stop();

    bool isReady() const { return m_ready; }
    PassengerVehicleStateMachine *stateMachine() const;

signals:
    void ready();

private:
    QThread m_thread;
    VehicleLogicWorker *m_worker = nullptr;
    bool m_running = false;
    bool m_ready = false;
};

#endif // VEHICLELOGICTHREAD_H
