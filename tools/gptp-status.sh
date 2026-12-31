#!/bin/sh
# 只查询 linuxptp，保留端口角色和原始偏移，避免把收到报文误判为时钟锁定。
set -eu
case "${2:-gptp}" in
    gptp) profile=1 ;;
    ptp) profile=0 ;;
    *) echo "expected gptp or ptp" >&2; exit 2 ;;
esac
exec pmc -u -b 0 -t "$profile" -s "${1:-/var/run/ptp4lro}" \
    "GET PORT_DATA_SET" "GET TIME_STATUS_NP" "GET PORT_STATS_NP"
