import hashlib
import http.server
import io
import json
from pathlib import Path
import os
import socket
import ssl
import urllib.error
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
        validator = self.headers.get("If-Range")
        self.server.validators.append(validator)
        if self.server.on_request:
            self.server.on_request()
        if not validator and self.server.initial_failures:
            self.server.initial_failures -= 1
            self.connection.shutdown(socket.SHUT_RDWR)
            self.close_connection = True
            return
        if validator and self.server.open_failures:
            self.server.open_failures -= 1
            self.connection.shutdown(socket.SHUT_RDWR)
            self.close_connection = True
            return
        resumed = bool(value and not self.server.ignore)
        offset = int(value[6:-1]) if resumed else 0
        if self.path == "/SHA256SUMS":
            data = (hashlib.sha256(PAYLOAD).hexdigest() + "  test_123.usr.raw\n").encode()
        elif self.path == "/SHA256SUMS.gpg":
            data = self.server.signature
        elif self.path == "/test_123.usr.raw":
            data = PAYLOAD
        else:
            self.send_error(404)
            return
        self.send_response(206 if resumed else 200)
        if resumed:
            self.send_header("Content-Range", f"bytes {offset + self.server.bad}-{len(data)-1}/{len(data)}")
        if self.server.etag is not None:
            self.send_header("ETag", ('"changed"' if resumed and self.server.changed else self.server.etag))
        self.send_header("Content-Length", str(len(data)-offset))
        self.end_headers()
        try:
            # Only interrupt the image, never the signed metadata fetched
            # before it by systemd-sysupdate.
            is_image = self.path == "/test_123.usr.raw"
            eligible = is_image and (not self.server.cut_resume_only or validator)
            cut = eligible and (self.server.cut or self.server.cut_count > 0)
            if eligible and self.server.cut_count:
                self.server.cut_count -= 1
            cutoff = self.server.cut_at if self.server.cut_at is not None else len(data)//2
            self.wfile.write(data[offset:cutoff if cut else None])
        except (ConnectionResetError, BrokenPipeError):
            pass


class ProviderTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.cache = self.root / "cache"
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Server)
        self.srv.requests = []
        self.srv.validators = []
        self.srv.etag = '"original"'
        self.srv.changed = False
        self.srv.cut_count = 0
        self.srv.cut_at = None
        self.srv.cut_resume_only = False
        self.srv.open_failures = 0
        self.srv.initial_failures = 0
        self.srv.on_request = None
        pause = patch.object(p.time, "sleep")
        pause.start()
        self.addCleanup(pause.stop)
        self.srv.ignore = self.srv.bad = self.srv.cut = False
        self.base = f"http://127.0.0.1:{self.srv.server_port}"
        self.url = self.base + "/test_123.usr.raw"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.addCleanup(self.srv.server_close)
        self.addCleanup(self.srv.shutdown)

    def interrupt(self):
        self.srv.cut = True
        with self.assertRaises(OSError):
            p.transfer(self.url, io.BytesIO(), self.cache)
        self.srv.cut = False
        self.assertEqual(next(self.cache.glob("*.part")).stat().st_size, len(PAYLOAD)//2)

    def test_initial_transport_retry_metadata_and_image(self):
        for url, cache in ((self.base+"/SHA256SUMS", None), (self.url, self.cache), (self.url, None)):
            with self.subTest(url=url, cache=cache):
                self.srv.initial_failures = 2
                self.srv.requests.clear()
                out = io.BytesIO()
                snapshots = []
                self.srv.on_request = lambda: snapshots.append(out.getvalue())
                try:
                    p.transfer(url, out, cache)
                finally:
                    self.srv.on_request = None
                self.assertEqual(snapshots, [b"", b"", b""])
                header, data = out.getvalue().split(b"\0",1)
                expected = PAYLOAD if url==self.url else (hashlib.sha256(PAYLOAD).hexdigest()+"  test_123.usr.raw\n").encode()
                self.assertEqual(data, expected)
                self.assertEqual(json.loads(header), {"parameters":{"size":len(expected)}})
                self.assertEqual(self.srv.requests, [None]*3)

    def test_initial_transport_persistent_failure_no_varlink_header(self):
        self.srv.initial_failures = len(p.INITIAL_OPEN_DELAYS)+1
        out = io.BytesIO()
        with self.assertRaises(OSError):
            p.transfer(self.url, out, self.cache)
        self.assertEqual(out.getvalue(), b"")
        self.assertEqual(len(self.srv.requests), len(p.INITIAL_OPEN_DELAYS)+1)

    def test_initial_http_404_not_retried(self):
        with self.assertRaises(urllib.error.HTTPError):
            p.transfer(self.base+"/missing", io.BytesIO(), None)
        self.assertEqual(len(self.srv.requests), 1)

    def test_initial_dns_temporary_vs_permanent_and_tls(self):
        temporary = urllib.error.URLError(socket.gaierror(socket.EAI_AGAIN,"temporary failure"))
        permanent = urllib.error.URLError(socket.gaierror(socket.EAI_NONAME,"unknown host"))
        tls = urllib.error.URLError(ssl.SSLCertVerificationError(1,"certificate verify failed"))
        with patch.object(p,"open_url",side_effect=[temporary,temporary,"connected"]) as call:
            self.assertEqual(p.open_initial(self.url,0),"connected")
            self.assertEqual(call.call_count,3)
        for error in (permanent,tls,ValueError("invalid resource"),PermissionError("denied")):
            with self.subTest(error=error), patch.object(p,"open_url",side_effect=error) as call:
                with self.assertRaises(type(error)): p.open_initial(self.url,0)
                self.assertEqual(call.call_count,1)

    def test_in_stream_resume(self):
        self.srv.cut_count = 1
        out = io.BytesIO()
        p.transfer(self.url, out, self.cache)
        header, body = out.getvalue().split(b"\0", 1)
        self.assertEqual(json.loads(header), {"parameters": {"size": len(PAYLOAD)}})
        self.assertEqual(body, PAYLOAD)
        self.assertEqual(self.srv.requests, [None, "bytes=1048576-"])
        self.assertEqual(self.srv.validators, [None, '"original"'])
        self.assertFalse(list(self.cache.glob("*.part")))

    def test_cached_resume_near_end(self):
        self.interrupt()
        self.srv.requests.clear()
        self.srv.cut_at = len(PAYLOAD) - 9404
        self.srv.cut_resume_only = True
        self.srv.cut_count = 1
        out = io.BytesIO()
        p.transfer(self.url, out, self.cache)
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)
        self.assertEqual(self.srv.requests, ["bytes=1048576-", "bytes=1048576-", f"bytes={self.srv.cut_at}-"])
        self.assertFalse(list(self.cache.glob("*.part")))

    def test_replay_prefix_before_opening_fresh_range(self):
        self.interrupt()
        self.srv.requests.clear()
        self.srv.validators.clear()
        out = io.BytesIO()
        at_request = []
        self.srv.on_request = lambda: at_request.append(out.getvalue())
        p.transfer(self.url, out, self.cache)
        self.assertEqual(at_request[0], b"")
        header, body = at_request[1].split(b"\0", 1)
        self.assertEqual(json.loads(header), {"parameters": {"size": len(PAYLOAD)}})
        self.assertEqual(body, PAYLOAD[:1048576])
        self.assertEqual(self.srv.requests, ["bytes=1048576-"] * 2)
        self.assertEqual(self.srv.validators, [None, '"original"'])
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)

    def test_fresh_range_open_retry_budget(self):
        for failures in (2, p.STREAM_RETRIES + 1):
            with self.subTest(failures=failures):
                self.interrupt()
                self.srv.requests.clear()
                self.srv.validators.clear()
                self.srv.open_failures = failures
                out = io.BytesIO()
                if failures <= p.STREAM_RETRIES:
                    p.transfer(self.url, out, self.cache)
                    self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)
                    self.assertFalse(list(self.cache.glob("*.part")))
                else:
                    with self.assertRaises(OSError):
                        p.transfer(self.url, out, self.cache)
                    self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD[:1048576])
                    self.assertEqual(next(self.cache.glob("*.part")).read_bytes(), PAYLOAD[:1048576])
                self.assertEqual(self.srv.requests, ["bytes=1048576-"] * (2 + min(failures, p.STREAM_RETRIES)))
                self.assertEqual(self.srv.validators[0], None)
                self.assertTrue(all(v == '"original"' for v in self.srv.validators[1:]))
                self.srv.open_failures = 0

    def test_fresh_range_rejects_changed_resource_after_replay(self):
        for attr in ("ignore", "bad", "changed"):
            with self.subTest(attr=attr):
                self.interrupt()
                self.srv.requests.clear()
                self.srv.validators.clear()
                out = io.BytesIO()
                def alter_reopen():
                    if self.srv.validators[-1]:
                        setattr(self.srv, attr, True)
                self.srv.on_request = alter_reopen
                try:
                    with self.assertRaises(ValueError):
                        p.transfer(self.url, out, self.cache)
                    self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD[:1048576])
                    self.assertEqual(self.srv.requests, ["bytes=1048576-"] * 2)
                    part = next(self.cache.glob("*.part"))
                    self.assertEqual(part.read_bytes(), PAYLOAD[:1048576])
                    part.unlink()
                finally:
                    setattr(self.srv, attr, False)
                    self.srv.on_request = None

    def test_cached_range_without_validator_is_not_reopened(self):
        self.interrupt()
        self.srv.requests.clear()
        self.srv.etag = None
        out = io.BytesIO()
        p.transfer(self.url, out, self.cache)
        self.assertEqual(self.srv.requests, ["bytes=1048576-"])
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)

    def test_resume_without_cache(self):
        self.srv.cut_count = 1
        out = io.BytesIO()
        p.transfer(self.url, out, None)
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)
        self.assertEqual(self.srv.requests, [None, "bytes=1048576-"])

    def test_resume_failure_preserves_cache(self):
        for attr in ("ignore", "bad", "changed"):
            with self.subTest(attr=attr):
                self.srv.requests.clear()
                self.srv.cut_count = 1
                setattr(self.srv, attr, True)
                out = io.BytesIO()
                with self.assertRaises(ValueError):
                    p.transfer(self.url, out, self.cache)
                self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD[:1048576])
                self.assertEqual(self.srv.requests, [None, "bytes=1048576-"])
                part = next(self.cache.glob("*.part"))
                self.assertEqual(part.read_bytes(), PAYLOAD[:1048576])
                part.unlink()
                setattr(self.srv, attr, False)

    def test_retry_budget(self):
        self.srv.cut = True
        out = io.BytesIO()
        with self.assertRaises(OSError):
            p.transfer(self.url, out, self.cache)
        self.assertEqual(self.srv.requests, [None] + ["bytes=1048576-"] * p.STREAM_RETRIES)
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD[:1048576])
        self.assertEqual(next(self.cache.glob("*.part")).read_bytes(), PAYLOAD[:1048576])

    def test_no_validator_no_retry(self):
        for validator in (None, 'W/"weak"'):
            with self.subTest(validator=validator):
                self.srv.requests.clear()
                self.srv.etag = validator
                self.srv.cut_count = 1
                with self.assertRaises(OSError):
                    p.transfer(self.url, io.BytesIO(), self.cache)
                self.assertEqual(self.srv.requests, [None])
                next(self.cache.glob("*.part")).unlink()

    def test_output_failure_no_retry(self):
        class BrokenOutput(io.BytesIO):
            def write(self, data):
                if len(data) > 100:
                    raise BrokenPipeError("consumer closed")
                return super().write(data)
        with self.assertRaises(BrokenPipeError):
            p.transfer(self.url, BrokenOutput(), self.cache)
        self.assertEqual(self.srv.requests, [None])

    def test_resume(self):
        self.interrupt()
        out = io.BytesIO()
        p.transfer(self.url, out, self.cache)
        self.assertEqual(self.srv.requests[-1], "bytes=1048576-")
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)
        self.assertFalse(list(self.cache.glob("*.part")))

    def test_no_range(self):
        self.interrupt()
        self.srv.ignore = True
        out = io.BytesIO()
        p.transfer(self.url, out, self.cache)
        self.assertEqual(self.srv.requests[-1], "bytes=1048576-")
        self.assertEqual(out.getvalue().split(b"\0", 1)[1], PAYLOAD)
        self.assertFalse(list(self.cache.glob("*.part")))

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

    def test_superseded(self):
        self.interrupt()
        other = self.cache / ("ota-" + "a"*64 + ".part")
        other.write_bytes(b"old")
        p.transfer(self.url, io.BytesIO(), self.cache)
        self.assertFalse(other.exists())

    def test_symlink(self):
        self.cache.mkdir(mode=0o700)
        victim = self.root / "unrelated"
        victim.write_bytes(b"unchanged")
        name = "ota-" + hashlib.sha256(self.url.encode()).hexdigest() + ".part"
        (self.cache / name).symlink_to(victim)
        with self.assertRaises(OSError):
            p.transfer(self.url, io.BytesIO(), self.cache)
        self.assertEqual(victim.read_bytes(), b"unchanged")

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
               f"provider:[{address}]/feed/test_123.usr.raw", str(target)]
        subprocess.run(cmd, check=True, timeout=45)
        self.assertEqual(target.read_bytes(), PAYLOAD)
        self.assertIn("bytes=1048576-", self.srv.requests)
        target.unlink()
        self.interrupt()
        next(self.cache.glob("*.part")).write_bytes(b"corrupt")
        self.assertNotEqual(subprocess.run(cmd, timeout=45).returncode, 0)
        self.assertFalse(list(self.cache.glob("*.part")))
        target.unlink(missing_ok=True)
        self.srv.requests.clear()
        self.srv.validators.clear()
        self.srv.cut_count = 1
        subprocess.run(cmd, check=True, timeout=45)
        self.assertEqual(target.read_bytes(), PAYLOAD)
        self.assertIn("bytes=1048576-", self.srv.requests)
        self.assertIn('"original"', self.srv.validators)

        # Exercise the whole signed transfer in an isolated Debian CI container.
        if os.getenv("GITHUB_ACTIONS") != "true" or not Path("/.dockerenv").exists():
            self.skipTest("signed test requires disposable CI container")
        key = Path("/etc/systemd/import-pubring.pgp")
        if key.exists() or key.is_symlink():
            self.fail("Will not replace an installed trust anchor")
        gnupg = self.root / "gnupg"
        gnupg.mkdir(mode=0o700)
        gpg = ["gpg", "--batch", "--homedir", str(gnupg)]
        subprocess.run(gpg + ["--passphrase", "", "--quick-gen-key",
                              "Tuxupdate CI", "ed25519", "sign", "1d"], check=True)
        manifest = (hashlib.sha256(PAYLOAD).hexdigest() + "  test_123.usr.raw\n").encode()
        self.srv.signature = subprocess.check_output(gpg + ["--detach-sign", "-o", "-"], input=manifest)
        key.parent.mkdir(parents=True, exist_ok=True)
        with key.open("xb") as stream:
            self.addCleanup(key.unlink)
            stream.write(subprocess.check_output(gpg + ["--export"]))
        defs = self.root / "definitions"
        defs.mkdir()
        dest = self.root / "target"
        dest.mkdir()
        (defs / "10-test.transfer").write_text(f"""[Transfer]
Verify=yes
[Source]
Type=url-file
Path=provider:[{address}]/feed
MatchPattern=test_@v.usr.raw
[Target]
Type=regular-file
Path={dest}
MatchPattern=installed_@v.raw
""")
        update = ["/usr/lib/systemd/systemd-sysupdate", f"--definitions={defs}", "--no-pager"]
        self.interrupt()
        subprocess.run(update + ["update", "123"], check=True, timeout=60)
        self.assertEqual((dest / "installed_123.raw").read_bytes(), PAYLOAD)
        (dest / "installed_123.raw").unlink()
        self.srv.requests.clear()
        self.srv.validators.clear()
        self.srv.cut_count = 1
        subprocess.run(update + ["update", "123"], check=True, timeout=60)
        self.assertEqual((dest / "installed_123.raw").read_bytes(), PAYLOAD)
        self.assertIn("bytes=1048576-", self.srv.requests)
        self.assertIn('"original"', self.srv.validators)
        self.srv.signature = b"untrusted"
        self.assertNotEqual(subprocess.run(update + ["list"], timeout=45).returncode, 0)
