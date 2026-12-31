"""Run under dbus-run-session. No radio or system BlueZ instance is needed."""
import asyncio
import os
import time
import tempfile
from pathlib import Path
from nacl.secret import SecretBox
from test_cloud import endpoint as https_endpoint, provision
from session_contract import Commands, StaleReplies, check_delivery, wait_for

from dbus_next.aio import MessageBus
from dbus_next.constants import PropertyAccess
from dbus_next.service import ServiceInterface, dbus_property, method
from host import service, send


class Device(ServiceInterface):
    trusted = False
    connected = False
    calls = 0

    def __init__(self):
        super().__init__("org.bluez.Device1")

    @dbus_property(access=PropertyAccess.READ)
    def Paired(self) -> "b":
        return True

    @dbus_property(access=PropertyAccess.READ)
    def Trusted(self) -> "b":
        return self.trusted

    @dbus_property(access=PropertyAccess.READ)
    def Blocked(self) -> "b":
        return False

    @dbus_property(access=PropertyAccess.READ)
    def Connected(self) -> "b":
        return self.connected

    @dbus_property(access=PropertyAccess.READ)
    def ServicesResolved(self) -> "b":
        return self.connected

    @method()
    def Connect(self):
        self.calls += 1
        self.connected = True


class Battery(ServiceInterface):
    percent = 12

    def __init__(self):
        super().__init__("org.bluez.Battery1")

    @dbus_property(access=PropertyAccess.READ)
    def Percentage(self) -> "y":
        return self.percent


def exercise(device, battery):
    with service(NCU_BLE="bluez", NCU_BLE_DEVICE="AA:BB:CC:DD:EE:FF", NCU_BLE_ADAPTER="2",
                 DBUS_SYSTEM_BUS_ADDRESS=os.environ["DBUS_SESSION_BUS_ADDRESS"]) as peer:
        def wait_for(state):
            for _ in range(200):
                reply = send(peer, "PERIPHERAL")
                if state in reply:
                    return
                time.sleep(0.05)
            raise AssertionError((state, reply))

        wait_for("BLOCKED")
        assert device.calls == 0
        device.trusted = True
        wait_for("READY battery=12 low=1")
        assert device.calls == 1
        battery.percent = 101
        wait_for("ERROR battery=-1 low=0")
        device.connected = False
        battery.percent = 80
        wait_for("READY battery=80 low=0")
        assert device.calls == 2


class Endpoint(ServiceInterface):
    uuid = "95bda94e-e2ee-40bd-8315-d5c7717006ca"

    def __init__(self):
        super().__init__("org.bluez.GattCharacteristic1")
        self.key = os.urandom(32)
        self.box = SecretBox(self.key)
        self.reply = StaleReplies()
        self.fragments = []
        self.value = b""
        self.corrupt = True

    @dbus_property(access=PropertyAccess.READ)
    def UUID(self) -> "s":
        return self.uuid

    @dbus_property(access=PropertyAccess.READ)
    def MTU(self) -> "q":
        return 23

    @method()
    def WriteValue(self, data: "ay", options: "a{sv}"):
        assert options["type"].value == "request" and 2 < len(data) <= 20
        index, count = data[:2]
        if index == 0:
            self.fragments.clear()
        assert index == len(self.fragments) and index < count
        self.fragments.append(data[2:])
        if len(self.fragments) == count:
            block = b"".join(self.fragments)
            assert block.startswith(b"NCU1") and b"car01" not in block
            request = self.box.decrypt(block[4:]).decode()
            response = self.reply(request).encode()
            self.value = b"NCU1" + self.box.encrypt(response)
            if self.corrupt:
                self.value = self.value[:-1] + bytes([self.value[-1] ^ 1])
                self.corrupt = False
            self.pending = True

    @method()
    def ReadValue(self, options: "a{sv}") -> "ay":
        if self.pending:
            self.pending = False
            return b""
        return self.value


def transport(device, endpoint):
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        for name, data in (("storage", os.urandom(32)), ("gatt", endpoint.key)):
            (root / name).write_bytes(data)
            (root / name).chmod(0o600)
        options = dict(NCU_TRANSPORT="ble", NCU_BLE_DEVICE="AA:BB:CC:DD:EE:FF",
                       NCU_BLE_ADAPTER="2", NCU_BLE_ENDPOINT="service000a/char000b",
                       NCU_DEVICE_ID="car01", NCU_BLE_KEY=str(root / "gatt"),
                       NCU_OUTBOX=str(root / "queue"), NCU_KEY_FILE=str(root / "storage"),
                       DBUS_SYSTEM_BUS_ADDRESS=os.environ["DBUS_SESSION_BUS_ADDRESS"],
                       NCU_MODEM="virtual")
        device.trusted = False
        with service(**options) as peer:
            wait_for(peer, "failures=1", "COMM")
            assert endpoint.corrupt
            device.trusted = True
            wait_for(peer, "failures=2", "COMM")
            assert not endpoint.corrupt and "session=0" in send(peer, "STATUS")
            assert "state=DISABLED" in send(peer, "CERT")
            send(peer, "CERT RELOAD", "REJECTED")
            check_delivery(peer, endpoint.reply, "ble")
            assert "state=DISABLED" in send(peer, "PERIPHERAL")
            assert b"POSITION" not in (root / "queue").read_bytes()
            wait_for(peer, "confirmed=3", "COMM", timeout=17)
            device.trusted = False
            send(peer, "BAT 12100")
            wait_for(peer, "failures=3", "COMM")
            assert "depth=1" in send(peer, "STATUS")

        # 换传输并重启，登录后继续处理未确认的第二条记录。
        provision(root)
        with https_endpoint(root) as (port, inbox):
            with service(NCU_TRANSPORT="https", NCU_CLOUD_PORT=port, NCU_CLOUD_HOST="127.0.0.1",
                         NCU_DEVICE_ID="car01", NCU_OUTBOX=options["NCU_OUTBOX"],
                         NCU_KEY_FILE=options["NCU_KEY_FILE"], NCU_TLS_CA=str(root / "ca.pem"),
                         NCU_TLS_CERT=str(root / "car01.pem"), NCU_TLS_KEY=str(root / "car01.key")) as peer:
                assert inbox.get(timeout=5).endswith(" LOGIN")
                upload = inbox.get(timeout=5)
                assert " UPLOAD 2 0 SUPPLY " in upload and " mv=12100 " in upload, upload
                assert "depth=0" in wait_for(peer, "acked=1")
                assert "transport=https" in send(peer, "COMM")

        device.trusted = True
        endpoint.reply = Commands("1 GET VEHICLE", "2 SET REPORT_MS 3000")
        with service(**options, NCU_COMMANDS="manage") as peer:
            endpoint.reply.expect("0 NONE")
            endpoint.reply.expect("1 OK VEHICLE")
            endpoint.reply.expect("2 OK CONFIG report_ms=3000")
            assert "last=2 report_ms=3000" in send(peer, "COMMANDS")

        commands = Commands("2 SET REPORT_MS 4000", "3 GET CONFIG")
        with https_endpoint(root, commands) as (port, _):
            with service(NCU_TRANSPORT="https", NCU_CLOUD_PORT=port, NCU_CLOUD_HOST="127.0.0.1",
                         NCU_DEVICE_ID="car01", NCU_OUTBOX=options["NCU_OUTBOX"],
                         NCU_KEY_FILE=options["NCU_KEY_FILE"], NCU_TLS_CA=str(root / "ca.pem"),
                         NCU_TLS_CERT=str(root / "car01.pem"), NCU_TLS_KEY=str(root / "car01.key"),
                         NCU_COMMANDS="manage") as peer:
                commands.expect("2 OK CONFIG report_ms=3000")
                commands.expect("2 OK CONFIG report_ms=3000")
                commands.expect("3 OK CONFIG report_ms=3000")
                assert "rejected=1" in send(peer, "COMM")


async def main():
    bus = await MessageBus().connect()
    device, battery = Device(), Battery()
    for interface in (device, battery):
        bus.export("/org/bluez/hci2/dev_AA_BB_CC_DD_EE_FF", interface)
    endpoint = Endpoint()
    bus.export("/org/bluez/hci2/dev_AA_BB_CC_DD_EE_FF/service000a/char000b", endpoint)
    await bus.request_name("org.bluez")
    try:
        await asyncio.to_thread(exercise, device, battery)
        await asyncio.to_thread(transport, device, endpoint)
    finally:
        bus.disconnect()


if __name__ == "__main__":
    asyncio.run(main())
