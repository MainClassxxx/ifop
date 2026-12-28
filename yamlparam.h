#ifndef YAMLPARAM_H
#define YAMLPARAM_H

#include <QMap>
#include <QString>
#include <QVariant>

/** 轻量 YAML 扁平解析（与 dms_module 相同 indent 栈算法，支持 section.key 点路径） */
namespace YamlParam {

bool loadFlat(const QString &path, QMap<QString, QVariant> *out, QString *errorOut = nullptr);

QString stringVal(const QMap<QString, QVariant> &flat, const QString &key,
                  const QString &defaultValue = QString());
int intVal(const QMap<QString, QVariant> &flat, const QString &key, int defaultValue);
bool boolVal(const QMap<QString, QVariant> &flat, const QString &key, bool defaultValue);
double doubleVal(const QMap<QString, QVariant> &flat, const QString &key, double defaultValue);
float floatVal(const QMap<QString, QVariant> &flat, const QString &key, float defaultValue);

} // namespace YamlParam

#endif // YAMLPARAM_H
