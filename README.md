# mamorimi

**日本語** · [English](README.en.md)

**ESP32を使ったWi-Fi見守りセンサー**

mamorimiは、カメラやマイクを使わずに、離れて暮らす家族を見守るための無償ソフトです。お手持ちのESP32（マイコン）を家庭のWi-Fiにつなぐと、電波の変化から室内の動きの目安をスマホで確認できます。

[セットアップガイド](https://mamorimi.tooluu.co.uk/guide/) · [PCでUSB書き込み](https://mamorimi.tooluu.co.uk/writer/) · [設置例と検証データ](https://mamorimi.tooluu.co.uk/data/) · [English guide](https://mamorimi.tooluu.co.uk/guide/en)

**v0.1.2 試験公開版 · USB版 `usb-20261226-01`**　[配布ファイル](https://github.com/riosagg/mamorimi/releases/tag/v0.1.2) · [リリースノートと機種別の確認状況](docs/releases/v0.1.2.md) · [ライセンスと対応ソース](https://mamorimi.tooluu.co.uk/writer/licenses)

v0.1.2では、ESP32-C3でUSB書き込み後に初期設定が進まず、QRコードが表示されないことがある問題を修正しました。検知方法と通知条件はこれまでと同じです。

## どんなことができる？

- 朝、ルーターと本体の間を[最初に横切ったときだけ通知を受け取る](https://mamorimi.tooluu.co.uk/guide/#activity-alert)
- [24時間反応がなければ通知を受け取る](https://mamorimi.tooluu.co.uk/guide/#inactivity-alert)
- [Telegram](https://mamorimi.tooluu.co.uk/guide/#telegram)で最近の反応を確認する
- [かんたん設置チェック](https://mamorimi.tooluu.co.uk/guide/#placement-check)で、部屋に合わせて検知感度を調整する

Wi-FiルーターとESP32を結ぶ線の近くを通ると、動きに反応しやすくなります。[検証した部屋](https://mamorimi.tooluu.co.uk/data/)では、間にある厚さ約3cmの木製の引き戸を閉めたままでも、リビングでの動きに反応しました。

## 使い始める

ESP32-C3またはESP32-S3の対応基板（フラッシュメモリ4 MiB以上）、データ通信対応のUSBケーブル、ChromeかEdgeを使えるPC、スマホを用意します。Telegram通知を使う場合は、インターネットにつながる家庭の2.4 GHz Wi-Fiを用意します。

| 機種 | v0.1.2で確認したこと |
| --- | --- |
| **ESP32-C3（おすすめ）** | 設定済みの実機をv0.1からUSBで更新しました。設定を引き継ぎ、Wi-Fiへの再接続、計測の再開、スマホでのログイン、Telegramの返信を確認しました。 |
| **ESP32-S3（試験対応）** | ビルドと模擬USB試験を行いました。実機では未確認です。 |

C3の実機試験には `esptool` を使いました。今回の配布版では、ブラウザーからの書き込みと初回セットアップは実機で試していません。[試験の詳細](docs/releases/v0.1.2.md#確認した範囲)

ルーターが対応していれば、**家庭内の機器と分離できるゲストWi-Fi**をおすすめします。ダッシュボードを開くときは、スマホも本体と同じゲストWi-Fiにつなぎます。[ゲストWi-Fiの設定と確認](https://mamorimi.tooluu.co.uk/guide/#guest-wifi)

1. PCで[書き込みページ](https://mamorimi.tooluu.co.uk/writer/)を開き、手元の基板を選んでUSBで書き込みます。ログインが終わるまで、このページは開いたままにします。
2. QR①でスマホをESP32の設定用Wi-Fiにつなぎ、「家庭のWi-Fi（通常）」を選びます。[スマホのボタン①〜④](https://mamorimi.tooluu.co.uk/guide/#wifi)を順に押します。アドレスのコピー後も、④「Wi-Fi設定を保存」が終わるまでスマホのWi-Fiはそのままです。
3. 保存後、スマホを本体と同じルーターのWi-Fiに戻し、PCの書き込みページの[手順4から証明書を確認](https://mamorimi.tooluu.co.uk/guide/#certificate-warning)します。
4. 「確認OK」が出てアドレスも一致したら、**証明書の番号をコピーしたブラウザー**に戻ります。本体のアドレスを開いたタブでログインし、[置き場所での反応を確認](https://mamorimi.tooluu.co.uk/guide/#measure)します。
5. Telegramを使う場合はテスト通知を受け取り、ダッシュボードで受信を確認して登録します。自動通知は初期設定でオフです。[受け取りたい通知を選んで保存](https://mamorimi.tooluu.co.uk/guide/#notification-rules)します。

> **試験公開版について**　実際の動きと反応が合わないことや、通知が届かないことがあります。安否確認や緊急連絡には別の手段も用意してください。

「反応がなかったら」では、Wi-Fiの切断や計測の途切れを無反応の時間に加えません。復帰確認を含めて5分以内なら続きから、5分を超えるとゼロから数え直します。電源を切った場合もゼロに戻ります。[無反応の通知](https://mamorimi.tooluu.co.uk/guide/#inactivity-alert)・[中断のお知らせが届いたら](https://mamorimi.tooluu.co.uk/guide/#measurement-interrupted)

本体の更新は、設置先でPCとUSBケーブルを使って行います。再起動でログは消えるので、必要なCSVは更新前に保存してください。[USB更新の手順](https://mamorimi.tooluu.co.uk/guide/#firmware-update)

[画面の言語設定](docs/languages.md#日本語) · [English](docs/languages.md#english) · [简体中文](docs/languages.md#简体中文) · [Español](docs/languages.md#español)

## 免責事項

mamorimiは現状のまま提供されます。ご自身の判断と責任でご利用ください。

開発者および配布者は、動作や検知の精度、通知の到達を含め、いかなる保証もいたしません。mamorimiを利用したこと、または利用できなかったことによって生じた損害について、責任を負いません。ただし、法令または書面による合意に別の定めがある場合は、その定めに従います。

## 配布版を準備する

初回配布版はUSB専用です。C3／S3は同じソースと配布用設定から機種別にビルドします。開発用の診断機能とDNS・UDPの実験設定は含みません。Cloudflare Pages用の一括ZIPと、書き込みページ・日英ガイドの個別ZIPを用意します。[配布物の作成・公開手順](docs/publication.md)

配布するファームウェアを自分でビルドする場合は、書き込みページの「対応ソースを取得」で入手したZIPを展開し、同梱の `SOURCE.md` を参照してください。公開用リポジトリには、実験用の機能や試験用ツールも含まれます。[対応ソースと配布版の照合方法](docs/publication.md#ファームウェアのマニフェスト)

## 開発する

| 場所 | 内容 |
| --- | --- |
| [ダッシュボードのファームウェア](experiments/c3-csi-live/README.md) | C3／S3共通の計測、初期設定、暗号化保存、Telegram |
| [検知機能の開発計画案](docs/detection-roadmap.md) | 第0〜3段階の改善と検証結果、設置時の自動校正、環境変化への対応、実機評価の目標 |
| [公開用の書き込みページ](dashboard-installer/README.md) | Chrome／EdgeでのUSB書き込みと、基板ごとのQR表示 |
| [利用者ガイド](user-guide/README.md) | スマホ設定・設置・Telegramの案内と掲載画像の一覧 |
| [G0/G2計測ファーム](firmware/README.md)・[専用書き込みサイト](installer/README.md) | CSI取得や初期設定を評価するための開発用構成 |
| [開発状況](docs/development-status.md)・[並行開発の手順](docs/collaboration.md) | 実機試験の範囲、長時間運転や検知精度の評価、担当の分け方 |

ESP-IDFは [v5.5.7](docs/idf-version.txt) を使います。ローカルのビルド設定、機器別の設定用QR、Wi-Fi・Telegramの認証情報、生の計測データは非公開で管理します。

## ライセンス

- **独自コード**はAGPL v3です。書き込みページ、ダッシュボード、利用者ガイド、技術紹介ページのCSS・JavaScriptも含みます。[AGPL v3原文](LICENSE)
- **自作の文書・画像**はMITです。README、仕様書、利用者ガイド、技術紹介ページの本文・自作図などに適用します。[MIT原文](docs/LICENSE)

Copyright (c) 2026 riosagg。C3／S3ダッシュボード版の[リンク例外](LICENSE-EXCEPTION)は、ESP-IDF v5.5.7の指定した未改変ライブラリに限ります。公開済みのv0.1には[当時の例外](https://github.com/riosagg/mamorimi/blob/v0.1/LICENSE-EXCEPTION)が適用されます。

第三者のライブラリと素材は、それぞれのライセンスで提供します。[第三者の表示](THIRD_PARTY_NOTICES)・[ファームウェアの部品表](SBOM.cdx.json)・[書き込みページの部品表](dashboard-installer/SBOM.browser.cdx.json)・[配布時の扱い](docs/licensing.md)
