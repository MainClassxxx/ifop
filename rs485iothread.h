#ifndef RS485IOTHREAD_H
#define RS485IOTHREAD_H

#include <QObject>
#include <QString>
#include <QThread>

class Rs485Receiver;
class PassengerRs485Ingress;
class PassengerVehicleStateMachine;
class SerialPortManager;

class Rs485IoWorker : public QObject
{
    Q_OBJECT
public:
    explicit Rs485IoWorker(PassengerVehicleStateMachine *stateMachine,
                           QObject *parent = nullptr);

    Rs485Receiver *receiver() const { return m_receiver; }

public slots:
    void setup();
    void shutdown();
    void openPort(const QString &device);
    void syncLinkMode();

signals:
    void ready();
    void logMessage(const QString &msg);
    void portOpened(bool ok, const QString &detail);

private:
    PassengerVehicleStateMachine *m_stateMachine = nullptr;
    SerialPortManager *m_serial = nullptr;
    Rs485Receiver *m_receiver = nullptr;
    PassengerRs485Ingress *m_ingress = nullptr;
};

/** RS485 专用线程门面：Worker moveToThread 后收发均在子线程。 */
class Rs485IoThread : public QObject
{
    Q_OBJECT
public:
    explicit Rs485IoThread(PassengerVehicleStateMachine *stateMachine, QObject *parent = nullptr);
    ~Rs485IoThread() override;

    void start();
    void stop();

    bool isReady() const { return m_ready; }
    Rs485Receiver *receiver() const;

public slots:
    void openPort(const QString &device);
    void syncLinkMode();

signals:
    void ready();
    void logMessage(const QString &msg);
    void portOpened(bool ok, const QString &detail);

private:
    PassengerVehicleStateMachine *m_stateMachine = nullptr;
    QThread m_thread;
    Rs485IoWorker *m_worker = nullptr;
    bool m_running = false;
    bool m_ready = false;
};

#endif // RS485IOTHREAD_H
