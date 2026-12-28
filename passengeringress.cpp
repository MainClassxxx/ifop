#include "passengeringress.h"
#include "canmanager.h"
#include "passengercanprotocol.h"
#include "passengervehiclestatemachine.h"
#include "rs485receiver.h"
#include "trafficdatastore.h"

PassengerCanIngress::PassengerCanIngress(CanManager *can,
                                         PassengerVehicleStateMachine *stateMachine,
                                         QObject *parent)
    : QObject(parent)
    , m_can(can)
    , m_state(stateMachine)
{
}

void PassengerCanIngress::attach()
{
    if (!m_can || !m_state) {
        return;
    }
    connect(m_can, &CanManager::frameReceived, this, &PassengerCanIngress::onCanFrame,
            Qt::QueuedConnection);
}

void PassengerCanIngress::onCanFrame(quint32 canId, QByteArray payload, bool extended)
{
    Q_UNUSED(extended);
    if (!m_state) {
        return;
    }

    switch (canId) {
    case PassengerCanProtocol::kTimeId: {
        const auto time = PassengerCanProtocol::parseTBoxTime(payload);
        if (!time.valid) {
            return;
        }
        const int year = time.year >= 2000 ? time.year - 2000 : time.year;
        m_state->onVehicleClock(year, time.month, time.day, time.hour, time.minute, time.second,
                                PassengerCanProtocol::formatTBoxTime(time));
        return;
    }
    case PassengerCanProtocol::kTco1SpeedId: {
        double speedKmh = 0.0;
        if (!PassengerCanProtocol::parseTco1Speed(payload, &speedKmh)) {
            return;
        }
        bool changed = false;
        m_state->onVehicleSpeed(speedKmh, &changed);
        if (changed) {
            emit logMessage(QStringLiteral("[CAN] 车速 %.1f km/h").arg(speedKmh, 0, 'f', 1));
        }
        return;
    }
    case PassengerCanProtocol::kIpkSwitchId: {
        bool left = false;
        bool right = false;
        if (!PassengerCanProtocol::parseIpkTurnSignals(payload, &left, &right)) {
            return;
        }
        bool changed = false;
        m_state->onTurnSignals(left, right, &changed);
        if (changed) {
            emit logMessage(QStringLiteral("[CAN] 转向 左=%1 右=%2")
                                .arg(left ? QStringLiteral("开") : QStringLiteral("关"))
                                .arg(right ? QStringLiteral("开") : QStringLiteral("关")));
        }
        return;
    }
    case PassengerCanProtocol::kDisplayGearId: {
        quint8 gearRaw = 0;
        if (!PassengerCanProtocol::parseDisplayGear(payload, &gearRaw)) {
            return;
        }
        bool changed = false;
        m_state->onVehicleGear(gearRaw, &changed);
        if (changed) {
            emit logMessage(QStringLiteral("[CAN] 档位 %1")
                                .arg(PassengerCanProtocol::gearTextFromRaw(gearRaw)));
        }
        return;
    }
    case PassengerCanProtocol::kDoorStateId: {
        const auto door = PassengerCanProtocol::parseDoorState(payload);
        if (!door.valid) {
            return;
        }
        m_state->syncDoorStates(door.frontState == 1, door.rearState == 1);
        return;
    }
    default:
        break;
    }
}

PassengerRs485Ingress::PassengerRs485Ingress(Rs485Receiver *rs485,
                                             PassengerVehicleStateMachine *stateMachine,
                                             QObject *parent)
    : QObject(parent)
    , m_rs485(rs485)
    , m_state(stateMachine)
{
}

void PassengerRs485Ingress::attach()
{
    if (!m_rs485 || !m_state) {
        return;
    }
    connect(m_rs485, &Rs485Receiver::rawDataReceived, this, &PassengerRs485Ingress::onRawData,
            Qt::QueuedConnection);
    connect(m_rs485, &Rs485Receiver::bastongStationReceived, this,
            &PassengerRs485Ingress::onBastongStation, Qt::QueuedConnection);
}

void PassengerRs485Ingress::onRawData(const QByteArray &data)
{
    TrafficDataStore::instance()->appendRs485(data);
}

void PassengerRs485Ingress::onBastongStation(const Rs485ParsedStationInfo &info)
{
    if (!m_state) {
        return;
    }
    m_state->onRs485Station(info);
}
