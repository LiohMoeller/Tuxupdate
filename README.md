# Tuxupdate

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Qt 6 / Kirigami system update client for Tuxphone and future TuxOS integration.

Run `tuxupdate` to open the app. The user timer is `tuxupdate-check.timer`.

## Architecture

Tuxupdate is a non-root desktop client for the system service `org.freedesktop.sysupdate1`. It does not implement a second update engine. The service and `updatectl` are provided by the systemd 262 `systemd-container` package. Both clients use the same systemd-sysupdated job manager and Polkit authorization.

The application pins the exact version returned by `CheckNew()`, then invokes `Acquire(version)` and `Install(version)` for that same version. The systemd transfer definitions retain the existing signed checksum manifest, OpenPGP key pinning, partition matching and UKI verification.

## Build

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Debian packages are built for ARM64 and AMD64 by GitHub Actions.

## Security and current limitations

- The GUI never runs as root. Privileged operations are delegated to systemd-sysupdated and authorized by its Polkit policy.
- The update version is fixed between review, acquisition and installation.
- Existing signed Tuxphone OTA metadata and payload verification remain authoritative.
- systemd's D-Bus API is experimental and versioned with systemd. This client targets the API shipped with Tuxphone's systemd 262 series.
- systemd exposes job percentage and job type, but not trustworthy byte counters, throughput or ETA. The application does not invent these values.
- Hardware boot qualification is separate from QEMU testing. The SDM845 OTA feed remains quarantined until the OnePlus 6 boot failure is resolved and explicitly approved.

## Development status

This repository is under active development. A successful compile is not a hardware qualification or a production release. Do not enable this client on a device until the full integration and physical-device tests are complete.

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Tuxphone Installer](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Tuxphone website](https://tuxphone.spacefun.ch/)
- [Spacefun Community](https://spacefun.ch/community)

<!-- CI: validate the consolidated eight-language retry and recovery catalogs at the latest main revision. -->

<!-- Release trigger: v0.1.0-alpha10 -->
