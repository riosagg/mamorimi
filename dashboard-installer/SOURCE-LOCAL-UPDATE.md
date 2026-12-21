# 対応ソース / Corresponding source

`{{ firmware_version }}` はESP32-C3とESP32-S3用の更新対応版です。ファームウェアとRAM用の互換性確認プログラムを作ったソースを同梱しています。ソースファイルごとのSHA-256一覧を照合した値は `{{ source_sha256 }}` です。mamorimiの独自コードはAGPL v3です。リンク例外の対象は列挙したコミットとファイルに限られます。[AGPL v3](../LICENSE) · [リンク例外](../LICENSE-EXCEPTION) · [第三者のライセンス](../THIRD_PARTY_NOTICES)

This archive includes the source for release `{{ firmware_version }}` and its RAM-only compatibility check. The SHA-256 of the sorted source checksums is `{{ source_sha256 }}`. The `writer/` directory contains the editable installer and its license page. The mamorimi code is licensed under the AGPL v3. The dashboard linking exception covers only the unmodified archives at the commits listed in LICENSE-EXCEPTION.

自作の文書・画像にはMITを適用します。[MIT原文](../docs/LICENSE)

Original documentation and images are available under the MIT License. [MIT license text](../docs/LICENSE)

## ファームウェアのビルドと署名 / Building and signing

再帰チェックアウトしたESP-IDF v5.5.7の `90072eb93770b5edeea9fe97456a240fc71645fd` を使います。C3／S3用ツールチェーンをインストールして `export.sh` を読み込んだあと、展開先のルートで実行します。署名鍵は配布者が個別に保管するRSA-3072の秘密鍵です。自分でビルドして使う場合は、自分の鍵で署名した版をUSBで最初に書き込みます。以後は同じ鍵で署名した、より新しい版をダッシュボードから適用できます。

Activate the pinned ESP-IDF v5.5.7 toolchain for ESP32-C3 and ESP32-S3. Use your own RSA-3072 signing key for your builds. Install the first build over USB to establish trust in that key. Subsequent dashboard updates use newer images signed with the same key.

```sh
for target in esp32c3 esp32s3; do
    (
        cd experiments/c3-csi-live
        idf.py -B "build/$target" -DIDF_TARGET="$target" \
            -DPROJECT_VER={{ firmware_version }} \
            -DSDKCONFIG="$PWD/build/$target/sdkconfig" \
            -DSDKCONFIG_DEFAULTS='sdkconfig.defaults;sdkconfig.local-update' build
        python -m espsecure sign_data --version 2 --keyfile "$MAMORIMI_SIGNING_KEY" \
            --output "build/$target/mamorimi-signed.bin" "build/$target/mamorimi_csi_live.bin"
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

USB導入では `bootloader/bootloader.bin`、`partition_table/partition-table.bin`、署名済みアプリ、`ota_data_initial.bin` を配布先の `firmware/manifest.json` のアドレスに書き込みます。ダッシュボードには署名済みアプリを渡します。ZIP内の `SHA256SUMS` で同梱ファイルを照合できます。

For the first USB installation, use the bootloader, partition table, signed application, and `ota_data_initial.bin` at the addresses listed in `firmware/manifest.json`. For a dashboard update, select the signed application file. `SHA256SUMS` covers the files in this archive.
