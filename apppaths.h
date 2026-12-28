#ifndef APPPATHS_H
#define APPPATHS_H

#include <QString>

/**
 * 应用路径（均相对可执行文件目录）。
 *
 * 布局:
 *   <app>/
 *     data/logs/
 *     data/inference/output/
 *     data/up_file_<pc>/  data/down_file_<pc>/
 *     param/config.yaml
 *     param/count_geometry.yaml
 *     model/head_int8_front.rknn
 *     model/head_int8_rear.rknn
 *     od_pp/od_pp
 *     web/console.html
 */
namespace AppPaths {

namespace Dir {
constexpr char Data[] = "data";
constexpr char Logs[] = "logs";
constexpr char Inference[] = "inference";
constexpr char InferenceOutput[] = "output";
constexpr char Param[] = "param";
constexpr char Model[] = "model";
constexpr char OdPp[] = "od_pp";
constexpr char OdResultsDir[] = "od_results";
} // namespace Dir

namespace File {
constexpr char AppLog[] = "app.log";
constexpr char TotalPassengers[] = "total_num.txt";
constexpr char OdPpDone[] = "od_pp_done.txt";
constexpr char OdCanDone[] = "od_can_done.txt";
constexpr char OdCanStateFileName[] = "od_can.state";
constexpr char OdPpSuccessFileName[] = "2.txt";
constexpr char StationFlowLogPrefix[] = "station_flow_";
constexpr char TuohuaTripSxx[] = "tuohua_trip_sxx.txt";
constexpr char AppConfigYaml[] = "config.yaml";
constexpr char CountGeometryYaml[] = "count_geometry.yaml";
} // namespace File

namespace Device {
constexpr char Rs485[] = "ttyS6";
constexpr char Camera0[] = "video11";
constexpr char Camera3[] = "video14";
constexpr char Can[] = "can0";
} // namespace Device

QString appRoot();
QString dataRoot();
QString joinPath(const QString &base, const QString &name);

QString logsDir();
QString paramDir();
QString modelDir();
QString passengerImageRootDir();
/** 本地数据保留天数 */
int dataRetentionDays();
QString inferenceOutputDir();
QString appLogFile();
/** 两次 T-Box 时间帧最大间隔（毫秒），超过视为离线、不可发 CAN */
int tboxTimeMaxGapMs();
/** 终点站判定后未收到「下一站」的超时（毫秒），默认 5 分钟；见 param/config.yaml */
int terminalNextStopTimeoutMs();

QString appConfigYamlPath();
QString countGeometryYamlPath();
QString totalPassengerFile();
/** 拓华上一趟已建目录时的上下行：单行 0 或 1，覆盖写入 */
QString tuohuaTripDirectionFile();

QString frontRknnModelPath();
QString rearRknnModelPath();
QString inferenceBackendName();
QString odResultsRoot(); // <app>/od_pp/od_results/（与 od_pp 可执行文件同级）
QString odPpDir();
QString odPpExecutable();
QString odPpDoneFile();
QString odCanDoneFile();
QString odCanStateFile(const QString &tripFolderName);
QString odPpSuccessFile(const QString &tripFolderName); // …/od_results/<趟次>/2.txt

QString devPath(const QString &devName);
QString rs485Device();
QString camera0Device();
QString camera3Device();
/** 后路相对前路启动延迟（毫秒） */
int rearCameraStartDelayMs();
/** 采集目标帧率 */
int captureFps();
QString canInterface();

float inferConfThreshold();
int inferFrameSkip();
int inferWarmupMs();
quint16 webSocketPort();
int webStatusBroadcastIntervalMs();

bool ensureDir(const QString &absoluteDir);
void ensureLayout();

} // namespace AppPaths

#endif // APPPATHS_H
