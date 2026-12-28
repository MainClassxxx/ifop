#!/bin/bash
# 板端启动脚本：使用系统 /usr/lib/librk/librknnrt.so
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="$(cd "$SCRIPT_DIR/../build/rv1126b_qt5_15_8-Debug/deploy/bin" 2>/dev/null && pwd || true)"
if [ -z "$BIN_DIR" ] || [ ! -x "$BIN_DIR/ifop_module" ]; then
    BIN_DIR="$(cd "$SCRIPT_DIR/.." && pwd)/build/rv1126b_qt5_15_8-Debug/deploy/bin"
fi

cd "$BIN_DIR"
export QT_XCB_GL_INTEGRATION=none
# 运行参数见 param/config.yaml；可选环境变量:
#   APP_CONFIG=/path/to/config.yaml
#   TERMINAL_NEXTSTOP_TIMEOUT_MS=300000
#   OD_PP_BIN=/path/to/od_pp
export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-offscreen}"

echo "[run-board-rknn] cwd=$PWD"
echo "[run-board-rknn] 使用 sudo 访问 NPU（与官方 demo 一致）"
exec sudo -E ./ifop_module "$@"
