运行时工作数据目录（程序启动自动创建子目录）。

| 路径 | 说明 |
|------|------|
| `images/{yyyyMMddHHmm}/` | 每趟行程人头截图与 `HHmm_yyyyMMddHHmm.txt` |
| `logs/app.log` | 运行日志 |
| `logs/station_flow_*.log` | 站点客流与 CAN 状态 |
| `inference/output/total_num.txt` | 车内累计人数 |
| `od_pp_done.txt` | 已处理 od_pp 的趟次列表 |

配置与模型不在 `data/` 下，位于可执行文件同级：

- `param/config.yaml` — 运行参数（首次启动自动生成）
- `param/count_geometry.yaml` — 检测框/计数线（Web 可调）
- `model/head_int8_*.rknn` — RKNN 模型
- `od_pp/od_pp` — OD 后处理工具
- `od_pp/od_results/<趟次名>/2.txt` — od_pp 输出

可通过环境变量 `APP_DATA_DIR` 指定其它 `data/` 根路径。
