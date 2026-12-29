import os
import threading

import gi

gi.require_version("Gst", "1.0")
from gi.repository import Gio, GLib, Gst


BUS = "org.freedesktop.portal.Desktop"
PATH = "/org/freedesktop/portal/desktop"
CAST = "org.freedesktop.portal.ScreenCast"
SESSION = "org.freedesktop.portal.Session"
FLAGS = Gio.DBusCallFlags.NONE
SIGNALS = Gio.DBusSignalFlags.NONE
loop = GLib.MainLoop()
bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
sender = bus.get_unique_name().lstrip(":").replace(".", "_")


def stop(*args):
    loop.quit()
    return False


def request(method, signature, args, **options):
    token = f"hearth_{os.getpid()}_{method}"
    path = f"/org/freedesktop/portal/desktop/request/{sender}/{token}"
    options["handle_token"] = GLib.Variant("s", token)
    params = GLib.Variant(signature, (*args, options))
    reply = []

    def receive(conn, name, obj, interface, signal, response):
        reply.append(response.unpack())
        loop.quit()

    subscription = bus.signal_subscribe(BUS, "org.freedesktop.portal.Request", "Response",
                                         path, None, SIGNALS, receive)
    try:
        handle, = bus.call_sync(BUS, PATH, CAST, method, params, GLib.VariantType("(o)"),
                                FLAGS, 5000, None).unpack()
        if handle != path:
            raise RuntimeError("Unexpected portal request")
        loop.run()
    finally:
        bus.signal_unsubscribe(subscription)
    if not reply or reply[0][0] != 0:
        raise SystemExit
    return reply[0][1]


def write_frames(sink):
    try:
        while True:
            sample = sink.emit("pull-sample")
            if sample is None:
                return
            buffer = sample.get_buffer()
            size = buffer.get_size()
            if size != 1280 * 720 * 4:
                return
            pixels = memoryview(buffer.extract_dup(0, size))
            while pixels:
                pixels = pixels[os.write(1, pixels):]
    except BrokenPipeError:
        return
    finally:
        GLib.idle_add(stop)


def stream(session):
    request("SelectSources", "(oa{sv})", (session,), types=GLib.Variant("u", 3),
            multiple=GLib.Variant("b", False), persist_mode=GLib.Variant("u", 0))
    selected = request("Start", "(osa{sv})", (session, ""))
    (node, properties), = selected["streams"]
    result, fds = bus.call_with_unix_fd_list_sync(
        BUS, PATH, CAST, "OpenPipeWireRemote", GLib.Variant("(oa{sv})", (session, {})),
        GLib.VariantType("(h)"), FLAGS, 5000, None, None)
    fd = fds.get(result.unpack()[0])
    if fd < 0:
        raise SystemExit
    pipeline = Gst.parse_launch(
        "pipewiresrc name=src ! videoconvert ! videoscale add-borders=true ! "
        "video/x-raw,format=RGBA,width=1280,height=720,pixel-aspect-ratio=1/1 ! "
        "appsink name=sink max-buffers=1 drop=true sync=false")
    source = pipeline.get_by_name("src")
    source.set_property("fd", fd)
    if "pipewire-serial" in properties and source.find_property("target-object"):
        source.set_property("target-object", str(properties["pipewire-serial"]))
    else:
        source.set_property("path", str(node))
    messages = pipeline.get_bus()
    messages.add_signal_watch()
    messages.connect("message::error", stop)
    messages.connect("message::eos", stop)
    try:
        if pipeline.set_state(Gst.State.PLAYING) == Gst.StateChangeReturn.FAILURE:
            return
        threading.Thread(target=write_frames, args=(pipeline.get_by_name("sink"),), daemon=True).start()
        loop.run()
    finally:
        pipeline.set_state(Gst.State.NULL)


Gst.init(None)
if Gst.ElementFactory.find("pipewiresrc") is None:
    raise SystemExit
GLib.io_add_watch(0, GLib.PRIORITY_DEFAULT, GLib.IOCondition.HUP | GLib.IOCondition.ERR, stop)
bus.connect("closed", stop)
session = request("CreateSession", "(a{sv})", (),
                  session_handle_token=GLib.Variant("s", f"hearth_{os.getpid()}"))["session_handle"]
try:
    bus.signal_subscribe(BUS, SESSION, "Closed", session, None, SIGNALS, stop)
    stream(session)
finally:
    bus.call_sync(BUS, session, SESSION, "Close", None, None, FLAGS, 150, None)
