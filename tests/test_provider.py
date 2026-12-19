import hashlib
import http.server
import io
import json
from pathlib import Path
import os
import socket
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ota"))
import provider as p

PAYLOAD = bytes(range(256)) * 8192


class Server(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        value = self.headers.get("Range")
        self.server.requests.append(value)
        offset = int(value[6:-1]) if value and not self.server.ignore else 0
        if self.path == "/SHA256SUMS":
            data = (hashlib.sha256(PAYLOAD).hexdigest() + "  test.usr.raw\n").encode()
        elif self.path == "/test.usr.raw":
            data = PAYLOAD
        else:
            self.send_error(404)
            return
        self.send_response(206 if offset else 200)
        if offset:
            self.send_header("Content-Range", f"bytes {offset + self.server.bad}-{len(data)-1}/{len(data)}")
        self.send_header("Content-Length", str(len(data)-offset))
        self.end_headers()
        self.wfile.write(data[offset:len(data)//2 if self.server.cut else None])


class ProviderTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.cache = self.root / "cache"
        self.srv = ServerHTTP = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Server)
        self.srv.requests = []
        self.srv.ignore = self.srv.bad = self.srv.cut = False
        self.base = f"http://127.0.0.1:{ServerHTTP.server_port}"
        self.url = self.base + "/test.usr.raw"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.addCleanup(self.srv.server_close)
        self.addCleanup(self.srv.shutdown)

    def interrupt(self):
        self.srv.cut = True
        with self.assertRaises(OSError):
            p.transfer(self.url, io.BytesIO(), self.cache)
        self.srv.cut = False
        self.assertEqual(next(self.cache.glob("*.part")).stat().st_size, len(PAYLOAD)//2)

    def test_resume(self):
        self.interrupt()
        out = io.BytesIO()
        p.transfer(self.url, out, self.cache)
        self.assertEqual(self.srv.requests[-1], "bytes=1048576-")
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)
        self.assertFalse(list(self.cache.glob("*.part")))

    def test_no_range(self):
        self.srv.ignore = True
        self.test_resume()

    def test_bad_range(self):
        self.interrupt()
        self.srv.bad = True
        with self.assertRaises(ValueError):
            p.transfer(self.url, io.BytesIO(), self.cache)
        self.assertFalse(list(self.cache.glob("*.part")))

    def test_no_space(self):
        with patch.object(p, "RESERVE", 2**60), self.assertRaises(OSError):
            p.transfer(self.url, io.BytesIO(), self.cache)

    def test_clean(self):
        self.interrupt()
        path = next(self.cache.glob("*.part"))
        os.utime(path, (1, 1))
        with p.cache_file(self.cache, self.url)[1]:
            p.prune(self.cache, self.root)
            self.assertTrue(path.exists())
        os.utime(path, (1, 1))
        p.prune(self.cache)
        self.assertFalse(path.exists())

    def test_no_home(self):
        out = io.BytesIO()
        p.transfer(self.url, out, None)
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)
        self.assertFalse(self.cache.exists())

    def test_systemd(self):
        if not os.getenv("TEST_SYSTEMD_PROVIDER"):
            self.skipTest("requires Sid systemd-pull")
        address = self.root / "socket"
        sock = socket.socket(socket.AF_UNIX)
        sock.bind(str(address))
        sock.listen()
        self.addCleanup(sock.close)

        def accept():
            while True:
                try:
                    conn, _ = sock.accept()
                except OSError:
                    return
                with conn:
                    p.serve(conn, self.base, self.cache)
        threading.Thread(target=accept, daemon=True).start()
        target = self.root / "result"
        self.interrupt()
        cmd = ["/usr/lib/systemd/systemd-pull", "raw", "--direct",
               "--verify=" + hashlib.sha256(PAYLOAD).hexdigest(),
               f"provider:[{address}]/feed/test.usr.raw", str(target)]
        subprocess.run(cmd, check=True, timeout=45)
        self.assertEqual(target.read_bytes(), PAYLOAD)
        self.assertIn("bytes=1048576-", self.srv.requests)
        target.unlink()
        self.interrupt()
        next(self.cache.glob("*.part")).write_bytes(b"corrupt")
        self.assertNotEqual(subprocess.run(cmd, timeout=45).returncode, 0)
        self.assertFalse(list(self.cache.glob("*.part")))
