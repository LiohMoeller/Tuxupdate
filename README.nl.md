# Tuxphone Update

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Native Qt 6- en Kirigami-app voor ondertekende Tuxphone-systeemupdates.

## Architectuur

De app draait niet als root en gebruikt de systemd-service `org.freedesktop.sysupdate1`. Er wordt geen tweede update-engine gebouwd: de app en `updatectl` gebruiken dezelfde systemd-sysupdated-service en Polkit-autorisatie.

De gekozen versie blijft vast tijdens controle, download en installatie. De bestaande OTA-handtekeningen, controlesommen en OpenPGP-sleutels blijven leidend.

## Bouwen

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

GitHub Actions bouwt Debian-pakketten voor ARM64 en AMD64.

## Beveiliging en beperkingen

De app draait nooit als root. systemd-sysupdated en Polkit voeren bevoorrechte handelingen uit. De D-Bus-API van systemd 262 is nog experimenteel. De API levert een percentage en taaktype, maar geen betrouwbare byteaantallen, snelheid of resterende tijd; deze waarden worden niet nagebootst.

QEMU-tests vervangen geen tests op echte hardware. Het SDM845-OTA-kanaal blijft geblokkeerd totdat het opstartprobleem van de OnePlus 6 is opgelost en goedgekeurd.

## Projectstatus

De ontwikkeling is bezig. Een geslaagde build is geen hardwarekwalificatie of productierelease.

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Tuxphone Installer](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Tuxphone-website](https://tuxphone.spacefun.ch/)
- [Spacefun-community](https://spacefun.ch/community)
