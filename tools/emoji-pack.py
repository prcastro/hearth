#!/usr/bin/env python3
import os
import struct
import sys

MAGIC = b"HEJ1"
HEADER = struct.Struct("<4sIIII")
ENTRY = struct.Struct("<IHHII")
EXPECTED = 4009
SIDE = 72
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def fail(message):
    print(f"emoji-pack: {message}", file=sys.stderr)
    raise SystemExit(1)


def png_size(data, name):
    if len(data) < 33 or data[:8] != PNG_SIGNATURE:
        fail(f"{name} is not a PNG")
    if data[12:16] != b"IHDR":
        fail(f"{name} has no IHDR")
    width, height = struct.unpack(">II", data[16:24])
    if width != SIDE or height != SIDE:
        fail(f"{name} is {width}x{height}, expected {SIDE}x{SIDE}")


def main(argv):
    if len(argv) != 3:
        fail("usage: tools/emoji-pack.py TWEMOJI_72X72_DIR OUTPUT_PACK")
    source = argv[1]
    output = argv[2]
    names = sorted(os.listdir(source))
    if names != sorted(names):
        fail("unstable directory order")
    entries = []
    seen = set()
    for name in names:
        if not name.endswith(".png"):
            fail(f"unexpected file {name}")
        key = name[:-4]
        if not key or key != key.lower() or key == "fe0f":
            fail(f"bad key {key}")
        for part in key.split("-"):
            if not part:
                fail(f"bad key {key}")
            for ch in part:
                if ch not in "0123456789abcdef":
                    fail(f"bad key {key}")
            if part.startswith("0") and part != "0":
                fail(f"non-canonical key {key}")
        if key in seen:
            fail(f"duplicate key {key}")
        seen.add(key)
        path = os.path.join(source, name)
        with open(path, "rb") as handle:
            data = handle.read()
        png_size(data, name)
        entries.append((key, data))
    if len(entries) != EXPECTED:
        fail(f"found {len(entries)} PNGs, expected {EXPECTED}")
    entries.sort(key=lambda item: item[0].encode("ascii"))
    table_offset = HEADER.size
    keys_offset = table_offset + ENTRY.size * len(entries)
    keys_len = sum(len(key.encode("ascii")) for key, _ in entries)
    data_offset = keys_offset + keys_len
    key_cursor = keys_offset
    png_cursor = data_offset
    table = bytearray()
    keys = bytearray()
    payload = bytearray()
    for key, data in entries:
        key_bytes = key.encode("ascii")
        table += ENTRY.pack(key_cursor, len(key_bytes), 0, png_cursor, len(data))
        keys += key_bytes
        payload += data
        key_cursor += len(key_bytes)
        png_cursor += len(data)
    with open(output, "wb") as handle:
        handle.write(HEADER.pack(MAGIC, len(entries), table_offset, keys_offset, data_offset))
        handle.write(table)
        handle.write(keys)
        handle.write(payload)
    print(f"emoji-pack: wrote {len(entries)} emoji, {png_cursor} bytes")


if __name__ == "__main__":
    main(sys.argv)
