#ifndef RKNNSERVICE_H
#define RKNNSERVICE_H

#include "detecttypes.h"

#include <QImage>
#include <QObject>
#include <QString>
#include <QVector>

class RknnYoloDetector;

/** letterbox 后的 NPU 输入（可在预处理线程池中生成） */
struct RknnPreparedInput
{
    QByteArray rgbNhwc;
    float scale = 1.f;
    int padX = 0;
    int padY = 0;
};

/** RKNN 推理服务：在推理线程同步执行 prepareInput + runInference。 */
class RknnInferenceService : public QObject
{
    Q_OBJECT
public:
    explicit RknnInferenceService(QObject *parent = nullptr);
    ~RknnInferenceService() override;

    static void logRuntimeEnvironment();

public slots:
    bool loadModel(const QString &modelPath);
    QVector<Detection> detect(QImage image, float confThres = 0.25f, float iouThres = 0.45f);

signals:
    void loadFinished(bool ok, const QString &error);

private:
    RknnYoloDetector *m_rknnDetector = nullptr;
};

#endif // RKNNSERVICE_H
