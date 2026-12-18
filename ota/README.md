### Resumable raw downloads (experimental, opt-in)

At image build time, after installing systemd-container and tuxupdate, save
the matching original helper before enabling the override in the image.

    install -Dm755 /usr/lib/systemd/systemd-pull /usr/lib/tuxupdate/systemd-pull.real
    install -Dm644 /usr/share/tuxupdate/50-resume.conf /usr/lib/systemd/system/systemd-sysupdated.service.d/50-resume.conf

Remove any other bind targeting the same helper in the image configuration.
Recreate the copy on every systemd build. Check dynamic linking in the image.
Only enable on systems with persistent writable /var/cache and enough room
for the compressed image plus 256 MiB. This space is separate from A/B slots.
The cache is root-only. A completed download is checked against the supplied
SHA256 and handed to the original helper via file URI with verification intact.
Only HTTPS direct raw transfers with an explicit SHA256 use the cache.
Retries use HTTP/1.1 and Range. A full response replaces the partial file.
Servers must provide Content-Length. An interrupted process leaves a partial
file for the next invocation. Old unrelated parts expire after one day on use.
The systemd progress indicator may stall during staging.

Run python3 tests/test_resume.py. Before rollout test the installed service
with the actual sysupdate command arguments, HTTPS redirects, local file input,
a disconnect, a restarted job, vacuum, reboot and rollback on both architectures.
