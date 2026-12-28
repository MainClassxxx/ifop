#ifndef RKNNINFERSERVICE_H
#define RKNNINFERSERVICE_H

#include "rknnyolodetector.h"
#include "types.h"
#include <QImage>
#include <QObject>
#include <QString>
#include <QVector>

/** RKNN 推理服务：每路推理线程独占一份，loadModel 在该线程调用 rknn_init（不绑定 NPU 核心）。 */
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

#endif // RKNNINFERSERVICE_H
