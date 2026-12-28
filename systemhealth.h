#ifndef SYSTEMHEALTH_H
#define SYSTEMHEALTH_H

#include "types.h"
#include <QtGlobal>

/**
 * 运行状态快照：各线程只写自己的标志，CAN TX 线程读取后组 18F72487。
 * 无互斥锁，全部 atomic。
 */
namespace SystemHealth {

struct Flags {
    bool canTxOpen = false;
    bool canRxOpen = false;
    bool canLinkUp = false;
    bool rs485Open = false;
    bool camFrontOpen = false;
    bool camRearOpen = false;

    bool allOk() const;
    quint8 byte0() const;
    quint8 faultCode() const;
};

void markProcessStart();
quint16 uptimeSeconds();

void setCanTxOpen(bool open);
void setCanRxOpen(bool open);
void setCanLinkUp(bool up);
void setRs485Open(bool open);
void setCameraOpen(CameraRole role, bool open);

Flags snapshot();

} // namespace SystemHealth

#endif // SYSTEMHEALTH_H
