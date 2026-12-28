#include "countgeometryconfig.h"
#include "apppaths.h"
#include "yamlparam.h"

#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QTextStream>
#include <QtGlobal>

namespace {

CountRegionRect regionFromFlat(const QMap<QString, QVariant> &flat, const QString &prefix,
                               const CountRegionRect &fallback)
{
    CountRegionRect region = fallback;
    if (flat.contains(prefix + QStringLiteral(".x"))) {
        region.x = flat.value(prefix + QStringLiteral(".x")).toInt();
    }
    if (flat.contains(prefix + QStringLiteral(".y"))) {
        region.y = flat.value(prefix + QStringLiteral(".y")).toInt();
    }
    if (flat.contains(prefix + QStringLiteral(".w"))) {
        region.w = flat.value(prefix + QStringLiteral(".w")).toInt();
    }
    if (flat.contains(prefix + QStringLiteral(".h"))) {
        region.h = flat.value(prefix + QStringLiteral(".h")).toInt();
    }
    return region;
}

QString exampleYamlPath()
{
    return AppPaths::joinPath(AppPaths::paramDir(), QStringLiteral("count_geometry.yaml.example"));
}

QString settingsToYaml(const CountGeometrySettings &settings)
{
    return QStringLiteral(
               "# 检测框与计数线（Web/桌面调节后自动保存，重启生效）\n"
               "count_geometry:\n"
               "  ref_width: %1\n"
               "  ref_height: %2\n"
               "  region_pen_width: %3\n"
               "  front:\n"
               "    line_slot: %4\n"
               "    region:\n"
               "      x: %5\n"
               "      y: %6\n"
               "      w: %7\n"
               "      h: %8\n"
               "  rear:\n"
               "    line_slot: %9\n"
               "    region:\n"
               "      x: %10\n"
               "      y: %11\n"
               "      w: %12\n"
               "      h: %13\n"
               "  count_lines:\n"
               "    pen_width: %14\n")
        .arg(settings.refWidth)
        .arg(settings.refHeight)
        .arg(settings.regionPenWidth)
        .arg(settings.frontLineSlot)
        .arg(settings.frontRegion.x)
        .arg(settings.frontRegion.y)
        .arg(settings.frontRegion.w)
        .arg(settings.frontRegion.h)
        .arg(settings.rearLineSlot)
        .arg(settings.rearRegion.x)
        .arg(settings.rearRegion.y)
        .arg(settings.rearRegion.w)
        .arg(settings.rearRegion.h)
        .arg(settings.lines.penWidth);
}

bool writeYamlSettings(const QString &path, const CountGeometrySettings &settings)
{
    AppPaths::ensureDir(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        return false;
    }
    QTextStream stream(&file);
    stream << settingsToYaml(settings);
    return true;
}

CountGeometrySettings settingsFromFlat(const QMap<QString, QVariant> &flat)
{
    CountGeometrySettings next;
    next.applyDefaults();

    const QString root = QStringLiteral("count_geometry");
    if (flat.contains(root + QStringLiteral(".ref_width"))) {
        next.refWidth = flat.value(root + QStringLiteral(".ref_width")).toInt();
    }
    if (flat.contains(root + QStringLiteral(".ref_height"))) {
        next.refHeight = flat.value(root + QStringLiteral(".ref_height")).toInt();
    }
    if (flat.contains(root + QStringLiteral(".region_pen_width"))) {
        next.regionPenWidth = flat.value(root + QStringLiteral(".region_pen_width")).toInt();
    }
    next.frontRegion = regionFromFlat(flat, root + QStringLiteral(".front.region"),
                                      next.frontRegion);
    next.rearRegion =
        regionFromFlat(flat, root + QStringLiteral(".rear.region"), next.rearRegion);
    if (flat.contains(root + QStringLiteral(".front.line_slot"))) {
        next.frontLineSlot = flat.value(root + QStringLiteral(".front.line_slot")).toInt();
    }
    if (flat.contains(root + QStringLiteral(".rear.line_slot"))) {
        next.rearLineSlot = flat.value(root + QStringLiteral(".rear.line_slot")).toInt();
    }
    if (flat.contains(root + QStringLiteral(".count_lines.pen_width"))) {
        next.lines.penWidth =
            flat.value(root + QStringLiteral(".count_lines.pen_width")).toInt();
    }

    next.clamp();
    return next;
}

} // namespace

void CountGeometrySettings::applyDefaults()
{
    refWidth = 1280;
    refHeight = 720;
    frontRegion = CountRegionRect{265, 225, 750, 270};
    rearRegion = CountRegionRect{265, 220, 750, 280};
    lines = CountLinesConfig{};
    regionPenWidth = 3;
    frontLineSlot = 3;
    rearLineSlot = 3;
}

void CountGeometrySettings::clamp()
{
    refWidth = qBound(320, refWidth, 4096);
    refHeight = qBound(240, refHeight, 4096);

    auto clampRegion = [this](CountRegionRect *r) {
        r->w = qBound(40, r->w, refWidth);
        r->h = qBound(40, r->h, refHeight);
        r->x = qBound(0, r->x, qMax(0, refWidth - r->w));
        r->y = qBound(0, r->y, qMax(0, refHeight - r->h));
    };
    clampRegion(&frontRegion);
    clampRegion(&rearRegion);

    lines.penWidth = qBound(1, lines.penWidth, 20);
    regionPenWidth = qBound(1, regionPenWidth, 20);
    frontLineSlot = qBound(0, frontLineSlot, 6);
    rearLineSlot = qBound(0, rearLineSlot, 6);
}

CountGeometryConfig &CountGeometryConfig::instance()
{
    static CountGeometryConfig cfg;
    return cfg;
}

CountGeometryConfig::CountGeometryConfig()
{
    m_settings.applyDefaults();
}

QString CountGeometryConfig::configFilePath() const
{
    return AppPaths::countGeometryYamlPath();
}

bool CountGeometryConfig::loadFromYaml(const QString &path)
{
    QMap<QString, QVariant> flat;
    if (!YamlParam::loadFlat(path, &flat)) {
        return false;
    }
    m_settings = settingsFromFlat(flat);
    return true;
}

bool CountGeometryConfig::writeDefaultIfMissing() const
{
    const QString path = configFilePath();
    if (QFileInfo::exists(path)) {
        return false;
    }

    if (QFileInfo::exists(exampleYamlPath())) {
        return QFile::copy(exampleYamlPath(), path);
    }

    CountGeometrySettings defaults;
    defaults.applyDefaults();
    return writeYamlSettings(path, defaults);
}

void CountGeometryConfig::ensureReady()
{
    if (m_loaded) {
        return;
    }
    AppPaths::ensureDir(AppPaths::paramDir());
    writeDefaultIfMissing();
    load();
    m_loaded = true;
}

bool CountGeometryConfig::load()
{
    const QString path = configFilePath();
    if (loadFromYaml(path)) {
        return true;
    }

    m_settings.applyDefaults();
    return false;
}

bool CountGeometryConfig::save(QString *errorOut) const
{
    CountGeometrySettings copy = m_settings;
    copy.clamp();

    const QString path = configFilePath();
    if (!writeYamlSettings(path, copy)) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法写入 %1").arg(path);
        }
        return false;
    }
    return true;
}

bool CountGeometryConfig::save() const
{
    return save(nullptr);
}

bool CountGeometryConfig::update(const CountGeometrySettings &partial)
{
    CountGeometrySettings next = m_settings;
    next.refWidth = partial.refWidth;
    next.refHeight = partial.refHeight;
    next.frontRegion = partial.frontRegion;
    next.rearRegion = partial.rearRegion;
    next.lines = partial.lines;
    next.regionPenWidth = partial.regionPenWidth;
    next.frontLineSlot = partial.frontLineSlot;
    next.rearLineSlot = partial.rearLineSlot;
    next.clamp();
    m_settings = next;
    return save();
}

bool CountGeometryConfig::updateRole(CameraRole role, const CountRegionRect &region,
                                     int lineSlot, QString *errorOut)
{
    if (role == CameraRole::Front) {
        m_settings.frontRegion = region;
        m_settings.frontLineSlot = qBound(0, lineSlot, 6);
    } else {
        m_settings.rearRegion = region;
        m_settings.rearLineSlot = qBound(0, lineSlot, 6);
    }
    m_settings.clamp();
    return save(errorOut);
}
