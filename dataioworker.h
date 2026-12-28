#ifndef DATAIOWORKER_H
#define DATAIOWORKER_H

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QQueue>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QtGlobal>
#include <atomic>

/** 专用 IO 线程：日志追加、截图保存、目录创建、过期清理、总客流持久化。 */
class DataIoWorker : public QObject
{
    Q_OBJECT
public:
    static DataIoWorker *instance();

    void start();
    void stop();

    /** 只保留最新一张待存截图（覆盖写，无 FIFO 队列）。 */
    bool scheduleJpegSave(const QString &path, const QImage &image, int quality = 90);

public slots:
    void appendTextLine(const QString &filePath, const QString &line);
    /** 覆盖写入文本文件（用于 config.yaml 等） */
    void writeTextFile(const QString &filePath, const QString &content);
    void ensureDirectory(const QString &path);
    void ensureTripSummaryHeader(const QString &filePath, const QString &headerLine);
    void saveJpegImage(const QString &path, const QImage &image, int quality);
    void flushPendingJpegSave();
    void purgeExpiredData(int retentionDays);
    int readTotalPassengers();
    void writeTotalPassengers(int value);
    int readTuohuaTripDirection();
    void writeTuohuaTripDirection(quint8 sxx);

private:
    explicit DataIoWorker(QObject *parent = nullptr);
    ~DataIoWorker() override;

    static void purgeFilesInDir(const QString &dirPath, int retentionDays,
                                const QStringList &namePrefixes);
    static void purgeSessionDirs(int retentionDays);

    QThread m_thread;
    bool m_started = false;
    struct PendingJpeg {
        QString path;
        QImage image;
        int quality = 90;
    };
    QMutex m_jpegMutex;
    QQueue<PendingJpeg> m_pendingJpegs;
    std::atomic_bool m_jpegFlushPosted{false};
    static constexpr int kMaxPendingJpegs = 32;
};

#endif // DATAIOWORKER_H
