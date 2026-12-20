# ライセンスと配布時の表示

mamorimiの独自コードはAGPL v3（`AGPL-3.0-only`）で提供します。著作権表示は **Copyright (c) 2026 riosagg**。自作の文書・画像にはMITを適用します。以前MITで入手した版は、そのライセンスに従って利用できます。[AGPL v3原文](../LICENSE)・[MIT原文](LICENSE)

C3／S3のダッシュボードには、ESP-IDF v5.4.1で実際にリンクされたWi-Fi・無線制御のアーカイブを対象とする、第7条の追加許可が付きます。対象アーカイブの実装ソースを省いて、リンク済みのファームウェアを配布できます。mamorimi本体とその改変、対応するビルド手順やスクリプトにはAGPL v3のソース提供条件が適用されます。[リンク例外の原文](../LICENSE-EXCEPTION)

第三者のソフトウェア、証明書データ、ライセンス原文はそれぞれの原条件で提供される。対象・用途・版・原文の保存先は [THIRD_PARTY_NOTICES](../THIRD_PARTY_NOTICES)、依存一覧は [SBOM](../SBOM.cdx.json) にまとめる。`licenses/manifest.json` に取得元と同梱文書のSHA-256を記録する。

## 確認範囲

USB配布版 `usb-20261220-01` の部品表は、書き込み用ZIPとその中の対応ソースZIPの `SBOM.cdx.json`（主要部品・SDK・PC用ツール24件）と `SBOM.browser.cdx.json`（ブラウザー用5件）です。配布版のライセンス原文・表示43件は `licenses/manifest.json` のSHA-256で照合できます。[対応ソースの確認方法](publication.md#ファームウェアのマニフェスト)

リポジトリ直下の部品表は開発用の一覧です。[書き込みページの部品表](../dashboard-installer/SBOM.browser.cdx.json)は[参照用ZIPの版](../dashboard-installer/release.json)に合わせています。配布ツールは、配布する版の識別子とファームウェアのビルド入力の照合値をZIPに記録します。

2026-11-27時点のESP-IDF v5.4.1、ダッシュボードのC3／S3のビルド情報、依存lock、SDKの著作権文書・各部品のライセンス原文を照合した。ESP-CSIとesp-radarは仕様書に参照されているが、現行ビルドには別ライブラリとして組み込んでいない。CSIの取得にはESP-IDFのAPIを使う。

配布候補 `dashboard-rc-20261208-fa4b941` のダッシュボード、ブートローダー、RAM用の事前確認プログラムについて、リンク結果とSDK・ツールチェーンのライセンスを確認しました。

- FreeRTOSとcJSONはMIT、lwIP・TLSF・wpa_supplicantなどのBSD由来部分は各ライセンスの表示を同梱します。lwIPとwpa_supplicantは、リンクされたソースと参照ヘッダーから個別の著作権表示を抜き出して添付しています。ESP-IDFとmDNSのApache 2.0原文、Mbed TLSとNewlibの表示も同梱しています。[部品と原文の一覧](../THIRD_PARTY_NOTICES)
- 例外は、両機種の `libcore.a`、`libnet80211.a`、`libpp.a`、`libphy.a` と、C3で使う `libmesh.a` に適用します。S3の `libxt_hal.a` は、Espressifのビルド記録にあるアーカイブと配布版で使うアーカイブを照合しました。対応ソースの入手先と、元ソースのMIT原文を添付します。[対象と版](../LICENSE-EXCEPTION)・[Xtensa HALの対応ソース](../dashboard-installer/SOURCE.md#esp32-s3のxtensa-hal)
- ブラウザー側はesptool-js、atob-lite、pakoとそのzlib由来部分、esp-flasher-stub、qrcode-generatorを照合しました。各原文と、バージョンを固定したソースの入手先を添付します。[ブラウザーの同梱部品](../dashboard-installer/BROWSER_NOTICES.md)

SBOMはCycloneDX 1.6形式の手動管理一覧で、SDKの主要な推移依存とPC用ツールを含む。対象はソースとビルド環境の部品。OS、ブラウザ、Python標準ライブラリ、全てのネイティブwheel内部部品、CIの全推移依存までは分解していないため、completenessは`incomplete`とする。配布バイナリ固有の最終部品表は、配布版の確定時にビルドから更新する。

PillowはQR生成環境を再現できるよう版を固定する。qrcodeのWindows用依存coloramaも一覧に含める。QR用環境にはPython 3.11以上を使う。Pillowのライセンス原文には、その配布物に含まれる第三者部品の表示も残す。

## 配布物に入れるもの

公開用リポジトリのソースには、コード用の `LICENSE`、文書・自作画像用の `docs/LICENSE`、`LICENSE-EXCEPTION`、`THIRD_PARTY_NOTICES`、`licenses/`、`SBOM.cdx.json`、`dashboard-installer/SBOM.browser.cdx.json`、ビルド手順を含めます。

ファームウェアのZIPには、上記のライセンス資料に加え、対応基板、ソースのコミット、SDKとツールチェーンの版、ファイルのSHA-256、書き込み・更新・復旧手順を添付する。ライセンス資料はZIPやリリースページに添付し、ファームのフラッシュ領域への追加埋め込みは行わない。

Mozilla由来のCA証明書データはMPL-2.0で提供される。`THIRD_PARTY_NOTICES`に固定版のソース取得先を記載する。変更したデータを含む版を配布する場合は、その変更後のソースもMPLの条件に従って提供する。

GCCのランタイムとPCで起動するesptoolは用途を分けて記録する。ランタイム例外の原文も同梱する。コンパイラーやesptool自体を配布セットへ追加するときは、ソース提供などを含む各ツールの条件を確認する。

Wi-Fi認証情報、Botトークン、秘密QR、現在の基板のNVS、個人の活動ログを含めない。以前に保存したテザリング用ファームはWi-Fi情報を含むため、公開用セットには使用しない。

## ダッシュボード版の書き込みページと利用者ガイド

書き込みページのZIPには、固定版のファームウェア部品表とブラウザー部品表、mamorimiの対応ソースZIP、依存の取得先を載せた `SOURCE.md` が入っています。ネット配布時には、書き込みページから対応ソースと案内を入手できる状態にします。[対応ソースとビルド手順](../dashboard-installer/SOURCE.md)・[公開手順](publication.md)

書き込み用ZIPと対応ソースZIPには、独自コード用のAGPL v3原文を `LICENSE`、文書・自作画像用のMIT原文を `LICENSE-DOCS` として入れます。MIT原文は `docs/LICENSE` と同じ内容の `user-guide/LICENSE` から取得します。[AGPL v3原文](../LICENSE)・[MIT原文](../user-guide/LICENSE)

C3／S3のWi-Fiライブラリに含まれるFreeBSD由来の部分について、Espressifの著作権表示とFreeBSDのBSD 2条項の原文を同梱する。Espressifが取り込んだFreeBSDのリビジョンは公開資料から特定できないため、原文の取得元として照合した公開ソースのコミットを記録する。[ESP-IDFの著作権表示](../licenses/esp-idf-COPYRIGHT.rst)・[BSD 2条項の原文](../licenses/net80211-BSD-2-Clause.txt)・[取得元とSHA-256](../licenses/manifest.json)

利用者ガイドのZIPには、独自の本文・画像に適用するMITの `LICENSE` と、同梱のスタイル・スクリプトに適用するAGPL v3の `LICENSE-CODE` が入っています。FirefoxとTelegramの実機画面は `IMAGE_NOTICES.txt` に出典を記載しています。[掲載画像の出典](../user-guide/IMAGE_NOTICES.txt)

## 依存を更新するとき

1. ESP-IDFのtag／commit、mDNSのlock、`tools/requirements-qr.txt`、ツールチェーンの版を確認する。
2. 更新した部品のライセンス・NOTICE・ソース先を読み、`licenses/`の原文、`THIRD_PARTY_NOTICES`、SBOMとmanifestを同時に更新する。既存の原文は書き換えず、取得した全文を保存する。
3. BSD・MIT等の原著作権表示、ApacheのNOTICE、ランタイム例外、証明書データのソース提供先を維持する。
4. lock／requirementsとSBOMの版、manifestのSHA-256、文書内リンク、ライセンス識別子、JSONスキーマを確認する。
5. 実際の配布版をクリーンな環境でビルドし、その版に対応する資料と一緒に配布する。
