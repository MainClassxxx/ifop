#include "systemhealth.h"

#include <QDateTime>
#include <atomic>

namespace SystemHealth {
namespace {

std::atomic<bool> g_canTxOpen{false};
std::atomic<bool> g_canRxOpen{false};
std::atomic<bool> g_canLinkUp{false};
std::atomic<bool> g_rs485Open{false};
std::atomic<bool> g_camFrontOpen{false};
std::atomic<bool> g_camRearOpen{false};
std::atomic<qint64> g_processStartMs{0};

} // namespace

bool Flags::allOk() const
{
    return canTxOpen && canLinkUp && rs485Open && camFrontOpen && camRearOpen;
}

quint8 Flags::byte0() const
{
    quint8 value = 0;
    if (canTxOpen) {
        value |= 1u << 0;
    }
    if (canRxOpen) {
        value |= 1u << 1;
    }
    if (canLinkUp) {
        value |= 1u << 2;
    }
    if (rs485Open) {
        value |= 1u << 3;
    }
    if (camFrontOpen) {
        value |= 1u << 4;
    }
    if (camRearOpen) {
        value |= 1u << 5;
    }
    value |= 1u << 6; // APP_ALIVE：能组到这一帧即视为进程仍在跑
    if (allOk()) {
        value |= 1u << 7;
    }
    return value;
}

quint8 Flags::faultCode() const
{
    if (allOk()) {
        return 0;
    }
    if (!canTxOpen || !canLinkUp) {
        return 1;
    }
    if (!rs485Open) {
        return 2;
    }
    if (!camFrontOpen) {
        return 3;
    }
    if (!camRearOpen) {
        return 4;
    }
    if (!canRxOpen) {
        return 5;
    }
    return 0;
}

void markProcessStart()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qint64 expected = 0;
    g_processStartMs.compare_exchange_strong(expected, now);
}

quint16 uptimeSeconds()
{
    const qint64 start = g_processStartMs.load(std::memory_order_relaxed);
    if (start <= 0) {
        return 0;
    }
    const qint64 elapsed = (QDateTime::currentMSecsSinceEpoch() - start) / 1000;
    if (elapsed <= 0) {
        return 0;
    }
    if (elapsed >= 0xFFFF) {
        return 0xFFFF;
    }
    return static_cast<quint16>(elapsed);
}

void setCanTxOpen(bool open)
{
    g_canTxOpen.store(open, std::memory_order_relaxed);
}

void setCanRxOpen(bool open)
{
    g_canRxOpen.store(open, std::memory_order_relaxed);
}

void setCanLinkUp(bool up)
{
    g_canLinkUp.store(up, std::memory_order_relaxed);
}

void setRs485Open(bool open)
{
    g_rs485Open.store(open, std::memory_order_relaxed);
}

void setCameraOpen(CameraRole role, bool open)
{
    if (role == CameraRole::Front) {
        g_camFrontOpen.store(open, std::memory_order_relaxed);
    } else {
        g_camRearOpen.store(open, std::memory_order_relaxed);
    }
}

Flags snapshot()
{
    Flags flags;
    flags.canTxOpen = g_canTxOpen.load(std::memory_order_relaxed);
    flags.canRxOpen = g_canRxOpen.load(std::memory_order_relaxed);
    flags.canLinkUp = g_canLinkUp.load(std::memory_order_relaxed);
    flags.rs485Open = g_rs485Open.load(std::memory_order_relaxed);
    flags.camFrontOpen = g_camFrontOpen.load(std::memory_order_relaxed);
    flags.camRearOpen = g_camRearOpen.load(std::memory_order_relaxed);
    return flags;
}

} // namespace SystemHealth
