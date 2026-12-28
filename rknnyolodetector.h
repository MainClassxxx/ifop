#ifndef RKNNYOLODETECTOR_H
#define RKNNYOLODETECTOR_H

#include "types.h"
#include <rknn_api.h>
#include <QByteArray>
#include <QImage>
#include <QMutex>
#include <QString>
#include <QVector>

/** letterbox 后的 NPU 输入（可在预处理线程池中生成） */
struct RknnPreparedInput
{
    QByteArray rgbNhwc;
    float scale = 1.f;
    int padX = 0;
    int padY = 0;
};

/** RV1126 RKNN 检测：YOLO11(六输出 DFL) / YOLOv5(三输出) / YOLOv8(单输出) */
class RknnYoloDetector
{
public:
    enum class YoloVariant { Unknown, V5, V8, V11 };

    RknnYoloDetector();
    ~RknnYoloDetector();

    bool load(const QString &modelPath);
    void release();
    bool isLoaded() const { return m_loaded; }
    QString lastError() const { return m_lastError; }

    /** CPU 预处理（无锁，供线程池并行；load/release 仅在推理线程调用） */
    RknnPreparedInput prepareInput(const QImage &rgbImage) const;
    /** NPU + 后处理（持锁，仅在推理线程执行） */
    QVector<Detection> runInference(const RknnPreparedInput &prep,
                                    const QImage &rgbImage,
                                    float confThres,
                                    float iouThres);

private:
    bool initModel(const QString &modelPath);
    QVector<Detection> postProcessV8(const float *data, int channels, int anchors,
                                     int imgW, int imgH, float conf, float iou);
    QVector<Detection> postProcessV5(const QVector<int8_t *> &outs,
                                     const QVector<rknn_tensor_attr> &attrs,
                                     int modelH, float conf, float iou);
    /** 与 RKNN 参考实现一致：want_float 输出 + HWC 张量解码 */
    QVector<Detection> postProcessV11Float(const QVector<rknn_output> &rknnOuts,
                                           const QVector<rknn_tensor_attr> &attrs,
                                           float conf, float iou);
    QImage letterbox(const QImage &src, int dstSize, float *scaleOut, int *padX, int *padY) const;

    rknn_context m_ctx = 0;
    unsigned char *m_modelMalloc = nullptr;
    int m_modelMallocSize = 0;
    QByteArray m_modelBuffer;
    bool m_loaded = false;
    int m_inW = 640;
    int m_inH = 640;
    rknn_tensor_format m_inFmt = RKNN_TENSOR_NHWC;
    rknn_tensor_type m_inType = RKNN_TENSOR_UINT8;
    int m_outCount = 0;
    YoloVariant m_variant = YoloVariant::Unknown;
    QVector<rknn_tensor_attr> m_outAttrs;
    QMutex m_mutex;
    QString m_lastError;
};

#endif // RKNNYOLODETECTOR_H
