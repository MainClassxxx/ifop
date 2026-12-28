#include "yamlparam.h"
#include <QFile>
#include <QTextStream>

namespace {

QString stripComment(const QString &line)
{
    int hash = -1;
    bool inQuote = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            inQuote = !inQuote;
        } else if (c == QLatin1Char('#') && !inQuote) {
            hash = i;
            break;
        }
    }
    return (hash >= 0 ? line.left(hash) : line).trimmed();
}

int indentOf(const QString &raw)
{
    int n = 0;
    for (const QChar c : raw) {
        if (c == QLatin1Char(' ')) {
            ++n;
        } else if (c == QLatin1Char('\t')) {
            n += 2;
        } else {
            break;
        }
    }
    return n;
}

QVariant parseScalar(const QString &raw)
{
    const QString s = raw.trimmed();
    if (s.isEmpty()) {
        return QVariant();
    }
    if ((s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"')))
        || (s.startsWith(QLatin1Char('\'')) && s.endsWith(QLatin1Char('\'')))) {
        return s.mid(1, s.size() - 2);
    }
    if (s == QLatin1String("true") || s == QLatin1String("True")) {
        return true;
    }
    if (s == QLatin1String("false") || s == QLatin1String("False")) {
        return false;
    }
    bool ok = false;
    const int iv = s.toInt(&ok);
    if (ok) {
        return iv;
    }
    const double dv = s.toDouble(&ok);
    if (ok) {
        return dv;
    }
    return s;
}

QString keyPath(const QStringList &stack, const QString &key)
{
    QStringList parts = stack;
    parts.append(key);
    return parts.join(QLatin1Char('.'));
}

} // namespace

namespace YamlParam {

bool loadFlat(const QString &path, QMap<QString, QVariant> *out, QString *errorOut)
{
    if (!out) {
        return false;
    }
    out->clear();

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法打开 YAML: %1").arg(path);
        }
        return false;
    }

    QStringList stack;
    QList<int> indents;
    indents.append(-1);

    QTextStream stream(&file);
    while (!stream.atEnd()) {
        const QString raw = stream.readLine();
        const QString line = stripComment(raw);
        if (line.isEmpty()) {
            continue;
        }
        const int indent = indentOf(raw);
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            continue;
        }
        const QString key = line.left(colon).trimmed();
        const QString valuePart = line.mid(colon + 1).trimmed();

        while (indents.size() > 1 && indent <= indents.last()) {
            indents.removeLast();
            if (!stack.isEmpty()) {
                stack.removeLast();
            }
        }

        if (valuePart.isEmpty()) {
            stack.append(key);
            indents.append(indent);
            continue;
        }

        out->insert(keyPath(stack, key), parseScalar(valuePart));
    }
    return !out->isEmpty();
}

QString stringVal(const QMap<QString, QVariant> &flat, const QString &key,
                  const QString &defaultValue)
{
    const auto it = flat.constFind(key);
    return it == flat.constEnd() ? defaultValue : it.value().toString();
}

int intVal(const QMap<QString, QVariant> &flat, const QString &key, int defaultValue)
{
    const auto it = flat.constFind(key);
    return it == flat.constEnd() ? defaultValue : it.value().toInt();
}

bool boolVal(const QMap<QString, QVariant> &flat, const QString &key, bool defaultValue)
{
    const auto it = flat.constFind(key);
    return it == flat.constEnd() ? defaultValue : it.value().toBool();
}

double doubleVal(const QMap<QString, QVariant> &flat, const QString &key, double defaultValue)
{
    const auto it = flat.constFind(key);
    return it == flat.constEnd() ? defaultValue : it.value().toDouble();
}

float floatVal(const QMap<QString, QVariant> &flat, const QString &key, float defaultValue)
{
    return static_cast<float>(doubleVal(flat, key, static_cast<double>(defaultValue)));
}

} // namespace YamlParam

