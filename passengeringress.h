#ifndef PASSENGERINGRESS_H
#define PASSENGERINGRESS_H

#include "rs485protocol.h"

#include <QByteArray>
#include <QObject>

class CanManager;
class Rs485Receiver;
class PassengerVehicleStateMachine;

class PassengerCanIngress : public QObject
{
    Q_OBJECT
public:
    explicit PassengerCanIngress(CanManager *can, PassengerVehicleStateMachine *stateMachine,
                                 QObject *parent = nullptr);
    void attach();
signals:
    void logMessage(const QString &msg);
private slots:
    void onCanFrame(quint32 canId, QByteArray payload, bool extended);
private:
    CanManager *m_can = nullptr;
    PassengerVehicleStateMachine *m_state = nullptr;
};

class PassengerRs485Ingress : public QObject
{
    Q_OBJECT
public:
    explicit PassengerRs485Ingress(Rs485Receiver *rs485,
                                   PassengerVehicleStateMachine *stateMachine,
                                   QObject *parent = nullptr);
    void attach();
signals:
    void logMessage(const QString &msg);
private slots:
    void onRawData(const QByteArray &data);
    void onBastongStation(const Rs485ParsedStationInfo &info);
private:
    Rs485Receiver *m_rs485 = nullptr;
    PassengerVehicleStateMachine *m_state = nullptr;
};

#endif // PASSENGERINGRESS_H
