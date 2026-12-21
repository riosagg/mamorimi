# 対応ソース / Corresponding Source

`{{ firmware_version }}` はESP32-C3とESP32-S3向けです。mamorimiの独自コードはAGPL v3です。第7条の追加許可の対象はリンク例外に列挙したコミットとファイルに限られます。[AGPL v3](../LICENSE)・[リンク例外](../LICENSE-EXCEPTION)・[第三者のライセンス](../THIRD_PARTY_NOTICES)

This release supports USB updates only. The mamorimi code in this C3/S3 release is licensed under AGPL v3. The additional permission applies only to the commits and archives listed in LICENSE-EXCEPTION. The source ZIP includes mamorimi's build inputs and the browser writer files. Obtain the matching upstream sources below. The build commands apply to both languages.

自作の文書・画像にはMITを適用します。[MIT原文](../docs/LICENSE)

Original documentation and images are available under the MIT License. [MIT license text](../docs/LICENSE)

## mamorimiのソース / mamorimi source

配布ページの「対応ソースを取得」から `source/mamorimi-source.zip` をダウンロードできます。展開したソースZIPには、この手順（`SOURCE.md`）も入っています。

| ディレクトリ / Directory | 内容 / Contents |
| --- | --- |
| `experiments/c3-csi-live/` | 計測・設定・Telegramを含むダッシュボードファームウェア / Dashboard firmware |
| `tools/usb-storage-check/` | 書き込み時に使うRAM対応の確認プログラム / RAM-only storage check |
| `writer/` | 配布ページで使う編集可能なHTML、CSS、JavaScript / Editable writer HTML, CSS and JavaScript |

この版では、PCからUSBで本体を更新します。ダッシュボードの更新画面と本体の更新受付は無効です。ファームウェアとRAM用の確認プログラムには、このZIPに収録したソースを使いました。ビルド入力のファイル名とSHA-256の一覧を照合した値は `{{ source_sha256 }}` です。同じ版のファームウェア情報とSHA-256は `firmware/manifest.json` を参照してください。展開先で `sha256sum -c SHA256SUMS` を実行すると、ソースZIP内のファイルを照合できます。

## ファームウェアをビルドする / Building the firmware

LinuxでESP-IDF v5.5.7を用意します。サブモジュールも取得してください。ESP-IDFのスクリプトがC3／S3用ツールチェーン `esp-14.4.0_20261030` を選び、コンポーネントマネージャーが依存ロックにあるmDNS 1.15.1を取得します。

```sh
git clone --branch v5.5.7 --recursive https://github.com/espressif/esp-idf.git
test "$(git -C esp-idf rev-parse HEAD)" = 90072eb93770b5edeea9fe97456a240fc71645fd
./esp-idf/install.sh esp32c3,esp32s3
. ./esp-idf/export.sh
```

次を展開したソースZIPのルートで実行します。C3・S3共通の `sdkconfig.usb-release` で改善版の検知を有効にし、USBコンソールからのログ操作を無効にします。以前の設定が残らないよう、新しい出力フォルダを使います。

Use a fresh build directory for each target. The shared `sdkconfig.usb-release` enables improved detection and disables USB console commands for debug logging on both boards.

両機種とも、無反応の計時は復帰確認を含む5分以内の中断で一時停止します。配布版はDNS応答が途切れたときの送信間隔が最大3.2秒、UDP受信キューがソケットごとに6件です。開発用のCPU・温度計測とCSI・DNSの詳細診断は無効です。ダッシュボードからのログ記録とCSV保存は利用できます。

On both boards, the inactivity timer pauses for interruptions of up to 5 minutes, including recovery checks. The USB release uses a maximum DNS retry interval of 3.2 seconds and a UDP receive queue of 6 datagrams per socket. Developer CPU, temperature, CSI and DNS diagnostics are disabled. Users can still record and export CSV logs from the dashboard.

```sh
for target in esp32c3 esp32s3; do
    (
        cd experiments/c3-csi-live
        idf.py -B "build/$target" -DIDF_TARGET="$target" \
            -DPROJECT_VER={{ firmware_version }} \
            -DSDKCONFIG="$PWD/build/$target/sdkconfig" \
            -DSDKCONFIG_DEFAULTS='sdkconfig.defaults;sdkconfig.usb-release' build
    )
    (
        cd tools/usb-storage-check
        idf.py -B "build/$target" -DIDF_TARGET="$target" \
            -DPROJECT_VER={{ firmware_version }} \
            -DSDKCONFIG="$PWD/build/$target/sdkconfig" \
            -DSDKCONFIG_DEFAULTS=ram.defaults build
    )
done
```

ダッシュボードの出力は `mamorimi_csi_live.bin`、`bootloader/bootloader.bin`、`partition_table/partition-table.bin` です。RAM用の出力は `mamorimi_storage_check.bin` です。配布ZIPではそれぞれ `firmware/<target>/mamorimi.bin`、`bootloader.bin`、`partition-table.bin`、`storage-check.bin` という名前を使います。ビルド時刻やELFの識別情報などで、再ビルドしたイメージのSHA-256は変わる場合があります。

ダッシュボードを開発用基板に書き込むときは、その機種のダッシュボードのビルドフォルダを指定して `idf.py -B build/<target> -p PORT flash` を実行できます。初回設定は書き込みページと利用者ガイドに沿って行います。RAM用のプログラムは書き込みページの事前確認に使います。

書き込みページを再構成するときは、配布用ZIPを展開して、ソースZIPの `writer/` にあるファイルを同名のファイルに重ねます。変更したファームウェアを配る場合は、`firmware/` 内のバイナリとマニフェストの版、サイズ、SHA-256を更新します。配る版に合わせて、対応ソースZIPも更新します。

## 依存のソース / Upstream source

上流ソースは下表の固定版から取得できます。ESP-IDF本体とサブモジュールの版は上記の再帰チェックアウトで揃います。使用する未改変の `.a` ファイルも、そのチェックアウトに含まれます。

ダッシュボードの[リンク例外](../LICENSE-EXCEPTION)は、下記のWi-Fi・PHYライブラリのうち、C3用6本、S3用5本の未改変アーカイブだけに適用します。実装ソースを省略できるのはこの11本だけです。mamorimi本体や改変部分、必要なビルド手順などの対応ソースは引き続き提供してください。

The dashboard linking exception covers only the six unmodified C3 archives and five unmodified S3 archives listed in LICENSE-EXCEPTION. A recursive ESP-IDF checkout supplies them under the paths below. You may omit only their implementation source. Provide all other Corresponding Source, including changes to mamorimi and the required build scripts.

| 部品 / Component | 対応するソース / Source |
| --- | --- |
| ESP-IDF、ブートローダー、FreeRTOS、lwIP、Mbed TLS、cJSON、HTTP Parser、TLSF、Wi-Fi認証 | [ESP-IDF v5.5.7 の固定コミットとサブモジュール](https://github.com/espressif/esp-idf/tree/90072eb93770b5edeea9fe97456a240fc71645fd) |
| Wi-Fi · `components/esp_wifi/lib` | [esp32-wifi-lib](https://github.com/espressif/esp32-wifi-lib/tree/28ba110ec55236d20796097a986cb21f6bf65760) |
| PHY · `components/esp_phy/lib` | [esp-phy-lib](https://github.com/espressif/esp-phy-lib/tree/5695f4f38108658bc4a33e4712c1ebcb34911434) |
| ESP32-S3のXtensa HAL | [固定コミットのソースをダウンロード（tar.gz）](https://codeload.github.com/foss-xtensa/xtensa-hal/tar.gz/b014610edd0096a0fbba4adbbbe124aa0d4a9158)・[Espressifのビルド記録](https://github.com/espressif/esp-idf/commit/3ce1fa70aa952afd78c0b7790fc50a2f9b55e5aa) |
| mDNS 1.15.1 | [ESP Component Registryのソース配布](https://components.espressif.com/components/espressif/mdns/versions/1.15.1/readme?language=en)・[固定コミット](https://github.com/espressif/esp-protocols/tree/587888b46aa6a6fd31d69144a6d36079b7adcbb0/components/mdns) |
| Newlib 4.3.0、GCC 14.4.0ランタイム | [Espressifのツールチェーンの固定リリース](https://github.com/espressif/crosstool-NG/releases/tag/esp-14.4.0_20261030)・[ソース取得とビルドの定義](https://github.com/espressif/crosstool-NG/tree/esp-14.4.0_20261030) |
| Mozilla CAデータと変換スクリプト | [固定版のPEMと変換コード](../licenses/mozilla-ca-source-notice.txt) |
| esptool-js 0.7.1 | [TypeScript、依存ロック、ビルド設定](https://github.com/espressif/esptool-js/tree/v0.7.1) |
| atob-lite 2.0.0、pako 2.1.0（zlib由来部分を含む） | [atob-liteのソース](https://registry.npmjs.org/atob-lite/-/atob-lite-2.0.0.tgz)・[pakoのソース](https://registry.npmjs.org/pako/-/pako-2.1.0.tgz) |
| esp-flasher-stub 1.2.2 | [RAM書き込みプログラムのソース](https://github.com/espressif/esp-flasher-stub/tree/v1.2.2) |
| qrcode-generator 2.0.4 | [JavaScriptと生成元のソース](https://github.com/kazuhikoarase/qrcode-generator/tree/js2.0.4) |

### ESP32-S3のXtensa HAL

`libxt_hal.a` はS3のダッシュボードとRAM用プログラムに組み込まれています。ESP-IDF v5.5.7のアーカイブは、Espressifのビルド記録にあるものとバイト単位で一致します。SHA-256は `4823e6c657199a6726f3163f15e1222edb85a8a33eeaafd2aad0cc06150cc4ec` です。元ソースは `foss-xtensa/xtensa-hal` の `b014610edd0096a0fbba4adbbbe124aa0d4a9158` です。元ソースのMIT原文と、リンクされた関数を含む4ファイルの著作権表示を同梱しています。[元ソースのMIT原文](../licenses/xtensa-hal-MIT.txt)・[ESP-IDFのヘッダーの著作権表示](../licenses/xtensa-MIT.txt)

HAL自体のビルド方法は、Espressifの記録にある `configure`、`make`、`strip` のコマンドを参照してください。使用されたコンパイラーは `xtensa-esp32s3-elf-gcc` 8.4.0（`esp-2021r1`）です。[ビルド記録](https://github.com/espressif/esp-idf/commit/3ce1fa70aa952afd78c0b7790fc50a2f9b55e5aa)・[ビルド時のS3用ヘッダー](https://github.com/espressif/esp-idf/tree/3ce1fa70aa952afd78c0b7790fc50a2f9b55e5aa/components/xtensa/esp32s3/include)・[ツールチェーンのリリース](https://github.com/espressif/crosstool-NG/releases/tag/esp-2021r1)

ネットでファームウェアを配布するときは、対応するソースZIPと各依存の入手案内をバイナリと同じ配布場所から取得できるようにします。外部の配布元を使うソースについても、利用者が対応版を入手できる状態を維持してください。[AGPL v3 第6条(d)](https://spdx.org/licenses/AGPL-3.0-only.html)
