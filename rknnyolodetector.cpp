#include "rknnyolodetector.h"
#include "applogger.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QMap>
#include <QMutex>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

#ifdef HAVE_OPENCV
#include <opencv2/imgproc.hpp>
#endif

namespace {

QString rknnLoadedLibraryPath()
{
    void *sym = dlsym(RTLD_DEFAULT, "rknn_init");
    if (!sym) {
        return QString();
    }
    Dl_info info{};
    if (dladdr(sym, &info) != 0 && info.dli_fname) {
        return QString::fromUtf8(info.dli_fname);
    }
    return QString();
}

bool readModelToMalloc(const QString &modelPath, unsigned char **outData, int *outSize,
                       QString *errorOut)
{
    QFile f(modelPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法打开 RKNN 模型: %1").arg(modelPath);
        }
        return false;
    }
    const qint64 fileSize = f.size();
    if (fileSize <= 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("RKNN 模型文件为空: %1").arg(modelPath);
        }
        return false;
    }
    auto *data = static_cast<unsigned char *>(std::malloc(static_cast<size_t>(fileSize)));
    if (!data) {
        if (errorOut) {
            *errorOut = QStringLiteral("RKNN 模型内存分配失败");
        }
        return false;
    }
    const qint64 readBytes = f.read(reinterpret_cast<char *>(data), fileSize);
    f.close();
    if (readBytes != fileSize) {
        std::free(data);
        if (errorOut) {
            *errorOut = QStringLiteral("RKNN 模型读取不完整");
        }
        return false;
    }
    *outData = data;
    *outSize = static_cast<int>(fileSize);
    return true;
}

void rknnLogInfo(const QString &msg)
{
    if (AppLogger::instance()) {
        AppLogger::info(msg);
    } else {
        qDebug().noquote() << msg;
    }
}

void rknnLogWarn(const QString &msg)
{
    if (AppLogger::instance()) {
        AppLogger::warn(msg);
    } else {
        qWarning().noquote() << msg;
    }
}

bool rknnDebugEveryFrame()
{
    return false;
}

bool shouldLogRknnOutput()
{
    // 六路输出逐张量日志先关闭，需要排查时把 rknnDebugEveryFrame() 改为 true。
    return rknnDebugEveryFrame();
}

QString tensorDimsStr(const rknn_tensor_attr &attr)
{
    QStringList parts;
    for (uint32_t i = 0; i < attr.n_dims; ++i) {
        parts << QString::number(attr.dims[i]);
    }
    return parts.join(QLatin1Char('x'));
}

void logTensorAttr(const char *role, const rknn_tensor_attr &attr)
{
    rknnLogInfo(
        QStringLiteral("[RKNN %1] #%2 name=%3 dims=%4 elems=%5 bytes=%6 fmt=%7 type=%8 qnt=%9 zp=%10 scale=%11")
            .arg(QString::fromLatin1(role))
            .arg(attr.index)
            .arg(QString::fromLatin1(attr.name))
            .arg(tensorDimsStr(attr))
            .arg(attr.n_elems)
            .arg(attr.size)
            .arg(attr.fmt)
            .arg(attr.type)
            .arg(attr.qnt_type)
            .arg(attr.zp)
            .arg(static_cast<double>(attr.scale), 0, 'g', 6));
}

void logInt8BufferStats(int outIndex, const int8_t *data, uint32_t elemCount)
{
    if (!shouldLogRknnOutput()) {
        return;
    }
    if (!data || elemCount == 0) {
        rknnLogWarn(QStringLiteral("[RKNN output] #%1 empty int8 buffer").arg(outIndex));
        return;
    }
    int minV = data[0];
    int maxV = data[0];
    qint64 sum = 0;
    for (uint32_t i = 0; i < elemCount; ++i) {
        minV = std::min(minV, static_cast<int>(data[i]));
        maxV = std::max(maxV, static_cast<int>(data[i]));
        sum += data[i];
    }
    const double mean = static_cast<double>(sum) / static_cast<double>(elemCount);
    rknnLogInfo(QStringLiteral("[RKNN output] #%1 int8 elems=%2 min=%3 max=%4 mean=%5")
                    .arg(outIndex)
                    .arg(elemCount)
                    .arg(minV)
                    .arg(maxV)
                    .arg(mean, 0, 'g', 6));
}

void logFloatBufferStats(int outIndex, const float *data, uint32_t elemCount)
{
    if (!shouldLogRknnOutput()) {
        return;
    }
    if (!data || elemCount == 0) {
        rknnLogWarn(QStringLiteral("[RKNN output] #%1 empty buffer").arg(outIndex));
        return;
    }
    float minV = data[0];
    float maxV = data[0];
    double sum = 0.0;
    for (uint32_t i = 0; i < elemCount; ++i) {
        minV = std::min(minV, data[i]);
        maxV = std::max(maxV, data[i]);
        sum += data[i];
    }
    const double mean = sum / static_cast<double>(elemCount);
    rknnLogInfo(QStringLiteral("[RKNN output] #%1 float elems=%2 min=%3 max=%4 mean=%5")
                    .arg(outIndex)
                    .arg(elemCount)
                    .arg(static_cast<double>(minV), 0, 'g', 6)
                    .arg(static_cast<double>(maxV), 0, 'g', 6)
                    .arg(mean, 0, 'g', 6));

    if (!rknnDebugEveryFrame()) {
        return;
    }
    const int sampleN = static_cast<int>(std::min<uint32_t>(elemCount, 24));
    QStringList samples;
    samples.reserve(sampleN);
    for (int i = 0; i < sampleN; ++i) {
        samples << QString::number(data[i], 'f', 4);
    }
    rknnLogInfo(QStringLiteral("[RKNN output] #%1 head[%2]: %3")
                    .arg(outIndex)
                    .arg(sampleN)
                    .arg(samples.join(QLatin1Char(' '))));
}

void logDetections(const char *stage, const QVector<Detection> &dets, int maxPrint = 5)
{
    if (!shouldLogRknnOutput()) {
        return;
    }
    rknnLogInfo(QStringLiteral("[RKNN detect] %1 count=%2")
                    .arg(QString::fromLatin1(stage))
                    .arg(dets.size()));
    const int n = std::min(maxPrint, dets.size());
    for (int i = 0; i < n; ++i) {
        const Detection &d = dets.at(i);
        const QRectF &b = d.box;
        rknnLogInfo(QStringLiteral("  [%1] cls=%2 conf=%3 box=(%4,%5,%6x%7)")
                        .arg(i)
                        .arg(d.classId)
                        .arg(static_cast<double>(d.confidence), 0, 'f', 4)
                        .arg(b.x(), 0, 'f', 1)
                        .arg(b.y(), 0, 'f', 1)
                        .arg(b.width(), 0, 'f', 1)
                        .arg(b.height(), 0, 'f', 1));
    }
}

QString rknnRetStr(int ret)
{
    switch (ret) {
    case RKNN_SUCC:
        return QStringLiteral("RKNN_SUCC(0)");
    case RKNN_ERR_FAIL:
        return QStringLiteral("RKNN_ERR_FAIL(-1)");
    default:
        return QStringLiteral("rknn错误码 %1").arg(ret);
    }
}

float sigmoid(float x) { return 1.f / (1.f + std::exp(-x)); }

constexpr int kYolo11Strides[3] = {8, 16, 32};
constexpr int kYolo11RegMax = 16;
constexpr int kYolo11BoxChannels = 4 * kYolo11RegMax;

/** 与 RKNN 参考实现一致：判断维度是否为通道数 */
bool looksLikeChannelDim(int dim)
{
    return dim == 1 || dim == 3 || dim == 64;
}

/**
 * RKNN 可能将 YOLO 头标为 NCHW，实际内存为 [N,H,W,C]；与验证程序 resolveTensorLayout 一致。
 */
void resolveTensorLayout(const rknn_tensor_attr &attr, int &h, int &w, int &c, bool &nchw)
{
    nchw = false;
    if (attr.n_dims == 4) {
        const int d1 = static_cast<int>(attr.dims[1]);
        const int d2 = static_cast<int>(attr.dims[2]);
        const int d3 = static_cast<int>(attr.dims[3]);
        if (looksLikeChannelDim(d1) && !looksLikeChannelDim(d2) && !looksLikeChannelDim(d3)) {
            nchw = true;
            c = d1;
            h = d2;
            w = d3;
        } else if (looksLikeChannelDim(d3) && !looksLikeChannelDim(d1) && !looksLikeChannelDim(d2)) {
            h = d1;
            w = d2;
            c = d3;
        } else if (attr.fmt == RKNN_TENSOR_NCHW) {
            nchw = true;
            c = d1;
            h = d2;
            w = d3;
        } else {
            h = d1;
            w = d2;
            c = d3;
        }
        return;
    }
    if (attr.n_dims == 3) {
        const int d0 = static_cast<int>(attr.dims[0]);
        const int d1 = static_cast<int>(attr.dims[1]);
        const int d2 = static_cast<int>(attr.dims[2]);
        if (looksLikeChannelDim(d0) && !looksLikeChannelDim(d1) && !looksLikeChannelDim(d2)) {
            nchw = true;
            c = d0;
            h = d1;
            w = d2;
        } else if (looksLikeChannelDim(d2) && !looksLikeChannelDim(d0) && !looksLikeChannelDim(d1)) {
            h = d0;
            w = d1;
            c = d2;
        } else if (attr.fmt == RKNN_TENSOR_NCHW) {
            nchw = true;
            c = d0;
            h = d1;
            w = d2;
        } else {
            h = d0;
            w = d1;
            c = d2;
        }
        return;
    }
    h = 0;
    w = 0;
    c = 0;
}

/** 统一 HWC 布局的输出张量（与验证程序 OutputTensor 一致） */
struct HwOutputTensor {
    int h = 0;
    int w = 0;
    int c = 0;
    QVector<float> data;

    float at(int y, int x, int channel) const
    {
        return data[(static_cast<std::size_t>(y) * w + x) * c + channel];
    }
};

bool convertRknnOutputTensor(const rknn_output &output, const rknn_tensor_attr &attr,
                             HwOutputTensor *tensor)
{
    if (!tensor || !output.buf) {
        return false;
    }
    int h = 0;
    int w = 0;
    int c = 0;
    bool nchw = false;
    resolveTensorLayout(attr, h, w, c, nchw);
    if (h <= 0 || w <= 0 || c <= 0) {
        return false;
    }

    tensor->h = h;
    tensor->w = w;
    tensor->c = c;
    const std::size_t count =
        static_cast<std::size_t>(h) * static_cast<std::size_t>(w) * static_cast<std::size_t>(c);
    tensor->data.resize(static_cast<int>(count));
    const auto *src = static_cast<const float *>(output.buf);
    if (!nchw) {
        std::copy(src, src + count, tensor->data.begin());
        return true;
    }
    for (int channel = 0; channel < c; ++channel) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t srcIndex =
                    (static_cast<std::size_t>(channel) * h + y) * w + x;
                const std::size_t dstIndex =
                    (static_cast<std::size_t>(y) * w + x) * c + channel;
                tensor->data[static_cast<int>(dstIndex)] = src[srcIndex];
            }
        }
    }
    return true;
}

std::array<float, kYolo11RegMax> softmax16Dist(const float *src)
{
    float maxValue = src[0];
    for (int i = 1; i < kYolo11RegMax; ++i) {
        maxValue = qMax(maxValue, src[i]);
    }
    std::array<float, kYolo11RegMax> values{};
    float sum = 0.f;
    for (int i = 0; i < kYolo11RegMax; ++i) {
        values[i] = std::exp(src[i] - maxValue);
        sum += values[i];
    }
    for (float &value : values) {
        value /= sum;
    }
    return values;
}

float boxIouRect(const QRectF &a, const QRectF &b)
{
    const float x1 = qMax(a.x(), b.x());
    const float y1 = qMax(a.y(), b.y());
    const float x2 = qMin(a.x() + a.width(), b.x() + b.width());
    const float y2 = qMin(a.y() + a.height(), b.y() + b.height());
    const float interW = qMax(0.f, x2 - x1);
    const float interH = qMax(0.f, y2 - y1);
    const float inter = interW * interH;
    const float areaA = qMax(0.f, static_cast<float>(a.width())) * qMax(0.f, static_cast<float>(a.height()));
    const float areaB = qMax(0.f, static_cast<float>(b.width())) * qMax(0.f, static_cast<float>(b.height()));
    return inter / (areaA + areaB - inter + 1e-7f);
}

QVector<int> nmsIndices(const QVector<QRectF> &boxes, const QVector<float> &scores, float iouThres)
{
    QVector<int> order(boxes.size());
    for (int i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&scores](int lhs, int rhs) {
        return scores[lhs] > scores[rhs];
    });

    QVector<int> keep;
    while (!order.isEmpty()) {
        const int current = order.front();
        keep.append(current);
        QVector<int> remaining;
        for (int i = 1; i < order.size(); ++i) {
            if (boxIouRect(boxes[current], boxes[order[i]]) < iouThres) {
                remaining.append(order[i]);
            }
        }
        order.swap(remaining);
    }
    return keep;
}

/**
 * YOLO11 六输出后处理，逻辑与 RKNN 参考实现 decodeOutputs 一致。
 * 坐标为 letterbox 模型空间，由 detect() 再映射回原图。
 */
QVector<Detection> decodeYolo11Verified(const QVector<HwOutputTensor> &outputs, float confThres,
                                        float iouThres)
{
    QVector<Detection> empty;
    if (outputs.size() < 6) {
        if (shouldLogRknnOutput()) {
            rknnLogWarn(QStringLiteral("[RKNN] YOLO11 需要至少 6 路输出，当前 %1").arg(outputs.size()));
        }
        return empty;
    }

    QVector<QRectF> boxes;
    QVector<float> scores;
    QVector<int> classes;
    boxes.reserve(512);
    scores.reserve(512);
    classes.reserve(512);

    const int numScales = 3;
    for (int i = 0; i < numScales; ++i) {
        const HwOutputTensor &boxOut = outputs[i];
        const HwOutputTensor &clsOut = outputs[i + numScales];
        const int h = boxOut.h;
        const int w = boxOut.w;
        const int numClasses = clsOut.c;
        if (h <= 0 || w <= 0 || numClasses <= 0) {
            continue;
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                float bestScore = -1.f;
                int bestClass = 0;
                for (int cls = 0; cls < numClasses; ++cls) {
                    const float score = sigmoid(clsOut.at(y, x, cls));
                    if (score > bestScore) {
                        bestScore = score;
                        bestClass = cls;
                    }
                }
                if (bestScore < confThres) {
                    continue;
                }

                std::array<float, 4> dist{};
                for (int side = 0; side < 4; ++side) {
                    float channelBase[kYolo11RegMax];
                    for (int k = 0; k < kYolo11RegMax; ++k) {
                        channelBase[k] = boxOut.at(y, x, side * kYolo11RegMax + k);
                    }
                    const auto probs = softmax16Dist(channelBase);
                    float value = 0.f;
                    for (int k = 0; k < kYolo11RegMax; ++k) {
                        value += probs[k] * static_cast<float>(k);
                    }
                    dist[side] = value;
                }

                const float anchorX = static_cast<float>(x) + 0.5f;
                const float anchorY = static_cast<float>(y) + 0.5f;
                const float stride = static_cast<float>(kYolo11Strides[i]);
                const float x1 = (anchorX - dist[0]) * stride;
                const float y1 = (anchorY - dist[1]) * stride;
                const float x2 = (anchorX + dist[2]) * stride;
                const float y2 = (anchorY + dist[3]) * stride;
                boxes.append(QRectF(x1, y1, x2 - x1, y2 - y1));
                scores.append(bestScore);
                classes.append(bestClass);
            }
        }
    }

    if (boxes.isEmpty()) {
        return empty;
    }

    QMap<int, QVector<int>> classIndices;
    for (int i = 0; i < classes.size(); ++i) {
        classIndices[classes[i]].append(i);
    }

    QVector<int> finalKeep;
    for (auto it = classIndices.constBegin(); it != classIndices.constEnd(); ++it) {
        QVector<QRectF> classBoxes;
        QVector<float> classScores;
        classBoxes.reserve(it.value().size());
        classScores.reserve(it.value().size());
        for (int index : it.value()) {
            classBoxes.append(boxes[index]);
            classScores.append(scores[index]);
        }
        const QVector<int> keep = nmsIndices(classBoxes, classScores, iouThres);
        for (int kept : keep) {
            finalKeep.append(it.value()[kept]);
        }
    }

    std::sort(finalKeep.begin(), finalKeep.end(), [&scores](int lhs, int rhs) {
        return scores[lhs] > scores[rhs];
    });

    QVector<Detection> detections;
    detections.reserve(finalKeep.size());
    for (int index : finalKeep) {
        if (classes[index] != 0) {
            continue;
        }
        detections.append({boxes[index], scores[index], classes[index]});
    }
    return detections;
}

#ifndef HAVE_OPENCV
/** OpenCV/FFmpeg bgr24 字节序 → RKNN 需要的 RGB（与 cv::COLOR_BGR2RGB 一致） */
QImage bgrBytesToRgb(const QImage &bgrMislabeledAsRgb)
{
    QImage img = bgrMislabeledAsRgb;
    if (img.format() != QImage::Format_RGB888) {
        img = bgrMislabeledAsRgb.convertToFormat(QImage::Format_RGB888);
    }
    for (int y = 0; y < img.height(); ++y) {
        uchar *line = img.scanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            uchar *p = line + x * 3;
            std::swap(p[0], p[2]);
        }
    }
    return img;
}
#endif

bool inputFrameIsBgr()
{
    return false;
}

#ifdef HAVE_OPENCV
/** 与 RKNN 参考实现 letterbox 一致；尽量零拷贝包装 QImage，仅在 stride 不连续时 clone */
RknnPreparedInput prepareInputOpenCv(const QImage &rgbImage, int modelSize, bool inputBgr)
{
    RknnPreparedInput out;
    if (rgbImage.isNull() || modelSize <= 0) {
        return out;
    }

    QImage converted;
    const QImage *srcImage = &rgbImage;
    if (rgbImage.format() != QImage::Format_RGB888) {
        converted = rgbImage.convertToFormat(QImage::Format_RGB888);
        if (converted.isNull()) {
            return out;
        }
        srcImage = &converted;
    }

    cv::Mat srcView(srcImage->height(), srcImage->width(), CV_8UC3,
                    const_cast<uchar *>(srcImage->constBits()),
                    static_cast<size_t>(srcImage->bytesPerLine()));

    cv::Mat srcContinuous;
    const cv::Mat *src = &srcView;
    if (!srcView.isContinuous()) {
        srcContinuous = srcView.clone();
        src = &srcContinuous;
    }

    const int srcH = src->rows;
    const int srcW = src->cols;
    const float gain = std::min(static_cast<float>(modelSize) / static_cast<float>(srcH),
                                static_cast<float>(modelSize) / static_cast<float>(srcW));
    const int newW = static_cast<int>(std::round(static_cast<float>(srcW) * gain));
    const int newH = static_cast<int>(std::round(static_cast<float>(srcH) * gain));
    const float dw = (static_cast<float>(modelSize) - static_cast<float>(newW)) / 2.f;
    const float dh = (static_cast<float>(modelSize) - static_cast<float>(newH)) / 2.f;

    cv::Mat resized;
    if (srcW != newW || srcH != newH) {
        cv::resize(*src, resized, cv::Size(newW, newH), 0, 0, cv::INTER_LINEAR);
    } else {
        resized = *src;
    }

    const int top = static_cast<int>(std::round(dh - 0.1f));
    const int bottom = static_cast<int>(std::round(dh + 0.1f));
    const int left = static_cast<int>(std::round(dw - 0.1f));
    const int right = static_cast<int>(std::round(dw + 0.1f));

    cv::Mat bordered;
    cv::copyMakeBorder(resized, bordered, top, bottom, left, right, cv::BORDER_CONSTANT,
                       cv::Scalar(114, 114, 114));

    cv::Mat rgb;
    if (inputBgr) {
        cv::cvtColor(bordered, rgb, cv::COLOR_BGR2RGB);
    } else {
        rgb = bordered;
    }
    if (!rgb.isContinuous()) {
        rgb = rgb.clone();
    }

    const int bytes = rgb.rows * rgb.cols * rgb.channels();
    out.rgbNhwc.resize(bytes);
    std::memcpy(out.rgbNhwc.data(), rgb.data, static_cast<size_t>(bytes));
    out.scale = gain;
    out.padX = left;
    out.padY = top;
    return out;
}
#endif

#ifndef HAVE_OPENCV
/** 将 RGB888 打包为无 stride 间隙的连续缓冲（rknn_inputs_set 要求） */
QByteArray packRgb888Contiguous(const QImage &img)
{
    QImage rgb = img;
    if (rgb.format() != QImage::Format_RGB888) {
        rgb = rgb.convertToFormat(QImage::Format_RGB888);
    }
    const int w = rgb.width();
    const int h = rgb.height();
    const int rowBytes = w * 3;
    QByteArray buf(rowBytes * h, Qt::Uninitialized);
    if (rgb.bytesPerLine() == rowBytes) {
        std::memcpy(buf.data(), rgb.constBits(), static_cast<size_t>(buf.size()));
        return buf;
    }
    auto *dst = reinterpret_cast<uchar *>(buf.data());
    for (int y = 0; y < h; ++y) {
        std::memcpy(dst + y * rowBytes, rgb.constScanLine(y), static_cast<size_t>(rowBytes));
    }
    return buf;
}
#endif

/** 按 box(64 通道) / cls 分组，再按 grid 面积 80²→40²→20² 排序，对齐参考实现输出顺序 */
void orderYolo11Tensors(QVector<HwOutputTensor> *tensors)
{
    if (!tensors || tensors->size() < 6) {
        return;
    }
    struct Item {
        HwOutputTensor t;
        int area = 0;
        bool isBox = false;
    };
    QVector<Item> boxes;
    QVector<Item> clses;
    boxes.reserve(3);
    clses.reserve(3);
    for (const HwOutputTensor &tensor : *tensors) {
        Item item;
        item.t = tensor;
        item.area = tensor.h * tensor.w;
        item.isBox = (tensor.c == kYolo11BoxChannels);
        if (item.isBox) {
            boxes.append(item);
        } else if (tensor.c > 0 && tensor.c <= 1000) {
            clses.append(item);
        }
    }
    if (boxes.size() < 3 || clses.size() < 3) {
        return;
    }
    const auto byArea = [](const Item &a, const Item &b) { return a.area > b.area; };
    std::sort(boxes.begin(), boxes.end(), byArea);
    std::sort(clses.begin(), clses.end(), byArea);
    QVector<HwOutputTensor> ordered;
    ordered.reserve(6);
    for (int i = 0; i < 3; ++i) {
        ordered.append(boxes[i].t);
    }
    for (int i = 0; i < 3; ++i) {
        ordered.append(clses[i].t);
    }
    *tensors = ordered;
}

constexpr int kYoloV5ClassNum = 80;
constexpr int kYoloV5PropBoxSize = 5 + kYoloV5ClassNum;

const int kAnchor0[6] = {10, 13, 16, 30, 33, 23};
const int kAnchor1[6] = {30, 61, 62, 45, 59, 119};
const int kAnchor2[6] = {116, 90, 156, 198, 373, 326};

int8_t qntF32ToAffine(float f32, int32_t zp, float scale)
{
    const float dst = (f32 / scale) + static_cast<float>(zp);
    if (dst < -128.f) {
        return -128;
    }
    if (dst > 127.f) {
        return 127;
    }
    return static_cast<int8_t>(dst);
}

float deqntAffineToF32(int8_t qnt, int32_t zp, float scale)
{
    return (static_cast<float>(qnt) - static_cast<float>(zp)) * scale;
}

void gridSizeFromAttr(const rknn_tensor_attr &attr, int *gridH, int *gridW, int *channels);

bool rknnOutputUseFloat(const rknn_tensor_attr &attr)
{
    if (attr.type == RKNN_TENSOR_FLOAT32 || attr.type == RKNN_TENSOR_FLOAT16) {
        return true;
    }
    if (attr.qnt_type == RKNN_TENSOR_QNT_NONE) {
        return true;
    }
    if (attr.n_elems > 0 && attr.size > 0) {
        const int bytesPerElem = static_cast<int>(attr.size / attr.n_elems);
        if (bytesPerElem != 1) {
            return true;
        }
    }
    return false;
}

void gridSizeFromAttr(const rknn_tensor_attr &attr, int *gridH, int *gridW, int *channels)
{
    if (!gridH || !gridW) {
        return;
    }
    *gridH = 0;
    *gridW = 0;
    if (channels) {
        *channels = 0;
    }
    int h = 0;
    int w = 0;
    int c = 0;
    bool nchw = false;
    resolveTensorLayout(attr, h, w, c, nchw);
    *gridH = h;
    *gridW = w;
    if (channels) {
        *channels = c;
    }
}

void logResolvedOutputLayout(int outIndex, const rknn_tensor_attr &attr)
{
    if (!shouldLogRknnOutput()) {
        return;
    }
    int h = 0;
    int w = 0;
    int c = 0;
    bool nchw = false;
    resolveTensorLayout(attr, h, w, c, nchw);
    rknnLogInfo(QStringLiteral(
                    "[RKNN output] #%1 解析布局 H=%2 W=%3 C=%4 内存=%5 (raw dims=%6 fmt=%7)")
                    .arg(QString::number(outIndex),
                         QString::number(h),
                         QString::number(w),
                         QString::number(c),
                         nchw ? QStringLiteral("NCHW") : QStringLiteral("NHWC"),
                         tensorDimsStr(attr),
                         QString::number(attr.fmt)));
    // best-rv1126b.rknn 典型误标：dims=1x80x80x64 但 fmt=NCHW，旧逻辑会得到 C=80 W=64
    if (attr.n_dims >= 4 && attr.fmt == RKNN_TENSOR_NCHW) {
        const int naiveC = static_cast<int>(attr.dims[1]);
        const int naiveW = static_cast<int>(attr.dims[3]);
        if (naiveC != c || naiveW != w) {
            rknnLogInfo(QStringLiteral(
                            "[RKNN output] #%1 若按 fmt=NCHW 误解析为 C=%2 W=%3（已纠正）")
                            .arg(outIndex)
                            .arg(naiveC)
                            .arg(naiveW));
        }
    }
}

bool isYolo11BoxTensor(const rknn_tensor_attr &attr)
{
    if (attr.n_dims >= 4 && attr.dims[0] == 1
        && static_cast<int>(attr.dims[3]) == kYolo11BoxChannels) {
        return true;
    }
    int h = 0;
    int w = 0;
    int c = 0;
    gridSizeFromAttr(attr, &h, &w, &c);
    return c == kYolo11BoxChannels;
}

bool isYolo11ClsTensor(const rknn_tensor_attr &attr)
{
    if (isYolo11BoxTensor(attr)) {
        return false;
    }
    int h = 0;
    int w = 0;
    int c = 0;
    gridSizeFromAttr(attr, &h, &w, &c);
    return c > 0 && c <= 1000 && h > 0 && w > 0;
}

RknnYoloDetector::YoloVariant detectYoloVariant(int outCount,
                                                const QVector<rknn_tensor_attr> &attrs)
{
    if (outCount == 1) {
        return RknnYoloDetector::YoloVariant::V8;
    }
    if (outCount == 6) {
        int boxCount = 0;
        int clsCount = 0;
        for (const rknn_tensor_attr &attr : attrs) {
            if (isYolo11BoxTensor(attr)) {
                ++boxCount;
            } else if (isYolo11ClsTensor(attr)) {
                ++clsCount;
            }
        }
        if (boxCount >= 1 && clsCount >= 1) {
            return RknnYoloDetector::YoloVariant::V11;
        }
    }
    if (outCount >= 3 && outCount != 6) {
        return RknnYoloDetector::YoloVariant::V5;
    }
    return RknnYoloDetector::YoloVariant::Unknown;
}

/** 官方 rknn_yolov5_demo postprocess.cc 的 int8 解码（单尺度输出） */
int processYoloV5Scale(int8_t *input, const int *anchor, int gridH, int gridW, int stride,
                       float threshold, int32_t zp, float scale, QVector<float> &boxes,
                       QVector<float> &scores, QVector<int> &classIds)
{
    int validCount = 0;
    const int gridLen = gridH * gridW;
    const int8_t thresI8 = qntF32ToAffine(threshold, zp, scale);
    for (int a = 0; a < 3; ++a) {
        for (int i = 0; i < gridH; ++i) {
            for (int j = 0; j < gridW; ++j) {
                const int8_t boxConfidence =
                    input[(kYoloV5PropBoxSize * a + 4) * gridLen + i * gridW + j];
                if (boxConfidence < thresI8) {
                    continue;
                }
                int8_t *inPtr = input + (kYoloV5PropBoxSize * a) * gridLen + i * gridW + j;
                float boxX = deqntAffineToF32(*inPtr, zp, scale) * 2.f - 0.5f;
                float boxY = deqntAffineToF32(inPtr[gridLen], zp, scale) * 2.f - 0.5f;
                float boxW = deqntAffineToF32(inPtr[2 * gridLen], zp, scale) * 2.f;
                float boxH = deqntAffineToF32(inPtr[3 * gridLen], zp, scale) * 2.f;
                boxX = (boxX + static_cast<float>(j)) * static_cast<float>(stride);
                boxY = (boxY + static_cast<float>(i)) * static_cast<float>(stride);
                boxW = boxW * boxW * static_cast<float>(anchor[a * 2]);
                boxH = boxH * boxH * static_cast<float>(anchor[a * 2 + 1]);
                boxX -= boxW / 2.f;
                boxY -= boxH / 2.f;

                int8_t maxClassProbs = inPtr[5 * gridLen];
                int maxClassId = 0;
                for (int k = 1; k < kYoloV5ClassNum; ++k) {
                    const int8_t prob = inPtr[(5 + k) * gridLen];
                    if (prob > maxClassProbs) {
                        maxClassId = k;
                        maxClassProbs = prob;
                    }
                }
                if (maxClassProbs < thresI8) {
                    continue;
                }
                const float conf = deqntAffineToF32(maxClassProbs, zp, scale)
                                   * deqntAffineToF32(boxConfidence, zp, scale);
                scores.append(conf);
                classIds.append(maxClassId);
                boxes.append(boxX);
                boxes.append(boxY);
                boxes.append(boxW);
                boxes.append(boxH);
                ++validCount;
            }
        }
    }
    return validCount;
}

float iou(const QRectF &a, const QRectF &b)
{
    const float inter = a.intersected(b).width() * a.intersected(b).height();
    const float uni = a.width() * a.height() + b.width() * b.height() - inter;
    return uni > 0.f ? inter / uni : 0.f;
}

QVector<Detection> nms(QVector<Detection> dets, float iouThres)
{
    std::sort(dets.begin(), dets.end(), [](const Detection &a, const Detection &b) {
        return a.confidence > b.confidence;
    });
    QVector<Detection> keep;
    QVector<bool> removed(dets.size(), false);
    for (int i = 0; i < dets.size(); ++i) {
        if (removed[i]) {
            continue;
        }
        keep.append(dets[i]);
        for (int j = i + 1; j < dets.size(); ++j) {
            if (!removed[j] && iou(dets[i].box, dets[j].box) > iouThres) {
                removed[j] = true;
            }
        }
    }
    return keep;
}

} // namespace

RknnYoloDetector::RknnYoloDetector() = default;

RknnYoloDetector::~RknnYoloDetector()
{
    release();
}

void RknnYoloDetector::release()
{
    QMutexLocker lock(&m_mutex);
    if (m_ctx) {
        rknn_destroy(m_ctx);
        m_ctx = 0;
    }
    if (m_modelMalloc) {
        std::free(m_modelMalloc);
        m_modelMalloc = nullptr;
        m_modelMallocSize = 0;
    }
    m_loaded = false;
    m_variant = YoloVariant::Unknown;
    m_outAttrs.clear();
    m_modelBuffer.clear();
}

bool RknnYoloDetector::load(const QString &modelPath)
{
    // RV1126B 单 NPU：两路同时 rknn_init 会失败，加载期串行，推理仍各走各的 context
    static QMutex s_rknnInitMutex;
    QMutexLocker initLock(&s_rknnInitMutex);
    return initModel(modelPath);
}

bool RknnYoloDetector::initModel(const QString &modelPath)
{
    unsigned char *modelData = nullptr;
    int modelSize = 0;
    if (!readModelToMalloc(modelPath, &modelData, &modelSize, &m_lastError)) {
        rknnLogWarn(QStringLiteral("[RKNN] %1").arg(m_lastError));
        return false;
    }

    rknnLogInfo(QStringLiteral("[RKNN] rknn_init 开始，模型 %1 字节（malloc，与官方 demo 一致）")
                    .arg(modelSize));
    rknnLogInfo(QStringLiteral("[RKNN] librknnrt=%1").arg(rknnLoadedLibraryPath()));
    fprintf(stderr, "[RKNN] rknn_init 开始 %d 字节 librknnrt=%s\n", modelSize,
            qPrintable(rknnLoadedLibraryPath()));
    fflush(stderr);
    QElapsedTimer initTimer;
    initTimer.start();

    rknn_context ctx = 0;
    int ret =
        rknn_init(&ctx, modelData, static_cast<uint32_t>(modelSize), 0, nullptr);
    fprintf(stderr, "[RKNN] rknn_init 返回 %s 耗时 %lld ms\n",
            qPrintable(rknnRetStr(ret)), static_cast<long long>(initTimer.elapsed()));
    fflush(stderr);
    rknnLogInfo(QStringLiteral("[RKNN] rknn_init 返回 %1，耗时 %2 ms")
                    .arg(rknnRetStr(ret))
                    .arg(initTimer.elapsed()));
    if (ret != RKNN_SUCC) {
        m_lastError = QStringLiteral("rknn_init 失败: %1").arg(rknnRetStr(ret));
        std::free(modelData);
        return false;
    }

    rknn_sdk_version version{};
    if (rknn_query(ctx, RKNN_QUERY_SDK_VERSION, &version, sizeof(version)) == RKNN_SUCC) {
        rknnLogInfo(QStringLiteral("[RKNN] sdk version: %1 driver version: %2")
                        .arg(QString::fromUtf8(version.api_version),
                             QString::fromUtf8(version.drv_version)));
    }

    QMutexLocker lock(&m_mutex);
    if (m_ctx) {
        rknn_destroy(m_ctx);
        m_ctx = 0;
    }
    if (m_modelMalloc) {
        std::free(m_modelMalloc);
    }
    m_modelMalloc = modelData;
    m_modelMallocSize = modelSize;
    m_ctx = ctx;
    m_modelBuffer.clear();

    rknn_input_output_num ioNum{};
    ret = rknn_query(m_ctx, RKNN_QUERY_IN_OUT_NUM, &ioNum, sizeof(ioNum));
    if (ret != RKNN_SUCC) {
        m_lastError = QStringLiteral("rknn_query IN_OUT_NUM 失败");
        release();
        return false;
    }

    rknn_tensor_attr inAttr{};
    inAttr.index = 0;
    ret = rknn_query(m_ctx, RKNN_QUERY_INPUT_ATTR, &inAttr, sizeof(inAttr));
    if (ret == RKNN_SUCC) {
        logTensorAttr("input", inAttr);
        m_inFmt = inAttr.fmt;
        m_inType = inAttr.type;
        if (inAttr.n_dims >= 4) {
            if (inAttr.fmt == RKNN_TENSOR_NHWC) {
                m_inH = static_cast<int>(inAttr.dims[1]);
                m_inW = static_cast<int>(inAttr.dims[2]);
            } else {
                m_inH = static_cast<int>(inAttr.dims[2]);
                m_inW = static_cast<int>(inAttr.dims[3]);
            }
        }
        rknnLogInfo(QStringLiteral("[RKNN] 将按模型要求设置输入 fmt=%1 type=%2")
                        .arg(m_inFmt)
                        .arg(m_inType));
    }

    m_outCount = static_cast<int>(ioNum.n_output);
    m_outAttrs.resize(m_outCount);
    for (int i = 0; i < m_outCount; ++i) {
        m_outAttrs[i] = {};
        m_outAttrs[i].index = static_cast<uint32_t>(i);
        rknn_query(m_ctx, RKNN_QUERY_OUTPUT_ATTR, &m_outAttrs[i], sizeof(rknn_tensor_attr));
        if (shouldLogRknnOutput()) {
            logTensorAttr("output", m_outAttrs[i]);
            logResolvedOutputLayout(i, m_outAttrs[i]);
        }
    }

    m_variant = detectYoloVariant(m_outCount, m_outAttrs);
    if (m_variant == YoloVariant::Unknown && m_outCount == 6) {
        m_variant = YoloVariant::V11;
        if (shouldLogRknnOutput()) {
            rknnLogWarn(QStringLiteral("[RKNN] 六输出未自动分类，按 YOLO11 处理"));
        }
    }

    // best-rv1126b.rknn 与 RKNN 参考实现一致，必须是 6 路 YOLO11（box×3 + cls×3）
    const bool expectYolo11 = modelPath.contains(QStringLiteral("best-rv1126b"), Qt::CaseInsensitive)
                              || modelPath.contains(QStringLiteral("yolo11"), Qt::CaseInsensitive);
    if (expectYolo11 && m_outCount != 6) {
        m_lastError =
            QStringLiteral("模型仅有 %1 路输出（需 6 路 YOLO11）。"
                           "当前文件与 RKNN 参考实现 所用模型不一致，"
                           "请重新部署正确的 best-rv1126b.rknn（六输出 DFL，非 1×5×8400 单输出）")
                .arg(m_outCount);
        rknnLogWarn(QStringLiteral("[RKNN] %1").arg(m_lastError));
        if (m_outCount == 1) {
            rknnLogWarn(QStringLiteral(
                "[RKNN] 检测到单输出 shape=1x5x8400，这是 YOLOv8/v11 合并导出，"
                "不能用于本项目/参考实现的六路后处理"));
        }
        release();
        return false;
    }
    if (m_outCount == 6) {
        m_variant = YoloVariant::V11;
    }

    m_loaded = true;
    switch (m_variant) {
    case YoloVariant::V5:
        rknnLogInfo(QStringLiteral("[RKNN] 模型已加载 %1 | YOLOv5 三输出 | letterbox %2x%3 | NPU")
                        .arg(modelPath)
                        .arg(m_inW)
                        .arg(m_inH));
        break;
    case YoloVariant::V11:
        rknnLogInfo(QStringLiteral("[RKNN] 模型已加载 %1 | YOLO11 六输出(DFL) | letterbox %2x%3 | NPU")
                        .arg(modelPath)
                        .arg(m_inW)
                        .arg(m_inH));
        break;
    case YoloVariant::V8:
        rknnLogInfo(QStringLiteral("[RKNN] 模型已加载 %1 | YOLOv8 单输出 | letterbox %2x%3 | NPU")
                        .arg(modelPath)
                        .arg(m_inW)
                        .arg(m_inH));
        break;
    default:
        rknnLogInfo(QStringLiteral("[RKNN] 模型已加载 %1 | 输入 letterbox %2x%3 | 输出头=%4")
                        .arg(modelPath)
                        .arg(m_inW)
                        .arg(m_inH)
                        .arg(m_outCount));
        break;
    }
    return true;
}

QImage RknnYoloDetector::letterbox(const QImage &src, int dstSize, float *scaleOut,
                                     int *padX, int *padY) const
{
    const float gain = std::min(static_cast<float>(dstSize) / static_cast<float>(src.height()),
                                static_cast<float>(dstSize) / static_cast<float>(src.width()));
    const int nw = static_cast<int>(std::round(static_cast<float>(src.width()) * gain));
    const int nh = static_cast<int>(std::round(static_cast<float>(src.height()) * gain));
    const float dw = (static_cast<float>(dstSize) - static_cast<float>(nw)) / 2.f;
    const float dh = (static_cast<float>(dstSize) - static_cast<float>(nh)) / 2.f;
    const int left = static_cast<int>(std::round(dw - 0.1f));
    const int top = static_cast<int>(std::round(dh - 0.1f));

    *scaleOut = gain;
    *padX = left;
    *padY = top;

    const Qt::TransformationMode scaleMode =
#if defined(__aarch64__)
        Qt::FastTransformation;
#else
        Qt::SmoothTransformation;
#endif
    QImage resized = src.scaled(nw, nh, Qt::IgnoreAspectRatio, scaleMode);
    if (resized.format() != QImage::Format_RGB888) {
        resized = resized.convertToFormat(QImage::Format_RGB888);
    }

    QImage canvas(dstSize, dstSize, QImage::Format_RGB888);
    canvas.fill(QColor(114, 114, 114));

    const int rowBytes = nw * 3;
    const int dstStride = canvas.bytesPerLine();
    const int srcStride = resized.bytesPerLine();
    uchar *dstBase = canvas.bits();
    const uchar *srcBase = resized.constBits();
    for (int y = 0; y < nh; ++y) {
        std::memcpy(dstBase + (top + y) * dstStride + left * 3, srcBase + y * srcStride,
                    static_cast<size_t>(rowBytes));
    }
    return canvas;
}

QVector<Detection> RknnYoloDetector::postProcessV8(const float *data, int channels, int anchors,
                                                   int imgW, int imgH, float conf, float iouThres)
{
    QVector<Detection> dets;
    const int numClasses = channels - 4;
    if (numClasses < 1) {
        return dets;
    }

    for (int i = 0; i < anchors; ++i) {
        float bestScore = 0.f;
        int bestCls = 0;
        for (int c = 0; c < numClasses; ++c) {
            const float s = data[(4 + c) * anchors + i];
            if (s > bestScore) {
                bestScore = s;
                bestCls = c;
            }
        }
        if (numClasses == 1) {
            bestScore = sigmoid(data[4 * anchors + i]);
            bestCls = 0;
        } else {
            bestScore = sigmoid(bestScore);
        }
        if (bestCls != 0) {
            continue;
        }
        if (bestScore < conf) {
            continue;
        }

        const float cx = data[0 * anchors + i];
        const float cy = data[1 * anchors + i];
        const float w = data[2 * anchors + i];
        const float h = data[3 * anchors + i];
        const float x1 = cx - w / 2.f;
        const float y1 = cy - h / 2.f;
        dets.append({QRectF(x1, y1, w, h), bestScore, bestCls});
    }

    dets = nms(dets, iouThres);
    Q_UNUSED(imgW);
    Q_UNUSED(imgH);
    return dets;
}

RknnPreparedInput RknnYoloDetector::prepareInput(const QImage &rgbImage) const
{
    RknnPreparedInput out;
    if (!m_loaded || rgbImage.isNull()) {
        return out;
    }

    static bool s_loggedInputOnce = false;
    if (!s_loggedInputOnce) {
        s_loggedInputOnce = true;
        rknnLogInfo(QStringLiteral("[RKNN] 首次推理 相机帧=%1x%2 fmt=%3 -> letterbox %4x%4 RGB")
                        .arg(rgbImage.width())
                        .arg(rgbImage.height())
                        .arg(static_cast<int>(rgbImage.format()))
                        .arg(m_inW));
    }

#ifdef HAVE_OPENCV
    return prepareInputOpenCv(rgbImage, m_inW, inputFrameIsBgr());
#else
    float scale = 1.f;
    int padX = 0, padY = 0;
    QImage rgbHolder;
    const QImage *srcRgb = &rgbImage;
    if (rgbImage.format() != QImage::Format_RGB888) {
        rgbHolder = rgbImage.convertToFormat(QImage::Format_RGB888);
        srcRgb = &rgbHolder;
    }

    QImage input;
    if (inputFrameIsBgr()) {
        input = bgrBytesToRgb(letterbox(*srcRgb, m_inW, &scale, &padX, &padY));
    } else {
        input = letterbox(*srcRgb, m_inW, &scale, &padX, &padY);
    }
    out.rgbNhwc = packRgb888Contiguous(input);
    out.scale = scale;
    out.padX = padX;
    out.padY = padY;
    return out;
#endif
}

QVector<Detection> RknnYoloDetector::runInference(const RknnPreparedInput &prep,
                                                  const QImage &rgbImage, float confThres,
                                                  float iouThres)
{
    QMutexLocker lock(&m_mutex);
    QVector<Detection> empty;
    if (!m_loaded || prep.rgbNhwc.isEmpty() || rgbImage.isNull()) {
        return empty;
    }

    const float scale = prep.scale;
    const int padX = prep.padX;
    const int padY = prep.padY;

    rknn_input in{};
    in.index = 0;
    in.pass_through = 0;
    // 与 RKNN 参考实现：UINT8 RGB NHWC；必须连续内存（QImage 可能有 bytesPerLine 对齐）
    in.type = RKNN_TENSOR_UINT8;
    in.fmt = RKNN_TENSOR_NHWC;
    in.size = static_cast<uint32_t>(prep.rgbNhwc.size());
    in.buf = const_cast<char *>(prep.rgbNhwc.constData());

    if (rknn_inputs_set(m_ctx, 1, &in) != RKNN_SUCC) {
        m_lastError = QStringLiteral("rknn_inputs_set 失败");
        rknnLogWarn(QStringLiteral("[RKNN] %1").arg(m_lastError));
        return empty;
    }

    static int s_runCount = 0;
    const bool logRun = rknnDebugEveryFrame() && s_runCount < 8;
    if (logRun) {
        fprintf(stderr, "[RKNN] rknn_run #%d 开始\n", s_runCount);
        fflush(stderr);
    }
    const int runRet = rknn_run(m_ctx, nullptr);
    if (logRun) {
        fprintf(stderr, "[RKNN] rknn_run #%d 结束 ret=%d\n", s_runCount, runRet);
        fflush(stderr);
        ++s_runCount;
    }
    if (runRet != RKNN_SUCC) {
        m_lastError = QStringLiteral("rknn_run 失败");
        rknnLogWarn(QStringLiteral("[RKNN] %1").arg(m_lastError));
        return empty;
    }

    QVector<rknn_output> outs(m_outCount);
    const bool yolo11SixOut = (m_outCount == 6);
    if (yolo11SixOut && m_variant == YoloVariant::V5 && shouldLogRknnOutput()) {
        rknnLogWarn(QStringLiteral(
            "[RKNN] 六输出模型被标为 YOLOv5，已强制 YOLO11 后处理"));
    }
    for (int i = 0; i < m_outCount; ++i) {
        outs[i] = {};
        outs[i].index = static_cast<uint32_t>(i);
        outs[i].is_prealloc = 0;
        // 与 RKNN 参考实现 一致：YOLO11 六输出始终拉取 float
        outs[i].want_float =
            (m_variant == YoloVariant::V8 || yolo11SixOut || rknnOutputUseFloat(m_outAttrs[i]))
                ? 1
                : 0;
    }
    if (rknn_outputs_get(m_ctx, static_cast<uint32_t>(m_outCount), outs.data(), nullptr)
        != RKNN_SUCC) {
        m_lastError = QStringLiteral("rknn_outputs_get 失败");
        fprintf(stderr, "[RKNN] rknn_outputs_get 失败\n");
        fflush(stderr);
        return empty;
    }
    if (logRun) {
        fprintf(stderr, "[RKNN] rknn_outputs_get ok outCount=%d\n", m_outCount);
        fflush(stderr);
    }

    const bool logOut = shouldLogRknnOutput();
    QVector<Detection> dets;
    if (m_variant == YoloVariant::V8 && m_outCount == 1) {
        const rknn_tensor_attr &attr = m_outAttrs[0];
        int channels = 0;
        int anchors = 0;
        if (attr.n_dims == 3) {
            channels = static_cast<int>(attr.dims[1]);
            anchors = static_cast<int>(attr.dims[2]);
        } else if (attr.n_dims == 2) {
            channels = static_cast<int>(attr.dims[0]);
            anchors = static_cast<int>(attr.dims[1]);
        }
        auto *buf = static_cast<float *>(outs[0].buf);
        if (!buf) {
            rknnLogWarn(QStringLiteral("[RKNN] YOLOv8 输出 buffer 为空"));
        } else if (logOut) {
            logFloatBufferStats(0, buf, attr.n_elems);
            rknnLogInfo(QStringLiteral("[RKNN post] YOLOv8 channels=%1 anchors=%2 conf=%3 iou=%4 frame=%5x%6")
                            .arg(channels)
                            .arg(anchors)
                            .arg(static_cast<double>(confThres), 0, 'f', 2)
                            .arg(static_cast<double>(iouThres), 0, 'f', 2)
                            .arg(rgbImage.width())
                            .arg(rgbImage.height()));
        }
        if (buf) {
            dets = postProcessV8(buf, channels, anchors, rgbImage.width(), rgbImage.height(),
                                 confThres, iouThres);
        }
        if (logOut) {
            logDetections("after_nms", dets);
        }
    } else if (yolo11SixOut) {
        if (logOut) {
            for (int i = 0; i < m_outCount; ++i) {
                if (outs[i].buf) {
                    logFloatBufferStats(i, static_cast<float *>(outs[i].buf), m_outAttrs[i].n_elems);
                }
            }
            rknnLogInfo(QStringLiteral(
                            "[RKNN post] YOLO11 六输出（RKNN 参考实现 对齐）model=%1x%2 conf=%3")
                            .arg(m_inW)
                            .arg(m_inH)
                            .arg(static_cast<double>(confThres), 0, 'f', 2));
        }
        dets = postProcessV11Float(outs, m_outAttrs, confThres, iouThres);
        if (logOut) {
            logDetections("after_nms", dets);
        }
    } else if (m_variant == YoloVariant::V5 && m_outCount >= 3) {
        QVector<int8_t *> ptrs(m_outCount);
        for (int i = 0; i < m_outCount; ++i) {
            ptrs[i] = static_cast<int8_t *>(outs[i].buf);
            if (logOut && outs[i].buf) {
                logInt8BufferStats(i, ptrs[i], m_outAttrs[i].n_elems);
            }
        }
        if (logOut) {
            rknnLogInfo(QStringLiteral("[RKNN post] YOLOv5 三输出后处理 model=%1x%2")
                            .arg(m_inW)
                            .arg(m_inH));
        }
        dets = postProcessV5(ptrs, m_outAttrs, m_inH, confThres, iouThres);
        if (logRun) {
            fprintf(stderr, "[RKNN] postProcessV5 dets=%d\n", dets.size());
            fflush(stderr);
        }
        if (logOut) {
            logDetections("after_nms", dets);
        }
    } else if (logOut) {
        rknnLogWarn(QStringLiteral("[RKNN] unexpected variant=%1 outCount=%2")
                        .arg(static_cast<int>(m_variant))
                        .arg(m_outCount));
    }

    rknn_outputs_release(m_ctx, static_cast<uint32_t>(m_outCount), outs.data());

    // 映射回原图坐标（与 Python decode_outputs 一致：减 pad、除 gain、clip 到原图）
    const float origW = static_cast<float>(rgbImage.width());
    const float origH = static_cast<float>(rgbImage.height());
    for (Detection &d : dets) {
        float x1 = (d.box.left() - static_cast<float>(padX)) / scale;
        float y1 = (d.box.top() - static_cast<float>(padY)) / scale;
        float x2 = (d.box.right() - static_cast<float>(padX)) / scale;
        float y2 = (d.box.bottom() - static_cast<float>(padY)) / scale;
        x1 = qBound(0.f, x1, origW);
        x2 = qBound(0.f, x2, origW);
        y1 = qBound(0.f, y1, origH);
        y2 = qBound(0.f, y2, origH);
        if (x2 <= x1 || y2 <= y1) {
            d.confidence = 0.f;
            continue;
        }
        d.box = QRectF(x1, y1, x2 - x1, y2 - y1);
    }
    dets.erase(std::remove_if(dets.begin(), dets.end(),
                              [](const Detection &d) { return d.confidence <= 0.f; }),
               dets.end());

    if (logOut) {
        logDetections("mapped", dets);
    }
    if (dets.isEmpty() && m_variant == YoloVariant::V11 && shouldLogRknnOutput()) {
        rknnLogWarn(QStringLiteral(
            "[RKNN] YOLO11 映射后无检测（当前 conf 阈值 0.25）"));
    }
    return dets;
}

QVector<Detection> RknnYoloDetector::postProcessV5(const QVector<int8_t *> &outs,
                                                     const QVector<rknn_tensor_attr> &attrs,
                                                     int modelH, float confThres,
                                                     float iouThres)
{
    if (outs.size() < 3 || attrs.size() < 3) {
        return {};
    }

    struct ScaleOut {
        int8_t *buf = nullptr;
        rknn_tensor_attr attr{};
        int gridH = 0;
        int gridW = 0;
        int spatial = 0;
    };
    QVector<ScaleOut> scales;
    scales.reserve(outs.size());
    for (int i = 0; i < outs.size(); ++i) {
        if (!outs[i]) {
            continue;
        }
        ScaleOut s;
        s.buf = outs[i];
        s.attr = attrs[i];
        gridSizeFromAttr(s.attr, &s.gridH, &s.gridW, nullptr);
        s.spatial = s.gridH * s.gridW;
        if (s.spatial > 0) {
            scales.append(s);
        }
    }
    std::sort(scales.begin(), scales.end(),
              [](const ScaleOut &a, const ScaleOut &b) { return a.spatial > b.spatial; });
    if (scales.size() < 3) {
        rknnLogWarn(QStringLiteral("[RKNN] YOLOv5 输出尺度不足: %1").arg(scales.size()));
        return {};
    }

    const int *anchorSets[3] = {kAnchor0, kAnchor1, kAnchor2};
    QVector<float> boxes;
    QVector<float> scores;
    QVector<int> classIds;

    for (int i = 0; i < 3; ++i) {
        const ScaleOut &s = scales[i];
        const int stride = modelH / s.gridH;
        processYoloV5Scale(s.buf, anchorSets[i], s.gridH, s.gridW, stride, confThres, s.attr.zp,
                           s.attr.scale, boxes, scores, classIds);
    }

    QVector<Detection> dets;
    dets.reserve(scores.size());
    for (int i = 0; i < scores.size(); ++i) {
        // COCO class 0 = person
        if (classIds[i] != 0) {
            continue;
        }
        const int bi = i * 4;
        dets.append({QRectF(boxes[bi], boxes[bi + 1], boxes[bi + 2], boxes[bi + 3]), scores[i],
                       classIds[i]});
    }
    return nms(dets, iouThres);
}

QVector<Detection> RknnYoloDetector::postProcessV11Float(const QVector<rknn_output> &rknnOuts,
                                                         const QVector<rknn_tensor_attr> &attrs,
                                                         float confThres, float iouThres)
{
    if (rknnOuts.size() < 6 || attrs.size() < 6) {
        return {};
    }

    QVector<HwOutputTensor> tensors;
    tensors.reserve(rknnOuts.size());
    for (int i = 0; i < rknnOuts.size(); ++i) {
        HwOutputTensor tensor;
        if (!convertRknnOutputTensor(rknnOuts[i], attrs[i], &tensor)) {
            rknnLogWarn(QStringLiteral("[RKNN] 输出 #%1 转 HWC 失败 dims=%2")
                            .arg(i)
                            .arg(tensorDimsStr(attrs[i])));
            return {};
        }
        if (shouldLogRknnOutput() && i < 3) {
            rknnLogInfo(QStringLiteral("[RKNN] 输出 #%1 HWC h=%2 w=%3 c=%4")
                            .arg(i)
                            .arg(tensor.h)
                            .arg(tensor.w)
                            .arg(tensor.c));
        }
        tensors.append(tensor);
    }

    orderYolo11Tensors(&tensors);
    if (shouldLogRknnOutput() && tensors.size() >= 6) {
        rknnLogInfo(QStringLiteral(
                        "[RKNN] YOLO11 排序后 box=%1x%2,%3x%4,%5x%6 cls=%7x%8")
                        .arg(tensors[0].h)
                        .arg(tensors[0].w)
                        .arg(tensors[1].h)
                        .arg(tensors[1].w)
                        .arg(tensors[2].h)
                        .arg(tensors[2].w)
                        .arg(tensors[3].c)
                        .arg(tensors[3].h));
    }

    QVector<Detection> dets = decodeYolo11Verified(tensors, confThres, iouThres);
    if (dets.isEmpty() && shouldLogRknnOutput()) {
        rknnLogWarn(QStringLiteral("[RKNN] YOLO11 无检测 conf=%1（与 RKNN 参考实现 同路径）")
                        .arg(static_cast<double>(confThres), 0, 'f', 2));
    } else if (shouldLogRknnOutput()) {
        rknnLogInfo(QStringLiteral("[RKNN] YOLO11 检测数=%1").arg(dets.size()));
    }
    return dets;
}
