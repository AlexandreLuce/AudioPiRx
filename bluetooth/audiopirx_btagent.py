#!/usr/bin/python3
"""Agent Bluetooth d'AudioPiRx (repris de volumio-bluetooth) : accepte tout appairage sans code et rend
l'appareil de confiance, pour qu'il se reconnecte seul."""
import dbus, dbus.service, dbus.mainloop.glib
from gi.repository import GLib

BUS = "org.bluez"
AGENT_PATH = "/audiopirx/btagent"
AGENT_IFACE = "org.bluez.Agent1"

def trust(path):
    try:
        props = dbus.Interface(bus.get_object(BUS, path), "org.freedesktop.DBus.Properties")
        props.Set("org.bluez.Device1", "Trusted", dbus.Boolean(True))
    except Exception as e:
        print("trust failed", path, e, flush=True)

class Agent(dbus.service.Object):
    @dbus.service.method(AGENT_IFACE, in_signature="", out_signature="")
    def Release(self): pass
    @dbus.service.method(AGENT_IFACE, in_signature="os", out_signature="")
    def AuthorizeService(self, device, uuid):
        print("authorize", device, uuid, flush=True); trust(device)
    @dbus.service.method(AGENT_IFACE, in_signature="o", out_signature="s")
    def RequestPinCode(self, device):
        trust(device); return "0000"
    @dbus.service.method(AGENT_IFACE, in_signature="o", out_signature="u")
    def RequestPasskey(self, device):
        trust(device); return dbus.UInt32(0)
    @dbus.service.method(AGENT_IFACE, in_signature="ouq", out_signature="")
    def DisplayPasskey(self, device, passkey, entered): pass
    @dbus.service.method(AGENT_IFACE, in_signature="os", out_signature="")
    def DisplayPinCode(self, device, pincode): pass
    @dbus.service.method(AGENT_IFACE, in_signature="ou", out_signature="")
    def RequestConfirmation(self, device, passkey):
        print("pair", device, flush=True); trust(device)
    @dbus.service.method(AGENT_IFACE, in_signature="o", out_signature="")
    def RequestAuthorization(self, device):
        trust(device)
    @dbus.service.method(AGENT_IFACE, in_signature="", out_signature="")
    def Cancel(self): pass

dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.SystemBus()
Agent(bus, AGENT_PATH)
mgr = dbus.Interface(bus.get_object(BUS, "/org/bluez"), "org.bluez.AgentManager1")
mgr.RegisterAgent(AGENT_PATH, "NoInputNoOutput")
mgr.RequestDefaultAgent(AGENT_PATH)
print("agent registered", flush=True)
GLib.MainLoop().run()
