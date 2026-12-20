## GitHub Pages installer

`assets/vendor/esptool.js` と `assets/vendor/qrcode.js` は、表の版のnpm配布物から取得したファイルです。`esptool.js` にはUSB書き込み用のRAMプログラムも含まれます。

| 部品 | 版 | ライセンス | 同梱する原文 |
| --- | --- | --- | --- |
| [esptool-js](https://github.com/espressif/esptool-js/tree/v0.7.1) | 0.7.1 | Apache-2.0 | `licenses/esptool-js-0.7.1-APACHE-2.0.txt` |
| [atob-lite](https://www.npmjs.com/package/atob-lite/v/2.0.0) | 2.0.0 | MIT | `licenses/atob-lite-2.0.0.txt` |
| [pako](https://github.com/nodeca/pako/tree/2.1.0) | 2.1.0 | MIT AND Zlib | `licenses/pako-2.1.0.txt`、`licenses/pako-2.1.0-zlib.txt` |
| [esp-flasher-stub](https://github.com/espressif/esp-flasher-stub/releases/tag/v1.2.2) | 1.2.2 | Apache-2.0 OR MIT | `licenses/esp-flasher-stub-1.2.2-APACHE-2.0.txt`、`licenses/esp-flasher-stub-1.2.2-MIT.txt` |
| [qrcode-generator](https://github.com/kazuhikoarase/qrcode-generator/tree/js2.0.4) | 2.0.4 | MIT | `licenses/qrcode-generator-2.0.4-MIT.txt` |

原文の取得元とSHA-256は `licenses/manifest.json` に記載しています。`SBOM.browser.cdx.json` はこの書き込みページの部品表です。`SBOM.cdx.json` はファームウェアの主要部品・SDK・PC用ツールの一覧です。
