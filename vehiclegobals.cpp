#include "vehiclegobals.h"

#include <QTime>

namespace VehicleGlobals {
CanLive g_can;
Rs485Live g_rs485;

QDateTime canDateTime()
{
    if (!g_can.timeKnown) {
        return QDateTime();
    }
    const int fullYear = g_can.year >= 100 ? g_can.year : 2000 + g_can.year;
    const QDate date(fullYear, g_can.month, g_can.day);
    const QTime clock(g_can.hour, g_can.minute, g_can.second);
    if (!date.isValid() || !clock.isValid()) {
        return QDateTime();
    }
    return QDateTime(date, clock);
}

QDate canDate()
{
    return canDateTime().date();
}

} // namespace VehicleGlobals
