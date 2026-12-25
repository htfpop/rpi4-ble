#!/usr/bin/env python3
"""BLE message receiver (Nordic UART Service). Each message is logged and passed to mcu-cmd."""
import datetime
import os
import socket
import sys

import dbus
import dbus.exceptions
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

NAME = "ckl_rpi"
SERVICE_UUID = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
RX_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # phone writes here
TX_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # Pi replies here
LOG = os.path.expanduser("~/ble-messages.log")
LOG_LIMIT = 1_000_000

BLUEZ = "org.bluez"
PROPS = "org.freedesktop.DBus.Properties"
SERVICE_IF = "org.bluez.GattService1"
CHAR_IF = "org.bluez.GattCharacteristic1"
AD_IF = "org.bluez.LEAdvertisement1"


def ask_mcu_cmd(text):
    try:
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(3)
            s.connect("/run/mcu-cmd/sock")
            s.sendall((text + "\n").encode())
            return s.makefile(encoding="utf-8").readline().strip()[:180] or "Pi got it"
    except OSError:
        return "Pi got it (command service not running)"


def redact(text):
    """Keep Wi-Fi passwords out of the log and the journal."""
    hidden = " ".join(text.split()).lower().startswith("wifi pass")
    return "wifi pass ********" if hidden else text


class Obj(dbus.service.Object):
    def __init__(self, bus, path, iface, props):
        self.path, self.iface, self.props = path, iface, props
        super().__init__(bus, path)

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, iface):
        return self.props


class Tx(Obj):
    notifying = False

    @dbus.service.method(CHAR_IF)
    def StartNotify(self):
        self.notifying = True

    @dbus.service.method(CHAR_IF)
    def StopNotify(self):
        self.notifying = False

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, iface, changed, invalidated):
        pass

    def send(self, text):
        if self.notifying:
            value = dbus.Array([dbus.Byte(b) for b in text.encode()], signature="y")
            self.PropertiesChanged(CHAR_IF, {"Value": value}, [])


class Rx(Obj):
    tx = None

    @dbus.service.method(CHAR_IF, in_signature="aya{sv}")
    def WriteValue(self, value, options):
        text = bytes(value).decode("utf-8", "replace").rstrip("\r\n")
        # Drop control characters so a message cannot send escape codes to a terminal.
        text = "".join(c if c.isprintable() else " " for c in text)
        line = f"{datetime.datetime.now():%Y-%m-%d %H:%M:%S}  {redact(text)}"
        if os.path.exists(LOG) and os.path.getsize(LOG) > LOG_LIMIT:
            os.replace(LOG, LOG + ".old")
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(line + "\n")
        print(line, flush=True)
        self.tx.send(ask_mcu_cmd(text))


class App(dbus.service.Object):
    def __init__(self, bus, objects):
        self.objects = objects
        super().__init__(bus, "/ckl")

    @dbus.service.method("org.freedesktop.DBus.ObjectManager", out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        return {dbus.ObjectPath(o.path): {o.iface: o.props} for o in self.objects}


class Advertisement(Obj):
    @dbus.service.method(AD_IF)
    def Release(self):
        pass


def fail(error):
    print(f"Bluetooth registration failed: {error}", file=sys.stderr, flush=True)
    os._exit(1)  # systemd restarts the service


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    root = dbus.Interface(bus.get_object(BLUEZ, "/"), "org.freedesktop.DBus.ObjectManager")
    adapter = next((p for p, i in root.GetManagedObjects().items()
                    if "org.bluez.GattManager1" in i and "org.bluez.LEAdvertisingManager1" in i), None)
    if not adapter:
        fail("no Bluetooth adapter yet")
    obj = bus.get_object(BLUEZ, adapter)
    props = dbus.Interface(obj, PROPS)
    props.Set("org.bluez.Adapter1", "Powered", dbus.Boolean(True))
    props.Set("org.bluez.Adapter1", "Alias", NAME)

    def flags(*f):
        return dbus.Array(f, signature="s")

    service = Obj(bus, "/ckl/service0", SERVICE_IF, {"UUID": SERVICE_UUID, "Primary": True})
    spath = dbus.ObjectPath(service.path)
    rx = Rx(bus, "/ckl/service0/rx", CHAR_IF,
            {"UUID": RX_UUID, "Service": spath, "Flags": flags("write", "write-without-response")})
    tx = Tx(bus, "/ckl/service0/tx", CHAR_IF,
            {"UUID": TX_UUID, "Service": spath, "Flags": flags("notify")})
    rx.tx = tx
    app = App(bus, [service, rx, tx])
    ad = Advertisement(bus, "/ckl_ad", AD_IF, {
        "Type": "peripheral", "LocalName": NAME,
        "ServiceUUIDs": dbus.Array([SERVICE_UUID], signature="s")})

    dbus.Interface(obj, "org.bluez.GattManager1").RegisterApplication(
        "/ckl", {}, reply_handler=lambda: print("service registered", flush=True), error_handler=fail)
    dbus.Interface(obj, "org.bluez.LEAdvertisingManager1").RegisterAdvertisement(
        ad.path, {}, reply_handler=lambda: print(f"advertising as {NAME}", flush=True), error_handler=fail)

    # If bluetoothd restarts, exit so systemd starts us again and we re-register.
    bus.add_signal_receiver(lambda name, old, new: old and os._exit(1),
                            "NameOwnerChanged", "org.freedesktop.DBus", arg0=BLUEZ)
    GLib.MainLoop().run()


if __name__ == "__main__":
    main()
