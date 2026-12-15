# Tuxphone Update

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Applicazione nativa Qt 6 e Kirigami per gli aggiornamenti di sistema firmati di Tuxphone.

## Architettura

L'applicazione non viene eseguita come root e utilizza il servizio systemd `org.freedesktop.sysupdate1`. Non introduce un secondo motore: l'app e `updatectl` condividono systemd-sysupdated e l'autorizzazione Polkit.

La versione selezionata rimane invariata durante verifica, download e installazione. Le firme OTA, gli hash e le chiavi OpenPGP esistenti restano l'autorità di verifica.

## Compilazione

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

GitHub Actions crea pacchetti Debian per ARM64 e AMD64.

## Sicurezza e limiti

L'app non viene mai eseguita come root. Le operazioni privilegiate sono gestite da systemd-sysupdated e Polkit. L'API D-Bus di systemd 262 è ancora sperimentale. Fornisce percentuale e tipo di attività, ma non byte, velocità o tempo residuo affidabili: questi dati non vengono simulati.

I test QEMU non sostituiscono le prove su hardware. Il canale OTA SDM845 rimane bloccato finché il problema di avvio di OnePlus 6 non sarà risolto e approvato.

## Stato del progetto

Lo sviluppo è in corso. Una compilazione riuscita non equivale a una convalida hardware o a una versione di produzione.

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Installer Tuxphone](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Sito Tuxphone](https://tuxphone.spacefun.ch/)
- [Community Spacefun](https://spacefun.ch/community)
