#include "visionstatesnapshot.h"
#include <atomic>
#include <memory>

VisionStateSnapshot::CaptureContext VisionStateSnapshot::captureContext() const
{
    const auto snap = std::atomic_load_explicit(&m_published, std::memory_order_acquire);
    return snap ? snap->capture : CaptureContext{};
}

bool VisionStateSnapshot::inferSessionActive(CameraRole role) const
{
    const auto snap = std::atomic_load_explicit(&m_published, std::memory_order_acquire);
    if (!snap) {
        return false;
    }
    return role == CameraRole::Front ? snap->frontSession : snap->rearSession;
}

void VisionStateSnapshot::publish(const CaptureContext &ctx, bool frontSession, bool rearSession)
{
    auto next = std::make_shared<Snapshot>();
    next->capture = ctx;
    next->frontSession = frontSession;
    next->rearSession = rearSession;
    std::atomic_store_explicit(
        &m_published, std::shared_ptr<const Snapshot>(std::move(next)), std::memory_order_release);
}
