#ifndef PASSENGERSTATIONREPORT_H
#define PASSENGERSTATIONREPORT_H

#include <QMetaType>
#include <QtGlobal>

/** 站点客流 CAN 汇总请求（状态机 → CAN 协议） */
struct PassengerStationReport {
    bool resetCounters = false;
    int frontUp = 0;
    int frontDown = 0;
    int rearUp = 0;
    int rearDown = 0;
    int totalNum = 0;
    quint8 sxx = 0;
    quint8 zdxh = 0;
    int foH = 0;
    int foM = 0;
    int foS = 0;
    int fcH = 0;
    int fcM = 0;
    int fcS = 0;
    int roH = 0;
    int roM = 0;
    int roS = 0;
    int rcH = 0;
    int rcM = 0;
    int rcS = 0;
    qint64 flowRecordId = 0;
};

Q_DECLARE_METATYPE(PassengerStationReport)

#endif // PASSENGERSTATIONREPORT_H
