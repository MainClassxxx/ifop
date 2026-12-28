#!/bin/sh
# SocketCAN 初始化（250 kbps）。RK3576/RK CANFD 控制器需显式 fd on/off，否则 up 会 Invalid argument
# 用法: sudo ./can-init.sh [can0]
IFACE="${1:-can0}"
BITRATE="${BITRATE:-250000}"
DBITRATE="${DBITRATE:-2000000}"

echo "=== ip link (before) ==="
ip -details link show "$IFACE" 2>&1 || { echo "接口 $IFACE 不存在"; exit 1; }

ip link set "$IFACE" down 2>/dev/null || true

try_mode() {
    echo ""
    echo ">>> try: ip link set $IFACE type can $*"
    if ! ip link set "$IFACE" type can "$@"; then
        return 1
    fi
    echo ">>> ip link set $IFACE up"
    if ip link set "$IFACE" up; then
        echo "=== ip link (after) ==="
        ip -details link show "$IFACE"
        echo "OK: $IFACE up ($*)"
        exit 0
    fi
    return 1
}

# 1) 经典 CAN（与本项目 8 字节帧一致，优先）
try_mode bitrate "$BITRATE" fd off && exit 0
try_mode bitrate "$BITRATE" sample-point 0.875 fd off && exit 0

# 2) CAN FD（若硬件仅支持 FD 模式）
try_mode bitrate "$BITRATE" dbitrate "$DBITRATE" fd on restart-ms 100 && exit 0
try_mode bitrate "$BITRATE" sample-point 0.875 dbitrate "$DBITRATE" fd on restart-ms 100 && exit 0

echo ""
echo "FAILED: 所有模式均无法 up，请检查 dmesg 与接线"
ip -details link show "$IFACE" 2>&1 || true
exit 1
