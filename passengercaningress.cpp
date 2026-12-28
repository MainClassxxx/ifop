#include "passengercaningress.h"
#include "canmanager.h"
#include "passengercanprotocol.h"
#include "passengervehiclestatemachine.h"
#include "rs485receiver.h"

PassengerCanIngress::PassengerCanIngress(CanRxManager *can,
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
    connect(m_can, &CanRxManager::frameReceived, this, &PassengerCanIngress::onCanFrame,
            Qt::DirectConnection);
}

void PassengerCanIngress::onCanFrame(quint32 canId, QByteArray payload, bool extended)
{
    Q_UNUSED(extended);
    if (!m_state) {
        return;
    }

    // CAN RX 线程解析后直接写 VehicleGlobals::g_can（与 RS485 字段无重叠）
    switch (canId & 0x1FFFFFFFu) {
    case PassengerCanProtocol::kTimeId: {
        const auto time = PassengerCanProtocol::parseTBoxTime(payload);
        if (!time.valid) {
            return;
        }
        const int year = time.year >= 2000 ? time.year - 2000 : time.year;
        m_state->ingestCanClock(year, time.month, time.day, time.hour, time.minute, time.second,
                                PassengerCanProtocol::formatTBoxTime(time));
        return;
    }
    case PassengerCanProtocol::kTco1SpeedId: {
        double speedKmh = 0.0;
        if (!PassengerCanProtocol::parseTco1Speed(payload, &speedKmh)) {
            return;
        }
        m_state->ingestCanSpeed(speedKmh);
        return;
    }
    case PassengerCanProtocol::kIpkSwitchId: {
        bool left = false;
        bool right = false;
        if (!PassengerCanProtocol::parseIpkTurnSignals(payload, &left, &right)) {
            return;
        }
        m_state->ingestCanTurnSignals(left, right);
        return;
    }
    case PassengerCanProtocol::kDisplayGearId: {
        quint8 gearRaw = 0;
        if (!PassengerCanProtocol::parseDisplayGear(payload, &gearRaw)) {
            return;
        }
        m_state->ingestCanGear(gearRaw);
        return;
    }
    case PassengerCanProtocol::kDoorStateId: {
        const auto door = PassengerCanProtocol::parseDoorState(payload);
        if (!door.valid) {
            return;
        }
        m_state->ingestCanDoorStates(door.frontState == 1, door.rearState == 1);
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
    connect(m_rs485, &Rs485Receiver::bastongStationReceived, this,
            &PassengerRs485Ingress::onBastongStation, Qt::DirectConnection);
}

void PassengerRs485Ingress::onRawData(const QByteArray &data)
{
    Q_UNUSED(data);
}

void PassengerRs485Ingress::onBastongStation(const Rs485ParsedStationInfo &info)
{
    if (!m_state) {
        return;
    }
    // 收一帧解析一帧：RS485 线程直接写 g_rs485（与 CAN 字段不重叠），禁止 Queued 堆积/延迟
    m_state->onRs485Station(info);
}
