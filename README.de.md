# Tuxphone Update

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Native Qt-6-/Kirigami-Anwendung für signierte Tuxphone-Systemupdates.

## Architektur

Tuxphone Update läuft ohne Root-Rechte und kommuniziert mit `org.freedesktop.sysupdate1`. Es gibt keine zweite Update-Engine: App und `updatectl` verwenden denselben systemd-sysupdated-Dienst und dessen Polkit-Autorisierung.

Die App bindet Download und Installation an exakt dieselbe zuvor angezeigte Version. Die vorhandenen signierten OTA-Metadaten, Prüfsummen, OpenPGP-Schlüssel und Partitionsprüfungen bleiben massgeblich.

## Bauen

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

GitHub Actions baut Debian-Pakete für ARM64 und AMD64.

## Sicherheit und Einschränkungen

- Die grafische App läuft niemals als root.
- Privilegierte Vorgänge übernimmt systemd-sysupdated mit Polkit.
- Die signierte OTA-Prüfung bleibt vollständig beim bestehenden systemd-Backend.
- Die D-Bus-Schnittstelle ist in systemd 262 noch experimentell.
- systemd liefert Prozentfortschritt und Jobtyp, aber keine verlässlichen Byte-Zähler, Geschwindigkeit oder Restzeit. Diese Werte werden nicht simuliert.
- Die Hardwarefreigabe ist von QEMU-Tests getrennt. Der SDM845-OTA-Kanal bleibt bis zur Klärung des OnePlus-6-Bootfehlers gesperrt.

## Projektstatus

Die Entwicklung läuft. Ein erfolgreicher Build ist noch keine Hardwarefreigabe und kein produktionsreifes Release.

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Tuxphone Installer](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Tuxphone Website](https://tuxphone.spacefun.ch/)
- [Spacefun Community](https://spacefun.ch/community)
