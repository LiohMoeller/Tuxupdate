# Tuxphone Update

[Deutsch](README.de.md) · [English](README.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md) · [Nederlands](README.nl.md) · [Português (Brasil)](README.pt-BR.md) · [日本語](README.ja.md)

Tuxphone の署名付きシステム更新を行う、Qt 6 と Kirigami によるネイティブアプリケーションです。

## アーキテクチャ

アプリは root 権限で実行されず、systemd の `org.freedesktop.sysupdate1` サービスを利用します。独自の更新エンジンは実装せず、アプリと `updatectl` は同じ systemd-sysupdated と Polkit 認証を使用します。

確認したバージョンをダウンロードとインストールの両方で固定します。既存の OTA 署名、チェックサム、OpenPGP 鍵による検証を維持します。

## ビルド

```sh
sudo apt install cmake g++ qt6-base-dev qt6-declarative-dev qml6-module-org-kde-kirigami qml6-module-qtquick-controls
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

GitHub Actions は ARM64 と AMD64 向けの Debian パッケージをビルドします。

## セキュリティと制限

アプリは root で実行されません。特権操作は systemd-sysupdated と Polkit が担当します。systemd 262 の D-Bus API はまだ実験的です。取得できるのは進捗率とジョブ種別であり、信頼できるバイト数、速度、残り時間は提供されません。そのような値を推測して表示することはありません。

QEMU テストは実機テストの代わりにはなりません。OnePlus 6 の起動問題が解決し承認されるまで、SDM845 OTA チャネルは停止したままです。

## プロジェクトの状態

開発中です。ビルド成功は実機検証や製品版リリースを意味しません。

- [Tuxphone](https://github.com/LiohMoeller/Tuxphone)
- [Tuxphone Installer](https://github.com/LiohMoeller/Tuxphone-Installer)
- [Tuxphone ウェブサイト](https://tuxphone.spacefun.ch/)
- [Spacefun コミュニティ](https://spacefun.ch/community)
