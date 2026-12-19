#!/usr/bin/python3 -I
"""One socket-activated io.systemd.ResourceProvider transaction."""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import pwd
import re
import shutil
import socket
import stat
import subprocess
import sys
import time
import urllib.error
import urllib.request

BLOCK = 256 * 1024
LIMIT = 4 * 1024**3
RESERVE = 1024**3
METHOD = "io.systemd.ResourceProvider.AcquireResource"
PART = re.compile(r"ota-[a-f0-9]{64}\.part")


def drop_privileges():
    """Never open a home as root. Logged-out systems stream without a cache."""
    user = pwd.getpwnam("nobody")
    home = None
    try:
        output = subprocess.check_output(
            ["loginctl", "show-seat", "seat0", "-p", "ActiveSession", "--value"],
            text=True, timeout=5).strip()
        if re.fullmatch("[a-zA-Z0-9]+", output):
            uid = int(subprocess.check_output(
                ["loginctl", "show-session", output, "-p", "User", "--value"],
                text=True, timeout=5))
            if 1000 <= uid < 65534:
                candidate = pwd.getpwuid(uid)
                if candidate.pw_dir.startswith("/home/"):
                    user = candidate
                    home = Path(user.pw_dir)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError):
        pass
    os.setgroups([])
    os.setgid(user.pw_gid)
    os.setuid(user.pw_uid)
    if os.geteuid() == 0:
        raise PermissionError("Cannot serve resources as root")
    if home and home.is_dir() and home.stat().st_uid == os.getuid() and os.access(home, os.W_OK):
        return home / ".cache/tuxupdate"
    return None


class Redirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if not newurl.startswith("https://"):
            raise ValueError("Insecure redirect")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def open_url(url, offset):
    headers = {"Accept-Encoding": "identity"}
    if offset:
        headers["Range"] = f"bytes={offset}-"
    return urllib.request.build_opener(urllib.request.ProxyHandler({}), Redirect()).open(
        urllib.request.Request(url, headers=headers), timeout=45)


def announce(out, size):
    params = {} if size is None else {"size": size}
    out.write(json.dumps({"parameters": params}).encode() + b"\0")
    out.flush()


def cache_file(cache, url):
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = cache.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != os.getuid() or info.st_mode & 0o022:
        raise PermissionError("Unsafe cache directory")
    path = cache / ("ota-" + hashlib.sha256(url.encode()).hexdigest() + ".part")
    fd = os.open(path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600)
    try:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or info.st_uid != os.getuid() or info.st_mode & 0o077:
            raise PermissionError("Unsafe partial download")
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if info.st_size > LIMIT or time.time() - info.st_mtime > 86400:
            os.ftruncate(fd, 0)
        return path, os.fdopen(fd, "r+b")
    except BaseException:
        os.close(fd)
        raise


def prune(cache, keep=None):
    if not cache.is_dir() or cache.is_symlink():
        return
    for old in cache.iterdir():
        if old == keep or not PART.fullmatch(old.name):
            continue
        try:
            if keep is None and time.time() - old.lstat().st_mtime < 86400:
                continue
            fd = os.open(old, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
            try:
                if stat.S_ISREG(os.fstat(fd).st_mode):
                    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    old.unlink()
            finally:
                os.close(fd)
        except OSError:
            continue


def transfer(url, out, cache):
    # Only the large immutable root image is cached. Never replay metadata.
    if not cache or not url.endswith((".usr.raw.xz", ".usr.raw")):
        with open_url(url, 0) as response:
            if response.status != 200:
                raise ValueError("Unexpected response")
            announce(out, response.length)
            shutil.copyfileobj(response, out, BLOCK)
        return
    try:
        path, part = cache_file(cache, url)
    except PermissionError:
        return transfer(url, out, None)
    with part:
        prune(cache, path)
        offset = part.seek(0, os.SEEK_END)
        try:
            response = open_url(url, offset)
        except urllib.error.HTTPError as error:
            if not offset or error.code != 416:
                raise
            error.close()
            response = open_url(url, 0)
        with response:
            if response.status == 200:
                part.seek(0)
                part.truncate()
                offset = 0
            elif response.status != 206 or not offset:
                raise ValueError("Unexpected partial response")
            length = response.length
            if length is None and not offset:
                path.unlink()
                announce(out, None)
                shutil.copyfileobj(response, out, BLOCK)
                return
            if not length or offset + length > LIMIT:
                raise ValueError("Invalid payload length")
            size = offset + length
            if offset and response.headers.get("Content-Range") != f"bytes {offset}-{size-1}/{size}":
                path.unlink()
                raise ValueError("Inconsistent Content-Range")
            if shutil.disk_usage(cache).free < length + RESERVE:
                raise OSError(28, "Not enough free storage")
            announce(out, size)
            part.seek(0)
            remaining = offset
            while remaining:
                chunk = part.read(min(remaining, BLOCK))
                if not chunk:
                    raise OSError("Partial file truncated")
                out.write(chunk)
                remaining -= len(chunk)
            while length:
                chunk = response.read1(min(length, BLOCK))
                if not chunk:
                    raise OSError("Truncated download")
                part.write(chunk)
                part.flush()
                length -= len(chunk)
                if not length:
                    # systemd checks the complete stream against the signed manifest.
                    # Discard even when a corrupt prefix causes verification failure.
                    path.unlink(missing_ok=True)
                out.write(chunk)
            out.flush()


def serve(conn, base, cache):
    request = bytearray()
    while len(request) < 4096:
        b = conn.recv(1)
        if b == b"\0":
            break
        if not b:
            return
        request += b
    else:
        raise ValueError("Oversized request")
    req = json.loads(request)
    name = req["parameters"]["name"]
    if (req.get("method") != METHOD or req.get("upgrade") is not True or
            not re.fullmatch(r"feed/[A-Za-z0-9][A-Za-z0-9._+-]{0,254}", name)):
        raise ValueError("Invalid request")
    with conn.makefile("wb") as out:
        try:
            transfer(base + "/" + name[5:], out, cache)
        except urllib.error.HTTPError as exc:
            if exc.code != 404:
                raise
            out.write(b'{"error":"io.systemd.ResourceProvider.NoSuchResource"}\0')


if __name__ == "__main__":
    os.umask(0o077)
    if sys.argv[1:] == ["--clean"] and os.getuid() != 0:
        prune(Path.home() / ".cache/tuxupdate")
    else:
        base = Path("/usr/lib/tuxupdate/feed").read_text().strip()
        if not (re.fullmatch(r"https://[a-zA-Z0-9.-]+(/[a-zA-Z0-9_-]+)*", base)
                or base == "http://127.0.0.1:8080"):
            raise ValueError("Invalid system feed")
        cache = drop_privileges()
        with socket.socket(fileno=0) as conn:
            conn.settimeout(120)
            serve(conn, base, cache)
