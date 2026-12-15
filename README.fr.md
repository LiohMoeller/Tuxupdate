# Tuxphone Update

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Application native Qt 6 et Kirigami pour les mises à jour système signées de Tuxphone.

## Architecture

L'application fonctionne sans privilèges root et utilise le service systemd `org.freedesktop.sysupdate1`. Elle ne crée pas de deuxième moteur de mise à jour : l'application et `updatectl` utilisent le même service systemd-sysupdated et les mêmes règles Polkit.

La version choisie est conservée à l'identique entre la vérification, le téléchargement et l'installation. Les signatures, sommes de contrôle et clés OpenPGP du mécanisme OTA existant restent la référence.

## Compilation

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Les paquets Debian ARM64 et AMD64 sont construits par GitHub Actions.

## Sécurité et limites

L'application ne fonctionne jamais en root. systemd-sysupdated et Polkit exécutent les opérations privilégiées. L'API D-Bus de systemd 262 est encore expérimentale. Elle fournit un pourcentage et une phase, mais pas de compteurs d'octets, de vitesse ou de durée restante fiables ; ces valeurs ne sont donc pas simulées.

Les tests QEMU ne remplacent pas les essais sur appareil. Le canal OTA SDM845 reste bloqué jusqu'à la résolution et l'approbation du problème de démarrage du OnePlus 6.

## État du projet

Le développement est en cours. Une compilation réussie ne constitue ni une validation matérielle ni une version de production.

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Installateur Tuxphone](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Site Tuxphone](https://tuxphone.spacefun.ch/)
- [Communauté Spacefun](https://spacefun.ch/community)
