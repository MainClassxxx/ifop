#!/usr/bin/env python3
"""生成 RS485 拓华/巴士通联调测试帧（与 rs485bastongprotocol / rs485tuohuaprotocol 组帧规则一致）。"""

from __future__ import annotations


def tuohua_crc8(data: bytes) -> int:
    poly = 0x97
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ poly) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def build_tuohua_cmd03(up_raw: int, station: int, arrive_flag: int = 0x01) -> bytes:
    """
    拓华 cmd03：7E A0, byte[10]=上下行原值, byte[18]=到站1/下一站2, byte[22]=站序
    up_raw: 0x01=上行→0, 0x02=下行→1
    """
    payload = bytearray(16)
    payload[3] = up_raw & 0xFF
    payload[11] = arrive_flag & 0xFF
    payload[15] = station & 0xFF
    header = bytes([0x7E, 0xA0, 0x01, 0x03, 0x03, 0x00, len(payload)])
    body = header[3:] + payload
    return header + payload + bytes([tuohua_crc8(body), 0x7F])


def build_tuohua_cmd04() -> bytes:
    """拓华 AnnounceInfoPrc cmd04：线路结束（状态机要求当前站序≠1）。"""
    payload = bytes(8)
    header = bytes([0x7E, 0xA0, 0x01, 0x04, 0x03, 0x00, len(payload)])
    body = header[3:] + payload
    return header + payload + bytes([tuohua_crc8(body), 0x7F])


def build_bastong_cmd11(station: int = 0, direction: int = 0) -> bytes:
    """巴士通 cmd11：05 01 11。短帧读 byte11/12；站序 0 时状态机回退当前 zdxh。"""
    return bytes([
        0xA5, 0x5A, 0x0D, 0x00,
        0x05, 0x01, 0x11, 0x00, 0x00,
        0x00, 0x01, direction & 0xFF, station & 0xFF,
    ])


def build_bastong_cmd01() -> bytes:
    """巴士通 cmd01：05 01 01 → 上下行切换并进换程。无站序，状态机用当前 zdxh。"""
    return bytes([
        0xA5, 0x5A, 0x0D, 0x00,
        0x05, 0x01, 0x01, 0x00, 0x00,
        0x00, 0x02, 0x00, 0x00,
    ])


def build_bastong_station(seq: int, direction: int, station: int,
                          text_cn: str, text_en: str) -> bytes:
    """direction: 0=上行, 1=下行。程序不校验 CRC16，末两字节填 00 00。"""
    text = text_cn.encode("gbk") + b"\x00" + text_en.encode("ascii") + b"\x00"
    frame = bytearray([
        0xA5, 0x5A, 0x00, 0x00,
        0x05, 0x01, 0x02, 0x00, 0x00,
        seq & 0xFF, 0x01, direction & 0xFF, station & 0xFF, 0x00, 0x01,
    ])
    frame += text
    frame += b"\x00\x00"
    total = len(frame)
    frame[2] = total & 0xFF
    frame[3] = (total >> 8) & 0xFF
    return bytes(frame)


def hex_line(label: str, data: bytes) -> str:
    return f"{label}: {data.hex(' ').upper()}"


def main() -> None:
    print("=== 拓华 @ 19200（7E A0：到站采集 / 下一站发送）===")
    print(hex_line("  cmd03 起点 上行 站1 到站", build_tuohua_cmd03(0x01, 1, 0x01)))
    print(hex_line("  cmd03 上行 下一站 站2", build_tuohua_cmd03(0x01, 2, 0x02)))
    print(hex_line("  cmd03 上行 站2 到站", build_tuohua_cmd03(0x01, 2, 0x01)))
    print(hex_line("  cmd03 上行 下一站 站3", build_tuohua_cmd03(0x01, 3, 0x02)))
    print(hex_line("  cmd03 上行 站3 到站", build_tuohua_cmd03(0x01, 3, 0x01)))
    print(hex_line("  cmd03 下行 站2 到站", build_tuohua_cmd03(0x02, 2, 0x01)))
    print(hex_line("  cmd04 线路结束", build_tuohua_cmd04()))

    print("\n=== 巴士通 @ 9600（完整行程）===")
    bastong_trip = [
        ("起点 上行 站1（到了）", 0xA1, 0, 1, "起点站 到了", "We are arriving at Origin"),
        ("到站 上行 站2", 0xA2, 0, 2, "人民广场 到了", "We are arriving at Renmin Square"),
        ("到站 上行 站3", 0xA3, 0, 3, "中山公园 到了", "We are arriving at Zhongshan Park"),
        ("下一站 站3", 0xA6, 0, 4, "下一站 某某路", "Next Stop is Some Road"),
        ("cmd11 线路结束", None, None, None, None, None),
    ]
    for label, seq, d, st, cn, en in bastong_trip:
        if cn is None:
            frame = build_bastong_cmd11()
        else:
            frame = build_bastong_station(seq, d, st, cn, en)
        print(hex_line(f"  {label} len={len(frame)}", frame))
    print(hex_line("  cmd01 上下行切换", build_bastong_cmd01()))


if __name__ == "__main__":
    main()
