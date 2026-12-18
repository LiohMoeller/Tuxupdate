import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Thread
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ota'))
import resume

DATA = bytes(range(200)) * 1000
SHA = hashlib.sha256(DATA).hexdigest()


class Feed(BaseHTTPRequestHandler):
    def do_GET(self):
        start = int(self.headers.get('Range', 'bytes=0-')[6:-1])
        self.server.calls.append(start)
        if self.path == '/missing' or (self.path == '/stale' and start):
            self.send_error(404 if self.path == '/missing' else 416)
            return
        if self.path == '/ignore':
            start = 0
        self.send_response(206 if start else 200)
        if start:
            pos = start + int(self.path == '/invalid')
            self.send_header('Content-Range', f'bytes {pos}-199999/200000')
        self.send_header('Content-Length', str(len(DATA)-start))
        self.end_headers()
        end = 130000 if self.path == '/cut' and not start else len(DATA)
        self.wfile.write(DATA[start:end])


class TestResume(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.part = Path(tmp.name) / (SHA + '.part')
        self.server = HTTPServer(('127.0.0.1', 0), Feed)
        self.server.calls = []
        Thread(target=self.server.serve_forever, args=(0.01,), daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.url = f'http://127.0.0.1:{self.server.server_port}/'

    def test_cut(self):
        resume.download(self.url+'cut', self.part, SHA, lambda _: None)
        self.assertEqual(self.server.calls, [0, 130000])
        self.assertEqual(self.part.read_bytes(), DATA)

    def test_saved(self):
        self.part.write_bytes(DATA[:12345])
        resume.download(self.url, self.part, SHA)
        resume.download(self.url, self.part, SHA)
        self.assertEqual(self.server.calls, [12345])

    def test_fallback(self):
        for mode in ['ignore', 'stale', 'normal']:
            self.part.write_bytes(b'bad')
            resume.download(self.url+mode, self.part, SHA)
            self.assertEqual(self.part.read_bytes(), DATA)

    def test_reject(self):
        self.part.write_bytes(b'abc')
        with self.assertRaises(ValueError):
            resume.download(self.url+'invalid', self.part, SHA)
        with self.assertRaises(resume.urllib.error.HTTPError):
            resume.download(self.url+'missing', self.part, SHA)
        self.assertEqual(self.server.calls, [3, 3])
        self.assertEqual(self.part.read_bytes(), b'abc')
        self.part.unlink()
        with self.assertRaises(ValueError):
            resume.download(self.url, self.part, '0'*64)
        self.assertFalse(self.part.exists())

    def test_handoff(self):
        self.part.write_bytes(DATA)
        args = ['raw', '--direct', '--verify='+SHA, '--offset=4096',
                'https://example.org/image.xz', '/dev/mock']
        with patch.object(subprocess, 'run') as pull:
            pull.return_value.returncode = 0
            self.assertEqual(resume.run(args, self.part.parent), 0)
            self.assertEqual(pull.call_args.args[0], [resume.PULL, *args[:4],
                                                     self.part.as_uri(), args[-1]])
        self.assertFalse(self.part.exists())


if __name__ == '__main__':
    unittest.main()
