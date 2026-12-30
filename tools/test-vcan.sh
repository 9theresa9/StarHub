#!/bin/sh
# 只在一次性命名空间中创建 vcan，测试本身以调用者身份运行。
set -eu
if [ "$(id -u)" = 0 ]; then
    echo "Invoke as an unprivileged user with sudo access." >&2
    exit 1
fi
exec sudo -n unshare --net --mount --propagation private -- /bin/sh -ec '
    mount -t sysfs -o nosuid,nodev,noexec sysfs /sys
    ip link add vcan0 type vcan
    ip link add vcan1 type vcan
    ip link set vcan0 mtu 72
    ip link set vcan0 up
    ip link set vcan1 up
    exec setpriv --reuid="$1" --regid="$2" --clear-groups --no-new-privs \
         python3 tests/integration/test_vcan.py "$3"
' sh "$(id -u)" "$(id -g)" "${1:-build/gateway}"
