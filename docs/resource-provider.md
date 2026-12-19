# Resuming a systemd 263 transfer

Use a socket-activated io.systemd.ResourceProvider only on systems with a remote feed.
Set /usr/lib/tuxupdate/feed in the verified image to the HTTPS base without a trailing
slash. Enable tuxupdate-provider.socket and set the url-file source Path to
provider:[/run/tuxupdate-provider.sock]/feed. Keep Verify=yes, the existing keyring,
version checks and all match patterns. Local TuxOS file feeds continue to work directly.
No library, executable, or service in systemd is patched or overmounted.

The service runs per connection. It selects the active local seat, drops groups and
privileges and streams into the original systemd-pull process. Without an accessible
user home it streams without persistence. A loopback URL is reserved for the disposable
QEMU test. Both updatectl and the GUI use the normal systemd-sysupdated jobs.

Only the large .usr.raw or .usr.raw.xz resource is cached. For an interrupted request
the next acquisition replays the prefix locally and requests the remainder with HTTP
Range. A full HTTP 200 restarts cleanly. The provider refuses inconsistent ranges.
Chunked responses without a known length stream without persistence. Keep 1 GiB free.
An unlocked partial is discarded when another payload is requested or after 24 hours
by the user timer. A completed stream is discarded even when systemd rejects it.
The cache is untrusted. Only the original systemd verification can accept a transfer.

The CI test uses isolated keys, a local HTTP server, interrupted transfers, corrupt data,
a signed manifest, and an invalid signature. No test key belongs in the production image.
