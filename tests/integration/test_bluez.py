"""Run under dbus-run-session. No radio or system BlueZ instance is needed."""
import asyncio
import os
import time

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
                reply = send(peer, "BLE")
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


async def main():
    bus = await MessageBus().connect()
    device, battery = Device(), Battery()
    for interface in (device, battery):
        bus.export("/org/bluez/hci2/dev_AA_BB_CC_DD_EE_FF", interface)
    await bus.request_name("org.bluez")
    try:
        await asyncio.to_thread(exercise, device, battery)
    finally:
        bus.disconnect()


asyncio.run(main())
