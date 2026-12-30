#!/bin/sh
# 独立的网络、挂载和 PID 命名空间。退出时一并释放子进程、网卡和测试密钥。
set -eu
if [ "$(id -u)" = 0 ]; then
    echo "Invoke as an unprivileged user with sudo access." >&2
    exit 1
fi
exec sudo -n unshare --net --mount --propagation private --pid --fork --kill-child --mount-proc \
    /bin/bash -seu -- "$(id -u)" "$(id -g)" "${1:-build/tbox}" <<'NS'
mount -t tmpfs -o nosuid,nodev,noexec tmpfs /run
install -d -m 0700 -o "$1" -g "$2" /run/ncu
unshare --net sleep 90 &
peer=$!
for i in {1..100}; do
    if [ "$(readlink /proc/self/ns/net)" != "$(readlink /proc/$peer/ns/net)" ]; then break; fi
    sleep 0.02
done
test "$(readlink /proc/self/ns/net)" != "$(readlink /proc/$peer/ns/net)"
remote=(nsenter --net="/proc/$peer/ns/net")
user=(setpriv --reuid="$1" --regid="$2" --clear-groups --no-new-privs)
ip link add ncu0 type veth peer name car0
ip link set car0 netns "$peer"
ip link set lo up
ip link set ncu0 up
ip link add link ncu0 name ncu0.42 type vlan id 42
ip addr add 10.77.0.1/24 dev ncu0.42
ip link set ncu0.42 up
"${remote[@]}" ip link set lo up
"${remote[@]}" ip link set car0 up
"${remote[@]}" ip link add link car0 name car0.42 type vlan id 42
"${remote[@]}" ip addr add 10.77.0.2/24 dev car0.42
"${remote[@]}" ip link set car0.42 up

# 时间协议使用底层链路。禁用系统调时能力，两个实例的管理套接字彼此独立。
ptp=(setpriv --bounding-set=-sys_time ptp4l -f config/linuxptp/gptp-bench.cfg -m -q)
"${ptp[@]}" -i ncu0 --priority1 100 --uds_address /run/ncu-ptp --uds_ro_address /run/ncu-ro >/run/server.log 2>&1 &
"${remote[@]}" "${ptp[@]}" -i car0 --priority1 200 --uds_address /run/car-ptp --uds_ro_address /run/car-ro >/run/client.log 2>&1 &
"${user[@]}" python3 tests/integration/test_vlan.py "$3" server &
ncu=$!
"${remote[@]}" "${user[@]}" python3 tests/integration/test_vlan.py "$3" client
wait "$ncu"
echo "VLAN 42 multicast discovery and authenticated TCP passed"

for i in {1..15}; do
    sleep 1
    if [ -S /run/car-ptp ]; then
        tools/gptp-status.sh /run/car-ptp >/run/status
        if grep -Eq 'ingress_time[[:space:]]+[1-9]' /run/status && grep -Eq 'gmPresent[[:space:]]+true' /run/status; then
            cat /run/status
            echo "gPTP peer observed a grandmaster and Sync ingress"
            exit 0
        fi
    fi
done
cat /run/server.log /run/client.log
cat /run/status || true
exit 1
NS
