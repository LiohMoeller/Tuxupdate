# Tuxphone Update

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Aplicativo nativo em Qt 6 e Kirigami para atualizações de sistema assinadas do Tuxphone.

## Arquitetura

O aplicativo não é executado como root e usa o serviço systemd `org.freedesktop.sysupdate1`. Ele não cria um segundo mecanismo de atualização: o aplicativo e o `updatectl` usam o mesmo systemd-sysupdated e a autorização do Polkit.

A versão selecionada permanece fixa durante a análise, o download e a instalação. As assinaturas OTA, os hashes e as chaves OpenPGP existentes continuam sendo a autoridade de verificação.

## Compilação

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

O GitHub Actions cria pacotes Debian para ARM64 e AMD64.

## Segurança e limitações

O aplicativo nunca é executado como root. O systemd-sysupdated e o Polkit gerenciam as operações privilegiadas. A API D-Bus do systemd 262 ainda é experimental. Ela fornece porcentagem e tipo de tarefa, mas não oferece contadores confiáveis de bytes, velocidade ou tempo restante; esses valores não são simulados.

Os testes no QEMU não substituem os testes em hardware real. O canal OTA SDM845 continuará bloqueado até que o problema de inicialização do OnePlus 6 seja resolvido e aprovado.

## Status do projeto

O desenvolvimento está em andamento. Uma compilação bem-sucedida não significa validação de hardware nem uma versão de produção.

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Instalador Tuxphone](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Site do Tuxphone](https://tuxphone.spacefun.ch/)
- [Comunidade Spacefun](https://spacefun.ch/community)
