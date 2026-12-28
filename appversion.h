#ifndef APPVERSION_H
#define APPVERSION_H

#include <QString>

#ifndef APP_VERSION_STRING
#define APP_VERSION_STRING "2.2.0"
#endif

namespace AppVersion {

inline QString string()
{
    return QStringLiteral(APP_VERSION_STRING);
}

inline QString windowTitle()
{
    return QStringLiteral("ifop_module 客流监测 v") + string();
}

} // namespace AppVersion

#endif // APPVERSION_H
