# Tuxphone Update

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Aplicación nativa Qt 6 y Kirigami para las actualizaciones de sistema firmadas de Tuxphone.

## Arquitectura

La aplicación no se ejecuta como root y utiliza el servicio systemd `org.freedesktop.sysupdate1`. No crea un segundo motor de actualización: la aplicación y `updatectl` comparten systemd-sysupdated y la autorización de Polkit.

La versión seleccionada se mantiene fija durante la revisión, descarga e instalación. Las firmas OTA, las sumas de comprobación y las claves OpenPGP existentes siguen siendo la autoridad de verificación.

## Compilación

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

GitHub Actions genera paquetes Debian para ARM64 y AMD64.

## Seguridad y limitaciones

La aplicación nunca se ejecuta como root. systemd-sysupdated y Polkit gestionan las operaciones privilegiadas. La API D-Bus de systemd 262 sigue siendo experimental. Proporciona porcentaje y tipo de tarea, pero no bytes, velocidad ni tiempo restante fiables; esos valores no se simulan.

Las pruebas QEMU no sustituyen las pruebas en hardware. El canal OTA SDM845 seguirá bloqueado hasta resolver y aprobar el problema de arranque del OnePlus 6.

## Estado del proyecto

El desarrollo continúa. Una compilación correcta no equivale a una validación de hardware ni a una versión de producción.

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Instalador Tuxphone](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Sitio web de Tuxphone](https://tuxphone.spacefun.ch/)
- [Comunidad Spacefun](https://spacefun.ch/community)
