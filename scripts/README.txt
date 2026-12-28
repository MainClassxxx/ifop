ifop_module 辅助脚本（均在仓库 scripts/ 目录）

can-init.sh
  配置 CAN 接口（默认 can0 @ 250k）。deploy-service.sh 与 systemd 单元会调用。
  用法: sudo ./scripts/can-init.sh [can0]

deploy-service.sh
  将构建输出复制到 /opt/ifop_module 并注册 systemd 开机自启（板端 root 执行）。
  用法: sudo ./scripts/deploy-service.sh --source build/rv1126b_all-Debug

run-board-rknn.sh
  开发快捷启动：定位 build 输出目录并以 sudo 运行 ifop_module。
  运行参数见 param/config.yaml；无本地窗口，仅 Web JPEG 推流。

send-od-from-txt.sh
  从 od_pp/2.txt 读取 OD 结果并通过 CAN 发送（联调/补发用，需 candump/cansend 环境）。
