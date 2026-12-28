#!/bin/bash
# 一键 adb 端口转发 + 打开 Web 控制台（Linux）
#
# 用法:
#   ./start-console.sh
#   LOCAL_PORT=8082 REMOTE_PORT=8081 ./start-console.sh
#   ./start-console.sh --device <serial>
#
# 前提: 板端 ifop_module 已运行，且 param/config.yaml 中 web.port 与 REMOTE_PORT 一致。

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONSOLE_HTML="$SCRIPT_DIR/console.html"

LOCAL_PORT="${LOCAL_PORT:-8081}"
REMOTE_PORT="${REMOTE_PORT:-8081}"
HTTP_PORT="${HTTP_PORT:-9880}"
ADB="${ADB:-adb}"
ADB_SERIAL=""
KEEP_OPEN=1
HTTP_PID=""

usage() {
    cat <<EOF
用法: $0 [选项]

选项:
  -l, --local-port PORT    本机端口（默认 8081）
  -r, --remote-port PORT   板端 WebSocket 端口（默认 8081）
  -d, --device SERIAL      adb 设备序列号
  -q, --quit-after-open    打开浏览器后立即退出（保留 adb forward）
  -h, --help               显示帮助

环境变量: LOCAL_PORT, REMOTE_PORT, HTTP_PORT, ADB
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        -l|--local-port) LOCAL_PORT="${2:-}"; shift 2 ;;
        -r|--remote-port) REMOTE_PORT="${2:-}"; shift 2 ;;
        -d|--device) ADB_SERIAL="${2:-}"; shift 2 ;;
        -q|--quit-after-open) KEEP_OPEN=0; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "未知参数: $1" >&2; usage; exit 1 ;;
    esac
done

adb_cmd() {
    if [ -n "$ADB_SERIAL" ]; then
        "$ADB" -s "$ADB_SERIAL" "$@"
    else
        "$ADB" "$@"
    fi
}

die() { echo "[start-console] 错误: $*" >&2; exit 1; }

[ -f "$CONSOLE_HTML" ] || die "未找到 $CONSOLE_HTML"

command -v "$ADB" >/dev/null 2>&1 || die "未找到 adb，请安装 Android platform-tools 并加入 PATH"

mapfile -t devices < <(adb_cmd devices | awk 'NR>1 && $2=="device" {print $1}')
if [ "${#devices[@]}" -eq 0 ]; then
    die "未检测到 adb 设备。请 USB/网络连接开发板并开启 adb debugging"
fi
if [ -z "$ADB_SERIAL" ]; then
    ADB_SERIAL="${devices[0]}"
    if [ "${#devices[@]}" -gt 1 ]; then
        echo "[start-console] 检测到多台设备，使用: $ADB_SERIAL"
        echo "[start-console] 指定设备: $0 --device <serial>"
    fi
else
    printf '%s\n' "${devices[@]}" | grep -qx "$ADB_SERIAL" || die "设备不可用: $ADB_SERIAL"
fi

echo "[start-console] 设备: $ADB_SERIAL"
echo "[start-console] 转发: localhost:${LOCAL_PORT} -> 板端:${REMOTE_PORT}"

adb_cmd forward --remove "tcp:${LOCAL_PORT}" >/dev/null 2>&1 || true
adb_cmd forward "tcp:${LOCAL_PORT}" "tcp:${REMOTE_PORT}"

stop_http_server() {
    if [ -n "$HTTP_PID" ] && kill -0 "$HTTP_PID" 2>/dev/null; then
        kill "$HTTP_PID" 2>/dev/null || true
        wait "$HTTP_PID" 2>/dev/null || true
    fi
    HTTP_PID=""
}

cleanup() {
    echo
    stop_http_server
    echo "[start-console] 移除端口转发 tcp:${LOCAL_PORT}"
    adb_cmd forward --remove "tcp:${LOCAL_PORT}" >/dev/null 2>&1 || true
}
if [ "$KEEP_OPEN" -eq 1 ]; then
    trap cleanup INT TERM EXIT
fi

start_http_server() {
    command -v python3 >/dev/null 2>&1 || return 1
    # 禁止缓存：否则浏览器会复用旧标签/旧 HTML，看起来像「还是老版页面」
    python3 - "$SCRIPT_DIR" "$HTTP_PORT" >/dev/null 2>&1 <<'PY' &
import os
import sys
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

os.chdir(sys.argv[1])
port = int(sys.argv[2])

class NoCacheHandler(SimpleHTTPRequestHandler):
    def log_message(self, fmt, *args):
        return

    def end_headers(self):
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0")
        self.send_header("Pragma", "no-cache")
        self.send_header("Expires", "0")
        super().end_headers()

try:
    ThreadingHTTPServer(("127.0.0.1", port), NoCacheHandler).serve_forever()
except OSError:
    sys.exit(1)
PY
    HTTP_PID=$!
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        if python3 -c "import urllib.request; urllib.request.urlopen('http://127.0.0.1:${HTTP_PORT}/console.html')" >/dev/null 2>&1; then
            return 0
        fi
        if ! kill -0 "$HTTP_PID" 2>/dev/null; then
            HTTP_PID=""
            return 1
        fi
        sleep 0.2
    done
    stop_http_server
    return 1
}

build_console_uri() {
    local cache_bust
    cache_bust=$(date +%s)
    if start_http_server; then
        CONSOLE_URI="http://127.0.0.1:${HTTP_PORT}/console.html?host=127.0.0.1&port=${LOCAL_PORT}&v=${cache_bust}"
        return 0
    fi
    # file:// 下 ?query 常被浏览器丢弃，用 #hash 传 host/port；v= 避免复用旧标签
    local file_uri
    file_uri=$(python3 -c "import pathlib; print(pathlib.Path('''${CONSOLE_HTML}''').as_uri())" 2>/dev/null) \
        || file_uri="file://${CONSOLE_HTML}"
    CONSOLE_URI="${file_uri}#host=127.0.0.1&port=${LOCAL_PORT}&v=${cache_bust}"
    return 0
}

open_browser() {
    local uri="$1"
    if command -v xdg-open >/dev/null 2>&1; then
        xdg-open "$uri" >/dev/null 2>&1 &
        return 0
    fi
    for browser in google-chrome chromium chromium-browser firefox; do
        if command -v "$browser" >/dev/null 2>&1; then
            "$browser" "$uri" >/dev/null 2>&1 &
            return 0
        fi
    done
    return 1
}

build_console_uri
console_uri="$CONSOLE_URI"

if open_browser "$console_uri"; then
    echo "[start-console] 已打开浏览器（已带防缓存参数，请不要用旧标签）"
    if [ -n "$HTTP_PID" ]; then
        echo "[start-console] 本地页面: $console_uri"
    fi
    echo "[start-console] 若仍是旧页面：关掉旧标签后重跑脚本，或 Ctrl+Shift+R 强制刷新"
else
    echo "[start-console] 未能自动打开浏览器，请手动访问:"
    echo "  $console_uri"
fi

echo "[start-console] WebSocket: ws://127.0.0.1:${LOCAL_PORT}/"

if [ "$KEEP_OPEN" -eq 0 ]; then
    echo "[start-console] adb forward 已建立（脚本退出后仍有效，直至 adb 断开）"
    exit 0
fi

echo "[start-console] 按 Ctrl+C 停止并移除端口转发"
while true; do sleep 3600; done
