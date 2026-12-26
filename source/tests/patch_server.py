"""A stand-in for KingsIsle's patch server and download site, with faults on request.

The messages follow the open source clients (umbra-launcher, wizdiff, Sigil); no code is shared with them.
"""
import http.server
import socketserver
import struct
import threading
import time
import zlib


def crc(data):
    """KingsIsle's CRC: the usual polynomial from 0, not inverted at the end."""
    return zlib.crc32(data, 0xFFFFFFFF) ^ 0xFFFFFFFF


def text(s):
    return struct.pack("<H", len(s)) + s.encode()


FIELDS = [("SrcFileName", 9), ("TarFileName", 9), ("FileType", 3), ("Size", 3), ("HeaderSize", 3),
          ("CompressedHeaderSize", 3), ("CRC", 3), ("HeaderCRC", 3)]


def message(kind, body):
    return struct.pack("<BBH", 2, kind, len(body) + 4) + body


def file_list(tables):
    """tables: {name: [(source, target, type, data)]}"""
    out = struct.pack("<I", len(tables))
    out += message(1, text("Name") + b"\x09(" + text("_TargetTable") + b"\x09(" + text("_TableList"))
    out += b"".join(message(2, text(name)) for name in tables)
    for name, rows in tables.items():
        out += struct.pack("<I", len(rows))
        out += message(1, b"".join(text(f) + bytes([t]) + b"(" for f, t in FIELDS) + text("_TargetTable") + b"\x09(" + text(name))
        for source, target, kind, data in rows:
            out += message(2, text(source) + text(target) + struct.pack("<6I", kind, len(data), 0, 0, crc(data), 0))
    return out


def frame(body):
    return struct.pack("<HH", 0xF00D, len(body) + 1) + body + b"\0"


class Server:
    def __init__(self):
        self.version, self.tables, self.chunked, self.raw_list = "V_r1", {}, False, None
        self.faults = {}      # source -> list of "cut", "corrupt", "404", used up one by one
        self.requests, self.accepts, self.asks = [], [], []
        outer = self

        class Web(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *_):
                pass

            def do_GET(self):
                version, _, source = self.path.lstrip("/").partition("/")
                source = __import__("urllib.parse").parse.unquote(source)
                span = self.headers.get("Range")
                outer.requests.append((source, span, self.headers.get("User-Agent")))
                if source == "LatestFileList.bin":
                    data = outer.raw_list or file_list(outer.tables)
                else:
                    data = next((d for rows in outer.tables.values() for s, _, _, d in rows if s == source), None)
                fault = outer.faults.get(source, [])
                fault = fault.pop(0) if fault else None
                if data is None or fault == "404" or version != outer.version:
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                if fault == "corrupt":
                    data = b"?" + data[1:]
                start = int(span[6:-1]) if span else 0
                self.send_response(206 if span else 200)
                if outer.chunked:
                    self.send_header("Transfer-Encoding", "chunked")
                    self.end_headers()
                    for i in range(start, len(data), 50000):
                        piece = data[i:i + 50000]
                        self.wfile.write(b"%x\r\n" % len(piece) + piece + b"\r\n")
                    self.wfile.write(b"0\r\n\r\n")
                    return
                self.send_header("Content-Length", str(len(data) - start))
                self.end_headers()
                if fault == "cut":
                    self.wfile.write(data[start:start + (len(data) - start) // 2])
                    self.wfile.flush()
                    self.close_connection = True
                    self.connection.shutdown(2)
                    return
                self.wfile.write(data[start:])

        class Patch(socketserver.StreamRequestHandler):
            def handle(self):
                now = int(time.time())
                signed = bytes(300)
                offer = struct.pack("<HIII", 0x1234, 0, now, 567) + struct.pack("<I", len(signed)) + signed + b"\0"
                self.wfile.write(frame(b"\x01\x00\0\0" + offer))
                while True:
                    head = self.rfile.read(4)
                    if len(head) < 4:
                        return
                    magic, size = struct.unpack("<HH", head)
                    body = self.rfile.read(size)
                    if body[0] == 1:
                        outer.accepts.append((body, now))
                    elif body[4:6] == b"\x08\x02":
                        outer.asks.append(body)
                        base = f"http://127.0.0.1:{outer.web.server_address[1]}/{outer.version}"
                        # a keep-alive first: the client must step over messages it did not ask for
                        self.wfile.write(frame(b"\x01\x03\0\0" + bytes(6)))
                        reply = struct.pack("<I", 1) + text("LatestFileList.bin") + bytes(16) + text(base + "/LatestFileList.bin") + text(base) + text("") + text("English")
                        self.wfile.write(frame(b"\0\0\0\0" + struct.pack("<BBH", 8, 2, len(reply) + 4) + reply))

        class Threaded(socketserver.ThreadingTCPServer):
            allow_reuse_address = daemon_threads = True

            def handle_error(self, *_):
                pass

        self.web = Threaded(("127.0.0.1", 0), Web)
        self.patch = Threaded(("127.0.0.1", 0), Patch)
        for s in (self.web, self.patch):
            threading.Thread(target=s.serve_forever, daemon=True).start()
        self.address = "127.0.0.1:%d" % self.patch.server_address[1]
