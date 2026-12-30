"""Two unprivileged processes run on opposite ends of an isolated VLAN."""
import os
from pathlib import Path
import socket
import sys
import time

from host import run, send, service
from test_ethernet import check_offer, find_service, hello, request, snapshot

folder = Path("/run/ncu")
secret = folder / "secoc"
ready = folder / "ready"
done = folder / "done"
address = "10.77.0.1"
port = 30509


def wait_for(marker):
    for _ in range(300):
        if marker.exists():
            return
        time.sleep(0.05)
    raise TimeoutError(marker.name)


def server():
    secret.write_bytes(os.urandom(32))
    secret.chmod(0o600)
    options = dict(NCU_VLAN_IFACE="ncu0.42", NCU_SOMEIP_PORT=str(port),
                   NCU_SD_PORT="30490", NCU_SECOC_KEY_FILE=str(secret))
    run("", 1, NCU_BACKEND="service", NCU_VLAN_ID="43", **options)
    with service(NCU_VLAN_ID="42", **options) as peer:
        send(peer, "IGN 1")
        send(peer, "CAN A 126#5000")
        ready.touch()
        wait_for(done)
        stats = send(peer, "ETH")
        assert "served=1 " in stats and "offers=1 " in stats, stats
        print(stats)


def client():
    wait_for(ready)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sd:
        sd.settimeout(3)
        sd.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("10.77.0.2"))
        sd.sendto(find_service, ("239.192.0.1", 30490))
        data, source = sd.recvfrom(256)
        assert source == (address, 30490)
        check_offer(data, address, port)
    with socket.create_connection((address, port), timeout=3) as sock:
        key = secret.read_bytes()
        nonce = hello(sock)
        sock.sendall(request(key, nonce, 0, 1))
        assert snapshot(sock, key, nonce, 0, 1)[1] == 80
    done.touch()


if __name__ == "__main__":
    (server if sys.argv[2] == "server" else client)()
