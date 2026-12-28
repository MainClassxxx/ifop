#ifndef RUNLED_H
#define RUNLED_H

#include <QObject>

class QTimer;

/**
 * run-led 运行指示：启动常亮 → 正常运行闪烁 → 退出/闪退尽量灭。
 * 不单独开线程：写 sysfs 极快；挂在主事件循环上，主循环卡死时停闪更合理。
 */
class RunLed : public QObject
{
    Q_OBJECT
public:
    static RunLed *instance();
    /** 安装到 QCoreApplication：启动常亮、aboutToQuit 灭灯、崩溃信号灭灯 */
    static void install(QObject *app);

    static bool writeBrightness(bool on);
    /** 仅 POSIX write，可供信号处理器调用 */
    static void forceOff();

public slots:
    void setSolidOn();
    void setBlink();
    void setOff();

private:
    explicit RunLed(QObject *parent = nullptr);
    void applySolid(bool on);
    void onBlinkTick();

    QTimer *m_timer = nullptr;
    bool m_blinkLit = false;
    enum class Mode { Off, SolidOn, Blink };
    Mode m_mode = Mode::Off;

    static RunLed *s_instance;
};

#endif // RUNLED_H
