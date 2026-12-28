#ifndef APPLOGGER_H
#define APPLOGGER_H

#include <QObject>
#include <QString>

/** 捕获 qDebug/qWarning 等，写入 data/logs/app.log 并推送到 Web */
class AppLogger : public QObject
{
    Q_OBJECT
public:
    static AppLogger *instance();
    static void install();

    /** 写入缓冲与 app.log（Release 下 qDebug 可能被裁掉，请用此接口） */
    static void info(const QString &msg);
    static void warn(const QString &msg);

    void append(const QString &line);
    QString uiBufferText() const;

signals:
    void lineAppended(const QString &line);

public slots:
    void clearUiBuffer();
    /** 跨线程日志入队后由 Qt 事件循环调用 */
    void appendFromHandler(const QString &line);

private:
    explicit AppLogger(QObject *parent = nullptr);
    static void messageHandler(QtMsgType type, const QMessageLogContext &context,
                               const QString &msg);

    static AppLogger *s_instance;
    QString m_uiBuffer;
    static constexpr int kMaxUiLines = 3000;
};

#endif // APPLOGGER_H
