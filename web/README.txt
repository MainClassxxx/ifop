Web 远程控制台静态页面。

- `console.html` — 连接板端 WebSocket，查看状态/日志/视频、调节检测框
- `linux/start-console.sh` — Linux 一键 adb forward + 打开控制台
- `linux/start-console-eth.sh` — Linux 网线直连（默认 11.11.11.11，无需 adb）
- `windows/start-console.bat` — Windows 一键 adb forward + 打开控制台
- `windows/start-console-eth.bat` — Windows 网线直连（默认 11.11.11.11，无需 adb）

用法（编译后 build 目录内已有 `web/` 副本）：

```text
file:///path/to/build/rv1126b_all-Debug/web/console.html?host=<板子IP>&port=8081
```

或在源码目录直接打开本文件，URL 参数 `host` / `port` 指向运行中的程序。

---

方式一：网线直连（推荐，无需 adb）

PC 与开发板用网线互通，开发板 IP 默认 11.11.11.11，板端 ifop_module 已运行。

```text
# Linux
chmod +x web/linux/start-console-eth.sh
./web/linux/start-console-eth.sh

# 指定 IP / 端口
./web/linux/start-console-eth.sh --host 11.11.11.11 --port 8081

# Windows（双击或 cmd）
web\windows\start-console-eth.bat

web\windows\start-console-eth.bat --host 11.11.11.11 --port 8081
```

浏览器将直连 `ws://11.11.11.11:8081/`（不经 localhost 转发）。
脚本用 file:// 打开**同目录**下的 console.html（#host=…&port=…），无需 python / 127.0.0.1 HTTP 服务。

也可手动在浏览器地址栏打开（将路径换成你的实际目录）：

```text
file:///D:/path/to/web/windows/console.html#host=11.11.11.11&port=8081
```

---

方式二：adb 连接（USB / 网络 adb）

```text
# Linux
./web/linux/start-console.sh

# Windows（双击或 cmd）
web\windows\start-console.bat
```

脚本会执行 `adb forward tcp:8081 tcp:8081`，并通过本地 HTTP（默认 9880）或 file://#hash 打开 console.html（host=127.0.0.1）。
板端 web.port 非 8081 时加参数 `--remote-port <端口>`。
