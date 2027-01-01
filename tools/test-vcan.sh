#!/bin/sh
# 只在一次性命名空间中创建 vcan，测试本身以调用者身份运行。
set -eu
if [ "$(id -u)" = 0 ]; then
    echo "Invoke as an unprivileged user with sudo access." >&2
    exit 1
fi
binary=${1:-build/tbox}
if [ "$#" -gt 0 ]; then
    shift
fi
exec sudo -n unshare --net --mount --propagation private -- /bin/sh -ec '
    mount -t sysfs -o nosuid,nodev,noexec sysfs /sys
    ip link add vcan0 type vcan
    ip link add vcan1 type vcan
    ip link add vcan2 type vcan
    ip link set vcan2 up
    ip link set lo up
    ip link set vcan1 mtu 72
    ip link set vcan0 mtu 72
    ip link set vcan0 up
    ip link set vcan1 up
    if [ "${4:-}" = "--fault-bench" ]; then
        uid=$1 gid=$2 binary=$3
        shift 4
        exec setpriv --reuid="$uid" --regid="$gid" --clear-groups --no-new-privs \
             python3 -B tests/integration/fault_bench.py "$binary" --vcan "$@"
    fi
    setpriv --reuid="$1" --regid="$2" --clear-groups --no-new-privs \
         python3 tests/integration/test_vcan.py "$3"
    mount -t tmpfs -o nosuid,nodev,noexec tmpfs /run
    install -d -m 0700 -o "$1" -g "$2" /run/starhub
    setpriv --reuid="$1" --regid="$2" --clear-groups --no-new-privs \
         python3 tests/integration/test_hotplug.py "$3" &
    child=$!
    wait_for_marker() {
        retries=500
        while [ ! -f "/run/starhub/$1" ]; do
            kill -0 "$child" || return 1
            retries=$((retries - 1))
            [ "$retries" -gt 0 ] || return 1
            sleep 0.02
        done
    }
    wait_for_marker ready
    ip link del vcan1
    wait_for_marker isolated
    ip link add vcan1 type vcan
    ip link set vcan1 mtu 72
    ip link set vcan1 up
    wait "$child"
    if [ -x "$(dirname "$3")/test_slow_io" ]; then
        exec setpriv --reuid="$1" --regid="$2" --clear-groups --no-new-privs \
             python3 tests/integration/test_pressure.py "$(dirname "$3")/test_slow_io" --vcan
    fi
' sh "$(id -u)" "$(id -g)" "$binary" "$@"
