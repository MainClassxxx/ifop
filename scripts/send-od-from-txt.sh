#!/usr/bin/env bash
# 将 od_pp 输出的 2.txt 通过 cansend 发送到 can0
# 用法: ./scripts/send-od-from-txt.sh [2.txt路径] [can接口]
set -euo pipefail

TXT="${1:-od_pp/od_results/2.txt}"
IFACE="${2:-can0}"

if [[ ! -f "$TXT" ]]; then
  echo "文件不存在: $TXT" >&2
  exit 1
fi

to_hex() {
  python3 - "$1" <<'PY'
import re, sys
line = sys.argv[1]
m = re.match(r"od_info[12]:\s*\[(.*)\]", line.strip())
if not m:
    sys.exit(1)
parts = [int(x.strip()) for x in m.group(1).split(",") if x.strip()]
print("".join(f"{b:02X}" for b in parts))
PY
}

pending1=""
while IFS= read -r line || [[ -n "$line" ]]; do
  line="${line//$'\r'/}"
  [[ -z "$line" ]] && continue
  if [[ "$line" == od_info1:* ]]; then
    pending1="$(to_hex "$line")"
    continue
  fi
  if [[ "$line" == od_info2:* && -n "$pending1" ]]; then
    hex2="$(to_hex "$line")"
    echo "cansend $IFACE 18F72C87#${pending1}"
    cansend "$IFACE" "18F72C87#${pending1}"
    echo "cansend $IFACE 18F72D87#${hex2}"
    cansend "$IFACE" "18F72D87#${hex2}"
    pending1=""
    sleep 5
  fi
done < "$TXT"

echo "完成: $TXT"
