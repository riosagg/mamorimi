# mamorimi 利用者ガイドの掲載手順

[日本語版](index.html)と[英語版](en.html)は、本体への書き込み、Wi-Fiの設定、設置場所での確認、Telegram登録と自動通知の設定を案内します。日英の同じ箇所を開けるように、[ダッシュボードの設定](index.html#dashboard-settings)、[設置チェック](index.html#placement-check)、[デバッグログ](index.html#debug-log)、[自動通知と再通知](index.html#notification-rules)などの見出しのIDをそろえています。

試験公開前に、[日本語の無反応通知](index.html#inactivity-alert)と[英語の同じ手順](en.html#inactivity-alert)から中断通知の説明を開き、言語を切り替えても同じ項目が開くことを確認します。確認する内容は、復帰確認を含めた5分の境界、除外中の扱い、旧設定からの切り替え、再起動後の計時とログの再開です。試験環境のWi-Fi名や通知先は掲載しません。

実機画像は2026年12月6〜7日のESP32-C3、PCのChrome、Androidの記録から選びました。英語版では、PCの書き込み画面と本体のスマホ向け画面を英語で載せています。Telegramの受信と登録を実機で記録したのは個人チャットです。家族の非公開グループはダッシュボードの手順に沿って補足しました。

## 設置例と検証データ

[日本語](data.html)と[英語](data-en.html)で[同じ設置図](images/placement.svg)と[1分ごとの集計値](day.js)と[グラフ用のスクリプト](data.js)を使います。Cloudflare Pagesの短い入口は `/data/` と `/data/en/` です。ガイドと書き込みページからはガイドZIP内のHTMLを直接開きます。

- 2026年12月15日8時51分から翌16日8時57分までのC3開発版の記録です。昼と夜のCSVを使用し、別の時刻に保存した重複分を除きました。保存した区間は計22時間39分34秒。15日19時32分から20時58分ごろまでの空白はグラフで斜線にして、無反応として扱いません。
- `day.js` の `start` は15日午前0時からの秒数、`last` は各CSVの最終区間の長さ（秒）です。それ以外は1分ごとです。各行は `walk_max`、`walk_events`、`walk_valid_s`、`motion_max`、`motion_events`、`motion_valid_s` の順です。1時間の表では区間の開始時刻でまとめます。
- 日中、帰宅、夜間、翌朝のそれぞれで、選択した区間の5分前から9分後までの15区間を拡大します。帰宅の19時11分に「横切り」から「動き」に切り替えると、最大値は197から176、基準は110から120に変わります。日英で表とグラフの値を照合します。
- [一晩の動作安定性](data.html#overnight)は上のグラフとは別の試験です。C3のUSB版 `usb-20261219-01` で2026年12月19日18:37:13〜20日06:36:29に記録した720区間を使いました。判定可能率と平均受信数は20日00:00:13〜06:17:13の377区間に限定し、`walk_valid_s`、`motion_valid_s`、`frames` それぞれの合計を `span_s` の合計（22,620秒）で割ります。04:01の通知は受信端末で確認した時刻です。
- [Wi-Fiの中断試験](data.html#wifi-recovery)は12月20日のC3配布版 `usb-20261220-01` で実施しました。各切断の秒数は `wifi_disconnected_s` の合計です。長い中断での保留値は301秒までなので、計時が再開するまでの約475秒は行末の `idle_streak_s` から推定しました。
- 更新時は、[デバッグログの読み方](../docs/detection-improvements.md#デバッグログの読み方)に沿って基準と判定可能な秒数を照合します。時刻は日本時間で表示し、CSV原本や端末の識別情報は配布しません。開発版で受信した通知と、配布版の動作確認は分けて記載します。

## ホームページに載せる

Cloudflare Pagesでは、[一括ZIP](../docs/publication.md#usb専用の初回配布版を作る)の中身をサイトのルートに置きます。日本語トップ `/` からは `/guide/`、英語トップ `/en/` からは `/guide/en` に進めます。各機能の「＋」を開くと、同じ言語の設定手順に直接移動できます。トップ、`/writer/`、`/guide/` を同時に更新します。別サイトに分ける場合だけ、[公開URLを指定](../docs/publication.md#公開urlを指定する)して個別ZIPを作ります。

書き込みページからWi-Fi設定とTelegramの章を開けることを確認します。日英の目次から[本体のUSB更新](index.html#firmware-update)に進み、更新のリンクが書き込みページの `#usb-update` を開くこと、ページ下部から同じ配布版のライセンス一覧を開けることも確認します。

手元で確認するときは、公開URLを指定せずに作った2つのZIPを、隣り合う `writer/` と `guide/` にそれぞれ展開してください。日英ともに、書き込みページの手順2からガイドのWi-Fi設定へ、ガイドからは同じ言語の書き込みページへ戻れます。

ガイドには入力欄がありません。画像・スクリプト・スタイルを同梱し、外部ページへの移動は利用者が公式リンクを選んだときに行います。

## ダッシュボードの設定画面（2026年12月19日）

[日本語](index.html#dashboard-settings)と[英語](en.html#dashboard-settings)に各14枚を掲載しています。12月19日に、計測中断時の5分の上限を示す無反応の設定画面を日英ともに更新しました。本体の画面と翻訳を使い、外部通信を止めたローカルの見本で撮影しました。接続状態、グラフ、チェック結果、通知条件、ログ件数には説明用のデータを使っています。

| 画面 | 日本語版の掲載画像 |
| --- | --- |
| 設定を開く | [開く前](images/settings-entry.png)・[開いた後](images/settings-open.png) |
| 設置と感度 | [空室測定](images/placement-start.png)・[動きの確認](images/placement-return.png)・[選択保存](images/placement-result.png)・[手動調整](images/sensitivity.png) |
| デバッグログ | [開始前](images/debug-start.png)・[記録中と送信許可](images/debug-active.png) |
| 自動通知 | [全体と保存](images/notice-rules.png)・[朝の横切り](images/notice-activity.png)・[再通知](images/notice-repeat.png)・[無反応](images/notice-inactive.png)・[除外時間](images/notice-pause.png) |
| Telegramから操作 | [返信の表示と設定変更の許可](images/telegram-controls.png) |

英語版は `images/en/` に同名で収録します。個人のダッシュボードや実測ログは使わず、実際のWi-Fi名、アドレス、本体識別子、認証情報、Bot名や利用者一覧を写さない範囲で撮影します。差し替え時は日英両方の表示、PNGのメタデータ、QRの有無、配布ZIPの収録内容を確認してください。

## 初期設定などの掲載画像の出典

実機画像の元データは開発用リポジトリのC3導入記録に保管しています。下表のパスはその記録ディレクトリを基準にしています。

| ガイドで確認できる操作 | 掲載画像 | 元の記録 |
| --- | --- | --- |
| 基板の選択 | [画面](images/board-select.png) | USB配布版の書き込みページでC3を選んで撮影 |
| 出荷時ソフトの入れ替え確認 | [画面](images/replace-confirmation.png) | 実機記録 `05-factory-choice.png` の消去量（8 KB）をダミーデータで再現し、配布版の確認画面を撮影 |
| PCでQR①と折りたたんだ予備QR②を確認 | [画面](images/setup-qr.png) | 書き込みページのQR①と予備のQR②を模擬画面で撮影。コードとWi-Fi名はマスク |
| 家庭Wi-Fiと直結の選択 | [画面](images/connection-mode.png) | 現行の初期設定画面を模擬データでスマホ幅に表示し、接続方法を選ぶ前に日英両方で撮影 |
| ダッシュボード用パスワードの設定 | [画面](images/dashboard-password.png) | 模擬画面で「家庭のWi-Fi（通常）」を選び、最初のパスワードを入力する前に撮影 |
| 家庭Wi-Fiの入力欄 | [画面](images/wifi-settings.png) | 見本の閲覧用パスワードを設定した後、ゲストWi-Fiの案内と空の入力欄を撮影 |
| アドレスのコピー | [画面](images/copy-address.png) | 接続確認後、③を押す前の状態を模擬画面で撮影。アドレスは自動コピーに失敗したときに表示 |
| Wi-Fi設定の保存 | [画面](images/save-and-start.png) | コピー済みの③にチェックが付き、④とPCの手順4への案内が現れた状態を日英の模擬画面で撮影 |
| ダッシュボード初回の証明書警告 | [画面](images/certificate-warning.png) | `android/20-browser-certificate.png` |
| 計測と受信の開始 | [画面](images/device-status.png) | Wi-Fi保存後のダッシュボードをダミーデータで表示。Telegramは未登録、受信は毎秒10件の表示例 |
| 保存済みの家庭Wi-Fiに戻る | [画面](images/saved-wifi.png) | 模擬画面に見本のゲストWi-Fi名を表示して撮影 |
| Botの登録欄 | [画面](images/register-bot.png) | 現行のダッシュボードをダミーの未登録状態で撮影 |
| 初回の個人チャットへの案内 | [画面](images/choose-recipient.png) | ダミーのBot名を確認し、個人チャットのリンク、テスト送信、「取り消す」が出た状態を撮影 |
| TelegramでBotを開く | [画面](images/start-bot.png) | `android-telegram/05a-telegram-start.png` |
| 届いたテスト通知の本文 | [画面](images/test-message.png) | `android-telegram/07-received-in-telegram.png` |
| 受信の確認・登録 | [画面](images/confirm-receipt.png) | ダミーのテスト通知を確認する画面 |
| 登録完了 | [画面](images/registered.png) | ダミーの個人チャットで「受信を確認して登録」を押し、登録先と変更ボタンが表示された直後を撮影 |

採用画像を目視で確認し、公開用に切り出した画素だけをPNGに保存しました。設定用QRと本体の識別情報は伏せています。Wi-Fiの入力欄は空欄です。保存済みのWi-Fi名が必要な画面には架空の名前を使っています。Telegramの受信画面には定型のテスト通知、計測画面には本体の受信状態を載せています。配布用ZIPにはこの表や元の記録を含めません。

追加の1枚は、Telegram公式アプリ一覧への配布用QRです。実機のWi-FiやBotに結び付く情報は含みません。[QRの接続先](https://telegram.org/apps)

2026年12月12日に、USB配布候補 `usb-20261212-01` と日本語版18点・英語版19点の掲載画像を照合しました。書き込みページと本体画面にはダミーの基板情報・通信結果を使い、アドレスを手で控える場合と、個人登録の後に家族グループへ切り替える場合も確認しました。証明書警告は、日本語版ではAndroidの実機記録をMozillaのボタン表記と照合し、英語版ではPCのFirefoxで検証用の証明書を開いて確認しました。テスト通知の本文は同梱ソースの `telegram_messages.inc` と一致します。[Firefox Androidの日本語表記](https://github.com/mozilla-l10n/android-l10n/blob/main/mozilla-mobile/android-components/components/browser/errorpages/src/main/res/values-ja/strings.xml) · [TelegramのBot起動画面](https://t.me/BotFather)

## 英語版の書き込みページ画像

書き込みページを英語で表示して撮影しました。入れ替え確認はダミーデータで再現した8 KBの例です。QR画面ではコードとWi-Fi名を伏せています。[基板の選択](images/en/board-select.png) · [入れ替えの確認](images/en/replace-confirmation.png) · [設定用QRの位置](images/en/setup-qr.png)

## 英語版のスマホ画面画像

Wi-Fi初期設定、計測、Telegram登録の画面は、スマホ幅で開き、ダミーデータで撮影しました。パスワードとBotトークンの入力欄は空欄です。[Wi-Fi初期設定](en.html#wifi) · [本体の状態](images/en/device-status.png) · [Telegramの登録](en.html#telegram)

英語版の証明書警告は、検証用のアドレスと自己署名証明書を使ってPC版Firefoxで撮影しました。詳細画面は日時を伏せて撮影しました。テスト通知の受信例は、配布版の英語の通知文を使って作成しました。[Firefoxの警告と詳細](en.html#certificate-warning) · [テスト通知の受信例](images/en/test-message.png)

ガイド本文とmamorimi独自の画像にはMIT、スタイルとスクリプトにはAGPL v3を適用します。両方の原文と、掲載画像の出典を公開用ZIPに同梱します。[MIT](LICENSE) · [AGPL v3](../LICENSE) · [掲載画像の出典](IMAGE_NOTICES.txt)
