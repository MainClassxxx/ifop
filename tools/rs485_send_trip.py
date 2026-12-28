#!/usr/bin/env python3
"""向本程序发送 RS485 完整行程测试帧。

用法:
  python3 rs485_send_trip.py tuohua /dev/ttyUSB0
  python3 rs485_send_trip.py bastong /dev/ttyUSB0

发送前请在板端 data/ 写入波特率/协议（见 docs/RS485_CAN_TEST.md）。
"""

import sys
import time

try:
    import serial
except ImportError:
    print("需要 pyserial: pip install pyserial")
    sys.exit(1)

from generate_protocol_test_frames import (
    build_bastong_cmd11,
    build_bastong_station,
    build_tuohua_cmd03,
    build_tuohua_cmd04,
)


def send_frames(port: str, baud: int, frames: list[bytes], delay: float = 1.5) -> None:
    ser = serial.Serial(port, baud, timeout=1)
    for i, frame in enumerate(frames, 1):
        ser.write(frame)
        print(f"[{i}/{len(frames)}] TX {len(frame)}B: {frame.hex(' ').upper()}")
        time.sleep(delay)
    ser.close()


def tuohua_trip() -> list[bytes]:
    return [
        build_tuohua_cmd03(0x01, 2, 0x01),
        build_tuohua_cmd03(0x01, 3, 0x02),
        build_tuohua_cmd03(0x01, 3, 0x01),
        build_tuohua_cmd03(0x01, 4, 0x02),
        build_tuohua_cmd04(),
    ]


def bastong_trip() -> list[bytes]:
    return [
        build_bastong_station(0xA1, 0, 1, "起点站 到了", "We are arriving at Origin"),
        build_bastong_station(0xA2, 0, 2, "人民广场 到了", "We are arriving at Renmin Square"),
        build_bastong_station(0xA5, 0, 3, "下一站 中山公园", "Next Stop is Zhongshan Park"),
        build_bastong_station(0xA3, 0, 3, "中山公园 到了", "We are arriving at Zhongshan Park"),
        build_bastong_station(0xA6, 0, 4, "下一站 某某路", "Next Stop is Some Road"),
        build_bastong_cmd11(),
    ]


def main() -> None:
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    proto = sys.argv[1].lower()
    port = sys.argv[2]
    if proto in ("tuohua", "7e", "th"):
        send_frames(port, 19200, tuohua_trip())
    elif proto in ("bastong", "a5", "bs"):
        send_frames(port, 9600, bastong_trip())
    else:
        print("协议应为 tuohua 或 bastong")
        sys.exit(1)


if __name__ == "__main__":
    main()
