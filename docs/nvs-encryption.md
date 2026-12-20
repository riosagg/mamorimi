# 保存設定の暗号化とUSB復旧

対象はESP32-C3／S3用のmamorimiダッシュボードファームです。Wi-FiとTelegramの登録、ダッシュボードのパスワード検証値、通知条件、旅行モード、設定用QRの元になる鍵とHTTPSの鍵を本体の暗号化領域に保存します。

## 最初の1回

1. パソコンから対象機種のファームウェアをUSBで書き込みます。mamorimiの旧レイアウトからの更新でも既存設定は本体に残ります。
   PCの導入ページは書き込み前に、基板のRAMだけで鍵と移行状態を検査します。設定領域はRAM上のコピーで処理し、PCへ返すのは判定結果だけです。非対応の鍵・既存データとの衝突・判定不能の場合は、以前のファームを保持したまま停止します。
2. USB導入ページに鍵の保存の確認が出たら、対象の本体を確認して続けます。本体が機器固有の鍵を作り、eFuseの `KEY5` に一度だけ保存します。この書き込みは取り消せません。保留した場合は「書き込み済みの本体を読む」から再開できます。
3. 設定済みの本体はいつものダッシュボードへ戻ります。新しい本体は設定用QRから「家庭のWi-Fi（通常）」か「スマホと直結（実験用）」へ進みます。

USBコンソールを使う場合は115200 baudで `nvs-status` を送ります。`activation_required` が返ったときに、上の確認を済ませてから `nvs-protect` を送ると有効になります。完了すると `ready` になり、QRを読み取れます。

## USB更新と復旧

- 初回の移行では、ブートローダー、パーティション表、アプリの3点が必要です。ESP-IDFでは対象機種のビルドから通常の `idf.py flash` を使います。移行後は同じ構成のUSB更新やアプリのみの更新で設定を保持できます。
- 移行中に電源が落ちた場合は、USBを接続し直して起動します。鍵がすでに保存できていれば、フラッシュに記録した段階から移行を再開します。鍵の保存前だった場合は、USBで確認画面が再度表示されます。
- Wi-Fi変更やパスワード紛失時は、電源を入れた状態でBOOTを5秒以上押して離し、設定用QRを使います。設定領域自体の読み込みに失敗した場合は、EN／RESETで再起動し、必要なら同じ構成のファームをUSBで再書き込みします。
- 全フラッシュ消去が必要な場合は、同じ機器へファームを書き直したあと、USBの確認で元の鍵を再利用できます。コンソールでは `reuse_required` に対して `nvs-reuse` を使います。全消去するとWi-Fi、Telegram、パスワード、QRと証明書の元になる情報も再設定が必要です。
- 暗号化前のファームは旧設定領域を使用します。移行後の更新・復旧には暗号化対応版を使ってください。

## 実装

既存のNVS、PHY、2 MiBアプリのアドレスを維持し、空いていた領域に暗号化NVS（32 KiB）と移行段階の記録領域（12 KiB）を追加します。移行では `csi_live` と `csi_identity` の値を本体内でコピーし、領域を開き直してSHA-256で照合してから旧NVS全体を消去します。ほかのアプリの名前空間が見つかった場合は、旧領域を保持して移行を停止します。通常動作ではWi-Fiドライバの設定をRAMに置きます。移行段階の記録には設定値を含めません。移行完了の記録と暗号化領域の確認値を読み取った後に限り、ドライバ用NVSの空きページ不足や非対応の形式から、その領域を初期化して復帰します。

鍵はeFuseに保存し、HMAC周辺回路でNVSのAES-XTS鍵を導出します。フラッシュ単体の読み出しから保存設定を守る機能です。任意のファームウェアを実行できる物理アクセスへの対策は、Secure Bootなどを含む別の工程です。[EspressifのC3向け仕様](https://docs.espressif.com/projects/esp-idf/en/v5.4.1/esp32c3/api-reference/storage/nvs_encryption.html#nvs-encryption-hmac-peripheral-based-scheme) · [S3向け仕様](https://docs.espressif.com/projects/esp-idf/en/v5.4.1/esp32s3/api-reference/storage/nvs_encryption.html#nvs-encryption-hmac-peripheral-based-scheme)

USBページの事前判定には `tools/usb-storage-check/` のRAM専用プログラムを使います。ESP-IDF v5.4.1でこのディレクトリを開き、対象ごとに次のようにビルドします。ESP32-S3では `esp32c3` を `esp32s3` に置き換えます。

```sh
idf.py -B build/esp32c3 -DIDF_TARGET=esp32c3 -DSDKCONFIG="$PWD/build/esp32c3/sdkconfig" -DSDKCONFIG_DEFAULTS=ram.defaults build
```

生成した `mamorimi_storage_check.bin` を導入ページの `firmware/<対象>/storage-check.bin` に置き、マニフェストの `storageCheck` にサイズとSHA-256を記載します。ページがUSBでRAMへ送り、基板の再接続時に機種とMACアドレスを再照合します。このプログラムはUSBでRAMに転送します。[EspressifのRAM実行手順](https://docs.espressif.com/projects/esptool/en/release-v4/esp32s3/esptool/advanced-commands.html#load-a-binary-to-ram-load-ram)

## 確認結果

### ESP32-S3実機（2026-11-28、JST）

| 確認項目 | 結果 |
|---|---|
| USB更新 | 旧NVSを保持したまま、ブートローダー、パーティション表、アプリ（1,141,680 B）を書き込んだ。3点の読み戻しがビルド成果物のSHA-256と一致した。 |
| eFuseと設定移行 | 未使用の `KEY5` に本体で生成した鍵を保存した。用途が `HMAC_UP` になり、鍵に読み取り・書き込み保護が掛かったことを確認した。再起動後も `nvs-status` は `ready` になり、保存済み設定を読み込めた。 |
| Wi-Fiとダッシュボード | 再起動後にスマホ直結モードへ復帰した。続いて設定用QRから保存済みの家庭Wi-Fiを選び、SSIDとパスワードの再入力なしで再接続した。HTTPSは更新前と同じ証明書で応答し、ダッシュボードのパスワード設定も引き継がれた。 |
| Telegram | 家庭Wi-Fiでの再起動後に、登録済みの通知先への再起動通知をTelegramが受理した。利用者がいつものBotの「状態を確認」を押し、返信が届くことも確認した。 |

### ビルドと模擬試験

ESP-IDF v5.4.1でC3／S3のビルドが成功した。`tests/run-storage.sh` で設定の引き継ぎ、移行途中の電源断からの再開、照合失敗時の旧設定の保持を確認した。ブラウザからのUSB更新と鍵の保存確認も模擬試験で確認した。

2026年12月6日、新品のESP32-C3で初回の鍵保存、家庭Wi-Fiの登録と再接続、Telegramのテスト受信を確認した。旧版のWi-Fi・Telegram設定を暗号化領域へ移行する経路は、C3では模擬試験まで。[初回導入の確認結果](wifi-onboarding.md#確認結果と残る試験)
