#!/usr/bin/python3 -I
"""Resume verified raw OTA transfers inside systemd-sysupdated's namespace."""
import fcntl
import hashlib
import hmac
import http.client
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
from urllib.parse import urlsplit

CACHE = Path('/var/cache/tuxupdate')
PULL = '/usr/lib/tuxupdate/systemd-pull.real'
RESERVE = 1024**3
LIMIT = 4 * 1024**3


def purge(cache, keep=None):
    # Caller holds the same lock as the writer. Never follow user paths.
    for old in cache.glob('*.part'):
        if not re.fullmatch(r'[0-9a-f]{64}\.part', old.name):
            continue
        if keep is not None:
            remove = old != keep
        else:
            remove = time.time() - old.stat().st_mtime >= 86400
        if remove or old.stat().st_size > LIMIT:
            old.unlink()


def require_storage(path):
    if not os.path.ismount(path) or path.stat().st_dev == Path('/').stat().st_dev:
        raise ValueError('separate OTA cache storage required')


def maintain(cache):
    require_storage(cache.parent)
    cache.mkdir(mode=0o700, exist_ok=True)
    info = cache.lstat()
    if cache.is_symlink() or info.st_uid or info.st_mode & 0o077:
        raise ValueError('unsafe cache')
    with (cache / 'lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return
        purge(cache)



class SecureRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if not newurl.startswith('https://'):
            raise ValueError('insecure redirect')
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def matches(path, digest):
    with path.open('rb') as stream:
        return hmac.compare_digest(hashlib.file_digest(stream, 'sha256').hexdigest(), digest)


def download(url, path, digest, pause=time.sleep):
    opener = urllib.request.build_opener(SecureRedirect)
    for attempt in range(3):
        offset = path.stat().st_size if path.exists() else 0
        if offset and matches(path, digest):
            return
        headers = {'Accept-Encoding': 'identity'}
        if offset:
            headers['Range'] = f'bytes={offset}-'
        try:
            req = urllib.request.Request(url, headers=headers)
            with opener.open(req, timeout=45) as response:
                if response.headers.get('Content-Encoding', 'identity') != 'identity':
                    raise ValueError('encoded response')
                size = int(response.headers['Content-Length'] or '-1')
                if size <= 0:
                    raise ValueError('missing payload length')
                if response.status == 200:
                    offset = 0
                elif response.status == 206 and offset:
                    total = size + offset
                    if response.headers.get('Content-Range') != f'bytes {offset}-{total-1}/{total}':
                        raise ValueError('incorrect range')
                else:
                    raise ValueError('unexpected HTTP status')
                if size + offset > LIMIT:
                    raise ValueError('OTA cache limit exceeded')
                with path.open('ab' if offset else 'wb') as out:
                    if shutil.disk_usage(path.parent).free < size + RESERVE:
                        raise ValueError('insufficient OTA cache space')
                    while size:
                        block = response.read1(min(size, 256 * 1024))
                        if not block:
                            raise ConnectionError('short transfer')
                        if shutil.disk_usage(path.parent).free < len(block) + RESERVE:
                            raise ValueError('OTA reserve reached')
                        out.write(block)
                        size -= len(block)
                    out.flush()
                    os.fsync(out.fileno())
        except urllib.error.HTTPError as error:
            error.close()
            if error.code == 416 and offset and attempt < 2:
                path.unlink()
                continue
            raise
        except (ConnectionError, TimeoutError, urllib.error.URLError, http.client.HTTPException):
            if attempt == 2:
                raise
            pause(2 ** attempt)
            continue
        if matches(path, digest):
            return
        path.unlink()
        if not offset or attempt == 2:
            raise ValueError('SHA256 mismatch')


def run(args, cache=CACHE, helper=PULL):
    # Preserve all systemd arguments including destination, offset and verification.
    flat = ' '.join(args)
    checks = re.findall(r'(?:^| )--verify[= ]([0-9a-fA-F]{64})(?= |$)', flat)
    sources = [i for i, arg in enumerate(args) if arg.startswith('https://')]
    if ('raw' not in args or '--direct' not in args or len(checks) != 1
            or len(sources) != 1
            or urlsplit(args[sources[0]]).path.endswith(('.efi.xz', '.usr-verity.raw.xz',
                                                        '.usr-verity-sig.raw.xz'))):
        os.execv(helper, [helper, *args])
    if cache == CACHE:
        require_storage(cache)
    digest = checks[0].lower()
    index = sources[0]
    part = cache / (digest + '.part')
    with (cache / 'lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        purge(cache, keep=part)
        download(args[index], part, digest)
        local = args.copy()
        local[index] = part.as_uri()
        result = subprocess.run([helper, *local], pass_fds=(lock.fileno(),))
        if result.returncode == 0:
            part.unlink()
        return result.returncode


if __name__ == '__main__':
    try:
        if sys.argv[1:] == ['--maintain-tuxupdate-cache']:
            maintain(Path('/home/.tuxupdate-cache'))
        else:
            sys.exit(run(sys.argv[1:]))
    except Exception as exc:
        print('OTA resume failed:', type(exc).__name__, file=sys.stderr)
        sys.exit(1)
