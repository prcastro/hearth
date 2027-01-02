import os
import socket
import struct
import sys
import time

server = socket.socket(socket.AF_UNIX)
server.connect(os.path.join(os.environ["XDG_RUNTIME_DIR"], os.environ["WAYLAND_DISPLAY"]))
REGISTRY, SYNC, MANAGER, POINTER = 2, 3, 4, 5
WIDTH, HEIGHT = int(sys.argv[1]), int(sys.argv[2])
LEFT_BUTTON = 0x110


def send(target, opcode, body=b""):
    server.sendall(struct.pack("=IHH", target, opcode, 8 + len(body)) + body)


def text(value):
    data = value.encode() + b"\0"
    return struct.pack("=I", len(data)) + data + b"\0" * (-len(data) % 4)


def read(count):
    data = b""
    while len(data) < count:
        chunk = server.recv(count - len(data))
        if not chunk:
            raise SystemExit("the compositor closed the connection")
        data += chunk
    return data


def now():
    return int(time.monotonic() * 1000) & 0xffffffff


send(1, 1, struct.pack("=I", REGISTRY))
send(1, 0, struct.pack("=I", SYNC))
manager = None
while True:
    target, opcode, size = struct.unpack("=IHH", read(8))
    body = read(size - 8)
    if target == SYNC:
        break
    if target == REGISTRY and opcode == 0:
        name, length = struct.unpack_from("=II", body)
        if body[8:8 + length - 1] == b"zwlr_virtual_pointer_manager_v1":
            manager = name
if manager is None:
    raise SystemExit("the compositor has no virtual pointer")
send(REGISTRY, 0, struct.pack("=I", manager) + text("zwlr_virtual_pointer_manager_v1") + struct.pack("=II", 1, MANAGER))
send(MANAGER, 0, struct.pack("=II", 0, POINTER))
for line in sys.stdin:
    x, y = map(int, line.split())
    send(POINTER, 1, struct.pack("=IIIII", now(), x, y, WIDTH, HEIGHT))
    send(POINTER, 4)
    time.sleep(0.3)
    for pressed in (1, 0):
        send(POINTER, 2, struct.pack("=III", now(), LEFT_BUTTON, pressed))
        send(POINTER, 4)
        time.sleep(0.1)
