Linux 一键连接开发板 Web 控制台

文件:
  start-console.sh       — adb forward + 打开 **本目录** console.html
  start-console-eth.sh   — 网线直连（默认 11.11.11.11，无需 adb）
  console.html           — 含 app / can_rx / can_tx / rs485_rx 四通道，每 400ms 轮询 get_logs

---

网线直连（推荐）

前提:
  1. PC 与开发板网线互通（开发板 IP 默认 11.11.11.11）
  2. 板端 ifop_module 已运行，web.port 默认 8081
  3. 无需 adb

用法:
  chmod +x start-console-eth.sh
  ./start-console-eth.sh

  ./start-console-eth.sh --host 11.11.11.11 --port 8081

说明:
  浏览器直连 ws://11.11.11.11:8081/；脚本用 file:// 打开同目录 console.html（#host=…&port=…）。
  无需 python、无需 127.0.0.1 HTTP 服务。

---

adb 连接

前提:
  1. 已安装 adb（Android platform-tools）
  2. 开发板 adb 已连接（adb devices 可见 device）
  3. 板端 ifop_module 已运行（含 get_logs 支持），web.port 默认 8081

用法:
  chmod +x start-console.sh
  ./start-console.sh

说明:
  脚本会先 adb forward，再用本地 HTTP（默认 9880）打开 console.html；无 python 时用 file://#host=…。
  修改 console.html 后请重新运行本脚本。浏览器常复用旧标签不刷新，请关掉旧标签或 Ctrl+Shift+R。
  视频画面上的 IN 箭头由板端程序绘制，只更新网页不够，需要重新编译部署 ifop_module。
  CAN/RS485 日志通过 get_logs 自动拉取，无需点「手动同步」。
