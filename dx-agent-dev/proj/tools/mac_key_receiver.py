#!/usr/bin/env python3
"""Receive key events from the Pi and type them on this Mac."""

import argparse
import json
import socket
import sys
import threading
import time


HID_TO_MAC = {
    0x04: 0, 0x05: 11, 0x06: 8, 0x07: 2, 0x08: 14, 0x09: 3, 0x0A: 5,
    0x0B: 4, 0x0C: 34, 0x0D: 38, 0x0E: 40, 0x0F: 37, 0x10: 46, 0x11: 45,
    0x12: 31, 0x13: 35, 0x14: 12, 0x15: 15, 0x16: 1, 0x17: 17, 0x18: 32,
    0x19: 9, 0x1A: 13, 0x1B: 7, 0x1C: 16, 0x1D: 6,
    0x1E: 18, 0x1F: 19, 0x20: 20, 0x21: 21, 0x22: 23, 0x23: 22, 0x24: 26,
    0x25: 28, 0x26: 25, 0x27: 29,
    0x28: 36, 0x29: 53, 0x2A: 51, 0x2B: 48, 0x2C: 49, 0x2D: 27, 0x2E: 24,
    0x2F: 33, 0x30: 30, 0x31: 42, 0x33: 41, 0x34: 39, 0x35: 50, 0x36: 43,
    0x37: 47, 0x38: 44, 0x39: 57,
    0x3A: 122, 0x3B: 120, 0x3C: 99, 0x3D: 118, 0x3E: 96, 0x3F: 97,
    0x40: 98, 0x41: 100, 0x42: 101, 0x43: 109, 0x44: 103, 0x45: 111,
    0x49: 114, 0x4A: 115, 0x4B: 116, 0x4C: 117, 0x4D: 119, 0x4E: 121,
    0x4F: 124, 0x50: 123, 0x51: 125, 0x52: 126,
    0x53: 71, 0x54: 75, 0x55: 67, 0x56: 78, 0x57: 69, 0x58: 76,
    0x59: 83, 0x5A: 84, 0x5B: 85, 0x5C: 86, 0x5D: 87, 0x5E: 88,
    0x5F: 89, 0x60: 91, 0x61: 92, 0x62: 82, 0x63: 65,
}


def type_key(key, usage, modifier, hold_ms):
    if sys.platform != "darwin":
        print(
            f"key={key} usage={usage} modifier={modifier} hold_ms={hold_ms}",
            flush=True)
        return
    import ctypes

    core = ctypes.cdll.LoadLibrary(
        "/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
    core.CGEventCreateKeyboardEvent.restype = ctypes.c_void_p
    core.CGEventCreateKeyboardEvent.argtypes = [
        ctypes.c_void_p, ctypes.c_uint16, ctypes.c_bool]
    core.CGEventPost.argtypes = [ctypes.c_uint32, ctypes.c_void_p]
    core.CFRelease.argtypes = [ctypes.c_void_p]
    keycode = HID_TO_MAC.get(int(usage))
    if keycode is None:
        print(f"unsupported key={key} usage={usage}", flush=True)
        return
    down = core.CGEventCreateKeyboardEvent(None, keycode, True)
    up = core.CGEventCreateKeyboardEvent(None, keycode, False)
    core.CGEventPost(0, down)
    time.sleep(max(hold_ms, 1) / 1000.0)
    core.CGEventPost(0, up)
    core.CFRelease(down)
    core.CFRelease(up)


def announce(port):
    beacon = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    beacon.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    beacon.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    beacon.bind(("", 8766))
    beacon.settimeout(1.0)
    reply = f"AUDIOHID {port}\n".encode("ascii")
    while True:
        try:
            data, address = beacon.recvfrom(128)
        except socket.timeout:
            continue
        if data.startswith(b"AUDIOHID?"):
            beacon.sendto(reply, address)
            print(f"discovery reply to {address[0]}", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    threading.Thread(target=announce, args=(args.port,), daemon=True).start()
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((args.host, args.port))
    server.listen(1)
    print(f"listening on {args.host}:{args.port}", flush=True)
    while True:
        connection, address = server.accept()
        print(f"connected {address[0]}", flush=True)
        buffer = b""
        with connection:
            while True:
                chunk = connection.recv(256)
                if not chunk:
                    break
                buffer += chunk
                while b"\n" in buffer:
                    raw, buffer = buffer.split(b"\n", 1)
                    if not raw:
                        continue
                    event = json.loads(raw.decode("utf-8"))
                    type_key(
                        event.get("key", ""),
                        int(event.get("usage", 0)),
                        int(event.get("modifier", 0)),
                        int(event.get("hold_ms", 25)))
                    connection.sendall(b"ok\n")


if __name__ == "__main__":
    main()
