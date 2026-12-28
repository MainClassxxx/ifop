#include "runled.h"

#include <QCoreApplication>
#include <QTimer>

#include <atomic>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>

namespace {

constexpr const char *kRunLedPath = "/sys/class/leds/run-led/brightness";
constexpr int kBlinkIntervalMs = 500;

std::atomic_bool g_handlersInstalled{false};

void writeLedRaw(bool on)
{
    const int fd = ::open(kRunLedPath, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return;
    }
    const char v = on ? '1' : '0';
    // 忽略短写/失败：指示灯失败不应影响业务
    (void)::write(fd, &v, 1);
    ::close(fd);
}

void crashSignalHandler(int sig)
{
    writeLedRaw(false);
    ::signal(sig, SIG_DFL);
    ::raise(sig);
}

void installCrashHandlers()
{
    bool expected = false;
    if (!g_handlersInstalled.compare_exchange_strong(expected, true)) {
        return;
    }
    // 常见退出/崩溃信号：尽量灭灯（SIGKILL 无法捕获）
    std::signal(SIGINT, crashSignalHandler);
    std::signal(SIGTERM, crashSignalHandler);
    std::signal(SIGSEGV, crashSignalHandler);
    std::signal(SIGABRT, crashSignalHandler);
    std::signal(SIGBUS, crashSignalHandler);
    std::signal(SIGFPE, crashSignalHandler);
    std::signal(SIGILL, crashSignalHandler);
}

} // namespace

RunLed *RunLed::s_instance = nullptr;

RunLed *RunLed::instance()
{
    return s_instance;
}

void RunLed::install(QObject *app)
{
    if (!app) {
        return;
    }
    if (!s_instance) {
        s_instance = new RunLed(app);
    }
    installCrashHandlers();
    if (auto *core = QCoreApplication::instance()) {
        QObject::connect(core, &QCoreApplication::aboutToQuit, s_instance, &RunLed::setOff,
                         Qt::DirectConnection);
    }
    s_instance->setSolidOn();
}

bool RunLed::writeBrightness(bool on)
{
    const int fd = ::open(kRunLedPath, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    const char v = on ? '1' : '0';
    const ssize_t n = ::write(fd, &v, 1);
    ::close(fd);
    return n == 1;
}

void RunLed::forceOff()
{
    writeLedRaw(false);
}

RunLed::RunLed(QObject *parent)
    : QObject(parent)
{
    m_timer = new QTimer(this);
    m_timer->setInterval(kBlinkIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &RunLed::onBlinkTick);
}

void RunLed::applySolid(bool on)
{
    m_mode = on ? Mode::SolidOn : Mode::Off;
    if (m_timer) {
        m_timer->stop();
    }
    m_blinkLit = on;
    writeBrightness(on);
}

void RunLed::setSolidOn()
{
    applySolid(true);
}

void RunLed::setOff()
{
    applySolid(false);
}

void RunLed::setBlink()
{
    if (m_mode == Mode::Blink) {
        return;
    }
    m_mode = Mode::Blink;
    // 先灭再闪：闪退时更易停在灭态
    m_blinkLit = false;
    writeBrightness(false);
    if (m_timer) {
        m_timer->start();
    }
}

void RunLed::onBlinkTick()
{
    if (m_mode != Mode::Blink) {
        return;
    }
    m_blinkLit = !m_blinkLit;
    writeBrightness(m_blinkLit);
}
