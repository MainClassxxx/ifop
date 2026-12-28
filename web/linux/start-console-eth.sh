#!/bin/bash
# Ethernet direct connect (no adb). Opens console.html in this folder via file://
#
# Usage:
#   ./start-console-eth.sh
#   ./start-console-eth.sh --host 11.11.11.11 --port 8081

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONSOLE_HTML="$SCRIPT_DIR/console.html"

BOARD_HOST="${BOARD_HOST:-11.11.11.11}"
BOARD_PORT="${BOARD_PORT:-8081}"

usage() {
    cat <<EOF
Usage: $0 [options]

Direct Ethernet (default board 11.11.11.11, no adb, no local HTTP server)

Options:
  -H, --host IP     Board IP (default 11.11.11.11)
  -p, --port PORT   WebSocket port (default 8081)
  -h, --help        Show help

Environment: BOARD_HOST, BOARD_PORT
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        -H|--host) BOARD_HOST="${2:-}"; shift 2 ;;
        -p|--port) BOARD_PORT="${2:-}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown argument: $1" >&2; usage; exit 1 ;;
    esac
done

die() { echo "[start-console-eth] ERROR: $*" >&2; exit 1; }

[ -f "$CONSOLE_HTML" ] || die "console.html not found: $CONSOLE_HTML"

if command -v ping >/dev/null 2>&1; then
    if ! ping -c 1 -W 2 "$BOARD_HOST" >/dev/null 2>&1; then
        echo "[start-console-eth] WARN: ping $BOARD_HOST failed - check cable, IP, firewall"
    fi
fi

file_uri() {
    local path="$1"
    if command -v python3 >/dev/null 2>&1; then
        python3 -c "import pathlib; print(pathlib.Path('''${path}''').as_uri())"
        return
    fi
    echo "file://${path}"
}

# xdg-open 常复用已打开的 file:// 标签且不刷新，复制一份带时间戳的临时文件强制加载新页面
CACHE_BUST=$(date +%s)
TMP_DIR="${TMPDIR:-/tmp}"
TMP_HTML="${TMP_DIR}/ifop-console-${CACHE_BUST}.html"
cp "$CONSOLE_HTML" "$TMP_HTML"
find "$TMP_DIR" -maxdepth 1 -name 'ifop-console-*.html' -mtime +1 -delete 2>/dev/null || true

CONSOLE_URI="$(file_uri "$TMP_HTML")#host=${BOARD_HOST}&port=${BOARD_PORT}&v=${CACHE_BUST}"

echo "[start-console-eth] Board: ${BOARD_HOST}:${BOARD_PORT} (direct Ethernet, no adb)"
echo "[start-console-eth] WebSocket: ws://${BOARD_HOST}:${BOARD_PORT}/"
echo "[start-console-eth] Page: ${CONSOLE_HTML}"
echo "[start-console-eth] URI: ${CONSOLE_URI}"
echo "[start-console-eth] 若仍看到旧页面：关掉旧标签后重跑，或 Ctrl+Shift+R 强制刷新"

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

if open_browser "$CONSOLE_URI"; then
    echo "[start-console-eth] Browser opened"
else
    echo "[start-console-eth] Could not open browser. Open manually:"
    echo "  $CONSOLE_URI"
fi
