#!/bin/bash
# CAN 整车状态联调：门/时间/车速/转向/档位
# 用法: sudo ./can_vehicle_test.sh [can0] [scenario]
# scenario: init | doors | full

IFACE="${1:-can0}"
SCENARIO="${2:-full}"

send() {
  cansend "$IFACE" "$1"
  sleep 0.2
}

case "$SCENARIO" in
  init)
    echo "时间帧 2026-07-06 14:30:00"
    send "18FF0F0F#1A07060E1E000000"
    echo "D档 车速 0"
    send "181528EF#0300000000000000"
    send "0CFE6CEE#0000000000000000"
    ;;
  doors)
    echo "前门开 → 关 → 后门开 → 关"
    send "18FF0F0F#1A07060E1E000000"
    send "180AEF28#0400000000000000"
    sleep 1
    send "180AEF28#0000000000000000"
    sleep 1
    send "180AEF28#1000000000000000"
    sleep 1
    send "180AEF28#0000000000000000"
    ;;
  full)
    echo "=== 完整车辆信息序列 ==="
    send "18FF0F0F#1A07060E1E000000"
    send "181528EF#0300000000000000"
    send "0CFE6CEE#0000000000000000"
    send "180BEF28#0000000000000000"
    sleep 0.5
    echo "车速 30 km/h"
    send "0CFE6CEE#0000000000001E00"
    echo "左转向"
    send "180BEF28#0100000000000000"
    sleep 0.5
    send "180BEF28#0000000000000000"
    echo "双门开"
    send "180AEF28#1400000000000000"
    sleep 1
    echo "全关（触发关门汇总前提）"
    send "180AEF28#0000000000000000"
    ;;
  *)
    echo "未知 scenario: $SCENARIO (init|doors|full)"
    exit 1
    ;;
esac

echo "完成."
