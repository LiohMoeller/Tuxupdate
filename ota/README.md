### Resumable raw downloads (experimental, opt-in)

At image build time, after installing systemd-container and tuxupdate, save
the matching original helper before enabling the override in the image.

    install -Dm755 /usr/lib/systemd/systemd-pull /usr/lib/tuxupdate/systemd-pull.real
    install -Dm644 /usr/share/tuxupdate/50-resume.conf /usr/lib/systemd/system/systemd-sysupdated.service.d/50-resume.conf

    install -Dm644 /usr/share/tuxupdate/tuxupdate-cache.service /usr/lib/systemd/system/tuxupdate-cache.service
    install -Dm644 /usr/share/tuxupdate/tuxupdate-cache.timer /usr/lib/systemd/system/tuxupdate-cache.timer
    systemctl enable tuxupdate-cache.timer

Remove competing helper overrides. Recreate the original copy on every systemd
build. Require a separate mounted /home. Only /home/.tuxupdate-cache (root,
0700) is bound at /var/cache/tuxupdate inside systemd-sysupdated. The host
path outside the service namespace is only a CacheDirectory mount point.
Maintenance locks the same files on /home without a user login. Both paths
reject a missing mount or storage on the root filesystem. Verify this mount
inside the service sandbox before rollout. Never stage on the root partition.

One SHA256-named partial survives. A different verified raw payload removes
the previous partial under the writer lock before requesting data. Tuxphone
EFI and verity sidecars bypass staging. The timer checks hourly for 24 hours
of inactivity and skips locked downloads. Limit each payload to 4 GiB and
check for 1 GiB free headroom before and during writes. HTTP/1.1 Range needs
Content-Length. Full responses replace partial data. Recheck SHA256 before
handing the file URI to the original helper with verification still enabled.
Progress may stall during staging.

Run python3 tests/test_resume.py. Before rollout test actual sysupdated
arguments, service mounts, timer, HTTPS redirects, file input, interrupted
downloads, vacuum, reboot and rollback on both architectures.
