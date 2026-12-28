#include "appmain.h"
#include "applogger.h"
#include "apppaths.h"
#include "appversion.h"
#include "dataioworker.h"
#include "runled.h"
#include "systemhealth.h"
#include "types.h"
#include <QGuiApplication>
#include <QMetaType>
#include <QTimer>
#include <cstdio>

namespace {

void bootStage(const char *msg)
{
    fprintf(stderr, "[Boot] %s\n", msg);
    fflush(stderr);
}

void configureOffscreenPlatform()
{
    if (qgetenv("QT_QPA_PLATFORM").isEmpty()) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    qputenv("QT_XCB_GL_INTEGRATION", "none");
}

} // namespace

int main(int argc, char *argv[])
{
    configureOffscreenPlatform();
    bootStage("无桌面模式（仅 Web 推流）");

    qRegisterMetaType<QVector<Detection>>("QVector<Detection>");
    qRegisterMetaType<QImage>("QImage");
    qRegisterMetaType<SharedFrame>("SharedFrame");
    qRegisterMetaType<CameraRole>("CameraRole");
    qRegisterMetaType<VehicleUiStatus>("VehicleUiStatus");

    bootStage("QGuiApplication 构造前");
    QGuiApplication a(argc, argv);
    a.setApplicationName(QStringLiteral("ifop_module"));
    a.setApplicationVersion(AppVersion::string());
    SystemHealth::markProcessStart();
    RunLed::install(&a);
    AppPaths::ensureLayout();
    DataIoWorker::instance()->start();
    bootStage("QGuiApplication 就绪");

    AppLogger::install();
    auto *backend = new m_main(&a);
    QObject::connect(backend, &m_main::ready, RunLed::instance(), &RunLed::setBlink);
    QObject::connect(backend, &m_main::ready, backend, &m_main::attachHeadless);
    // ready 可能在 connect 前已发出，补一次 attach（内部有防重）
    QTimer::singleShot(0, backend, [backend]() { backend->attachHeadless(); });

    bootStage("进入事件循环");
    return a.exec();
}
