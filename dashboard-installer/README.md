# ダッシュボード版のUSB書き込みページ

PCのChrome／EdgeからC3／S3にUSBで書き込み、更新もできる静的サイトです。新規導入では本体専用のQRを表示し、設定を引き継いだ更新ではダッシュボードを開き直すよう案内します。ページとファームウェアは同じサイトから配信します。

- Cloudflare Pages用の一括ZIPには、[日本語トップ](pages/index.html)と[英語トップ](pages/en/index.html)が入ります。共有のCSS、JavaScript、イラストは `pages/` にあり、ロゴと設置図は `guide/` のものを使います。配布対象のファイルを追加するときは[作成ツール](../tools/build-public-release.py)の `PAGES_SOURCE` も更新します。
- `site/index.html` と `site/assets/site.css` はページと表示スタイルです。
- `site/licenses.html` は配布版のライセンス一覧のひな形です。配布物の組み立て時に、第三者の表示から部品の版と原文へのリンクを入れます。
- `site/assets/ui.js` は表示、言語切り替え、USB操作の進行、QRの描画を担当します。
- `site/check.html` と `site/assets/phone.js` は手順4のスマホ用照合画面です。`site/assets/certificate.js` でパソコンと同じ形式のSHA-256を確認します。HTTPSで公開した書き込みページで、USBから読んだ証明書の指紋に毎回異なる乱数を加えたハッシュをQRのURLフラグメントに入れます。読み込み時にフラグメントを消し、スマホ内で照合します。QRの発行元の認証は行えないため、自分のパソコンで生成したQRを直接読んだことを使用者に確認します。
- `site/assets/device.js` はマニフェスト、USB書き込み、読み戻し、起動後の機器情報を扱います。`storage-check.js` はRAM専用の互換性確認とやり取りします。
- [release.json](release.json) にUSB配布版の `usbVersion` と、参照用ZIPの版、コミット、SHA-256を記録します。ブラウザー用ライブラリは参照用ZIPから取得し、部品表とライセンスはリポジトリのファイルを使います。ファームとRAM用プログラムは作業ツリーからビルドします。

配布物の作成とローカルプレビューは[公開手順](../docs/publication.md)を参照してください。G0/G2の計測用ファームとその書き込みページは[計測用インストーラー](../installer/README.md)から使えます。

書き込みページに同梱する部品の版とライセンスは[第三者の表示](BROWSER_NOTICES.md)と[部品表](SBOM.browser.cdx.json)に記録しています。ブラウザー用の原文7件は [licenses/](licenses/) にも収録しているので、参照用ZIPがなくても[原文の一覧](browser-licenses.json)のSHA-256で照合できます。

配布ZIPには、mamorimiの対応ソースと固定版の依存の入手手順が入ります。[ビルド手順のひな形](SOURCE.md)と[書き込みページのREADME](site/README.md)のリンクは、配布時に各ZIPの収録場所に合わせて変換されます。配布版のビルドには、版番号と照合値の入った対応ソースZIP内の `SOURCE.md` を使ってください。

## 実機を使わない確認

Node.js 22以上を使います。公開前のUSB模擬試験はサイトZIPを展開したフォルダを渡して実行します。

```sh
MAMORIMI_INSTALLER_DIR=build/public-preview/writer node --test dashboard-installer/tests/*.test.mjs
```

試験では、未知の基板構成での停止、対象領域の書き込みと読み戻し、基板と証明書に対応したQR表示、手順4の照合と中断時の表示をダミー値で確認します。
