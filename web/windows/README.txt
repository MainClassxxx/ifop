Windows Web 控制台

文件:
  console.html           网口页面，默认连 ws://11.11.11.11:8081/
  console-adb.html       ADB 页面，默认连 ws://127.0.0.1:8081/
  start-console-eth.bat  打开 console.html（不用 adb）
  start-console.bat      做 adb 端口转发 8081，然后打开 console-adb.html

网口:
  双击 start-console-eth.bat
  开发板 IP 默认 11.11.11.11，板端 ifop_module 需已运行。

ADB:
  双击 start-console.bat
  窗口不要关，关掉会取消端口转发。
  若页面是旧的，关掉旧标签再运行，或 Ctrl+F5。
