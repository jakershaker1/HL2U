"""Shared PC side of the HL2U remote debug kit (docs/HARDWARE_TEST.md section 9).

The console end is engine_port/platform/wiiu/debugkit_wiiu.cpp: a TCP listener
on port 4406 that takes text lines (console commands, or the kit's own
"!ping" / "!status" / "!shot" / "!put" / "!launch" / "!quit") and sends back
every log line, plus files framed as "\\x01HL2U-BLOB <bytes> <name>\\n" + bytes.

Used by hw_cmd.py, hw_shot.py and hw_run.sh; stdlib only.
"""

import os
import re
import socket
import struct
import sys
import time
import zlib

DEFAULT_HOST = os.environ.get("HL2U_WIIU", "192.168.1.26")
PORT = 4406
BLOB_TAG = b"\x01HL2U-BLOB "


class Console:
    """One connection to the console's remote console."""

    def __init__(self, host=DEFAULT_HOST, port=PORT, timeout=3.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = b""

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

    def send_line(self, line):
        self.sock.sendall(line.rstrip("\r\n").encode("utf-8", "replace") + b"\n")

    def send_bytes(self, data):
        self.sock.sendall(data)

    def _fill(self, deadline):
        left = deadline - time.time()
        if left <= 0:
            return False
        self.sock.settimeout(min(left, 0.5))
        try:
            chunk = self.sock.recv(256 * 1024)
        except socket.timeout:
            return True
        if not chunk:
            raise ConnectionError("the console closed the connection")
        self.buf += chunk
        return True

    def events(self, seconds):
        """Yield ("line", str) and ("blob", name, bytes) for up to `seconds`."""
        deadline = time.time() + seconds
        while True:
            while True:
                if self.buf.startswith(BLOB_TAG):
                    nl = self.buf.find(b"\n")
                    if nl < 0:
                        break
                    header = self.buf[len(BLOB_TAG):nl].decode("utf-8", "replace")
                    size_text, _, name = header.partition(" ")
                    size = int(size_text)
                    # A blob may take longer than the caller's window: give it
                    # what it needs at LAN speed plus a margin.
                    blob_deadline = max(deadline, time.time() + 10 + size / 2e6)
                    while len(self.buf) < nl + 1 + size:
                        if not self._fill(blob_deadline):
                            raise TimeoutError("blob %s cut short" % name)
                    data = self.buf[nl + 1:nl + 1 + size]
                    self.buf = self.buf[nl + 1 + size:]
                    yield ("blob", name, data)
                    continue
                nl = self.buf.find(b"\n")
                if nl < 0:
                    break
                line = self.buf[:nl].decode("utf-8", "replace").rstrip("\r")
                self.buf = self.buf[nl + 1:]
                yield ("line", line)
            if not self._fill(deadline):
                return

    def wait_for(self, pattern, seconds, echo=None):
        """Read until a line matches `pattern`; returns the match or None."""
        rx = re.compile(pattern)
        for ev in self.events(seconds):
            if ev[0] == "line":
                if echo:
                    echo(ev[1])
                m = rx.search(ev[1])
                if m:
                    return m
        return None

    def put(self, sd_path, data, echo=None, seconds=None):
        """Write `data` to sd:/<sd_path> (must be under wiiu/hl2u/)."""
        self.send_line("!put %d %s" % (len(data), sd_path))
        self.send_bytes(data)
        if seconds is None:
            seconds = 30 + len(data) / 1e6
        m = self.wait_for(r"HL2U: rcon: put .*(done|refused|cannot open|write failed)", seconds, echo)
        return bool(m and m.group(1) == "done")


def tga_to_png(tga):
    """24/32-bit uncompressed TGA -> PNG bytes."""
    id_len, cmap_type, img_type = tga[0], tga[1], tga[2]
    w, h, bpp, desc = struct.unpack_from("<HHBB", tga, 12)
    if cmap_type != 0 or img_type != 2 or bpp not in (24, 32):
        raise ValueError("not an uncompressed true-colour TGA")
    px = bpp // 8
    off = 18 + id_len
    top_down = bool(desc & 0x20)
    rows = []
    for y in range(h):
        sy = y if top_down else h - 1 - y
        row = tga[off + sy * w * px: off + (sy + 1) * w * px]
        rgb = bytearray(w * 3)
        rgb[0::3] = row[2::px]
        rgb[1::3] = row[1::px]
        rgb[2::3] = row[0::px]
        rows.append(b"\x00" + bytes(rgb))
    raw = b"".join(rows)

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def connect_or_die(host, timeout=3.0):
    try:
        return Console(host, PORT, timeout)
    except OSError as e:
        sys.stderr.write("hw: cannot reach the remote console at %s:%d (%s).\n"
                         "    Is HL2U running on the console, with the engine up? "
                         "(\"norcon\" in hl2u_map.txt or hl2u_rcon 0 turn it off)\n"
                         % (host, PORT, e))
        sys.exit(2)
