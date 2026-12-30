#!/bin/sh
# 只查询 linuxptp，保留端口角色和原始偏移，避免把收到报文误判为时钟锁定。
set -eu
exec pmc -u -b 0 -t 1 -s "${1:-/var/run/ptp4lro}" \
    "GET PORT_DATA_SET" "GET TIME_STATUS_NP" "GET PORT_STATS_NP"
