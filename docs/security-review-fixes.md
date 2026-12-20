# セキュリティレビュー指摘の修正と残る提案

更新日 2026-11-24（JST）。対象は `experiments/c3-csi-live/` のC3／S3共通ダッシュボード。レビューはコミット `88fa4e9` の時点を対象にし、指摘ごとに「修正済み」「改善提案」「仕様どおり」「追加検証が必要」へ分ける。

評価の範囲は静的レビュー、ホスト（PC）上の回帰試験、GitHub Actions（run 45391574755、全ジョブ成功）まで。**S3実機での複数端末ログイン・旧通知先への予告・再起動後の監査記録の確認は次の工程で、今回の報告時点では未実施**。物理読出しも未評価。

## 1. 修正済み

### 1.1 ログイン試行制限の巻き添え（レビュー指摘 M-2）

- 変更: `main/login_limits.c` / `main/login_limits.h` を追加し、`main/main.c` の `login_handler` から使う。
- 接続元は `httpd_req_to_sockfd()` と `getpeername()` で得たソケットのアドレスだけを使い、HTTPヘッダーは参照しない。IPv4-mapped IPv6はIPv4と同じ扱い、アドレス不明時は0の1枠を共用する。
- 接続元ごとに失敗回数を数え、待ち時間を1、2、4、8、16、60秒と伸ばす。成功でその接続元の記録と全体の待ちを解除する。
- 全体には短い待ち（2秒）だけを置き、8回の失敗が短時間に続いたときだけ働かせる。PBKDF2の回数（10万回）は下げていない。
- `429 Too Many Requests` に `Retry-After` を付け、画面は秒数を表示する。
- 固定長4枠。表が埋まった場合は待ちが切れている枠、なければ最も古い枠を再利用する。巻き添えを避けるため、他の接続元の待ちは消さない。15分触れていない記録は失効する。

### 1.2 通知先変更の予告・監査（レビュー指摘 M-1）

- 変更: `main/audit_log.c` / `main/audit_log.h` を追加し、`main/telegram_settings.c` の `confirm` を既存のTelegramワーカーで実行する。
- 変更前のチャットへ「通知先がこのチャットから変更されます」を送ってから、新しい通知先をNVSへ保存し、読み戻しで確認する。予告は新チャットのテスト受信確認（`lookup` の `review`）より後に送る。
- 予告が失敗しても変更は止めない。失敗は「旧チャットへの予告失敗」として画面と監査記録に残す。保存に失敗した場合は通知先を変えず、`save_failed` を記録する。物理的な復旧操作（BOOT長押し）は止めない。
- 監査記録はNVSの1レコードに最大6件のリング。旧・新のチャットID、イベント種別（`first`／`completed`／`preview_failed`／`save_failed`）、結果、UTC時刻だけを保存する。Botトークン、Wi-Fiパスワード、Cookieは渡さない。
- `GET /api/telegram` の応答に `changeNotice` と `change` を追加し、ダッシュボードのTelegram欄へ表示する。HTTPハンドラーはワーカー起動だけを行い、Telegramの通信待ちでブロックしない。
- 対象は通知先の変更だけ。しきい値・通知条件・旅行モード・遠隔操作の監査は次の提案に回す。

### 1.3 設定JSONの事前検査（予防的改善）

- 変更: `main/settings_json.c` / `main/settings_json.h` を追加。`notification_handler` と `travel_handler` が cJSON へ渡す前に使う。
- 受け付けるのは平坦なオブジェクト（値はスカラー）だけ。入れ子・配列・末尾データ・未終端・生の制御文字・`\u0000`・640バイト超を、cJSON を呼ぶ前に拒否する。
- 旧設定形式（`notify_cfg1` の16バイト）の移行と、`signals` の有無で新旧を切り替える既存の解析は変更していない。
- Telegramの応答解析は対象外。Bot APIは正規に入れ子構造を返すため、cJSON全体の `CJSON_NESTING_LIMIT` は変えていない。
- HTTPタスクのスタックは `HTTPD_SSL_CONFIG_DEFAULT()` の10 KiB（`esp_https_server.h`）で、レビュー時の「4 KiB」という記述は誤りだった。この変更で、入力由来の入れ子をcJSONへ渡さないようにしたが、実際のスタックオーバーフローは未検証として残す。

### 1.4 秘密ファイルの誤コミット防止

- `.gitignore`: `sdkconfig*`（`!sdkconfig.defaults`、`!sdkconfig.defaults.*`、`!sdkconfig.local.example` を除く）、`secrets*`、`.env*`、`*~`、`*.bak`、`*.orig`、`*.swp`、`*.swo`、`card.html`、`setup-wifi.png/svg`、`setup-page.png/svg` を追加。
- 追跡済みの管理ファイル（`sdkconfig.defaults*`、`sdkconfig.local.example`、`partitions.csv`）は引き続き管理対象。`git ls-files -ci --exclude-standard` が空であることを確認した。
- `tools/qr-label.py`: 既定の `secrets/qr/<機器ID>/` は維持。`--out` がGitリポジトリ内の `secrets/` 以外を指す場合は、書き込む前に拒否する。どうしても必要な場合だけ `--allow-public-output` を明示し、警告を標準エラーへ出す。`--setup` の生成物はHTMLだけでなくPNG／SVGも秘密として扱う。
- 権限（フォルダ0700・ファイル0600、シンボリックリンク拒否）は維持。

### 1.5 CI

- `.github/workflows/build.yml`: `espressif/idf:v5.4.1` をマニフェストdigest（`sha256:6b4adab7…`、Docker Hubで確認）で固定。`actions/checkout` と `actions/upload-artifact` はタグが指すcommit SHAで固定。`permissions: contents: read` を明示。
- ジョブ: 静的チェック、ホスト試験（セキュリティ補助・Telegram・通知・復旧・検知、初期設定、機器情報）、G0ビルド、ダッシュボードのC3／S3ビルドとサイズ表示。
- ローカルでは同じコマンドが通ることを確認した。GitHub Actions上の実行は未確認（この作業時点でプッシュ後に確認する）。

### 1.6 小さな修正

- `docs/g0-procedure.md`: 「TLS検証を有効にしていない」と「有効にしている」の矛盾を削除し、実装（`firmware/main/g0_tls.c` のCAバンドル・ホスト名・日付、SNTP前提）に合わせた1項目にした。
- `experiments/c3-csi-live/tests/browser-check.mjs`: 実機と同じ `Content-Security-Policy` と `Cache-Control: no-store` を配信するようにした。既存のブラウザ試験はCSP付きで通る。
- `tools/g0-capture.py`: 出力CSVをumaskによらず0600で作る。取得データに家庭のSSID／BSSIDが含まれ得ることをdocstringへ明記。

## 2. 改善提案（今回は未実施）

1. NVS／Flash暗号化、Secure Boot v2、鍵管理、既存データの移行と復旧。eFuseは不可逆なので別設計。物理読出しへの保護は試作の制約のまま。
2. 通常画面でのパスワード変更時に、現在のパスワードによる再認証を求めるか。AP復旧の手順とは切り離して検討する（下記の方針を参照）。セッションのアイドル失効（現在は8時間固定）も同じ検討に含める。
3. CSPのハッシュ化（`'unsafe-inline'` を外す）、HSTS・`X-Content-Type-Options`・`Referrer-Policy` の追加。
4. しきい値・通知条件・旅行モード・遠隔操作の監査記録への拡張（今回は通知先変更だけ）。
5. CIのコンテナーとActionsの更新を自動化する（Dependabot等）。固定SHAの更新漏れを防ぐ。
6. **保留**: ログイン試行制限の記録をNVSへ残すか。次を先に評価する。
   - 必要性: RAMのみでよいかの判断材料（再起動をまたぐ攻撃が現実的か）。
   - Flashへの書き込み頻度: 失敗のたびにcommitするとNVSの消耗と遅延が増えるため、書き込み間隔の上限設計。
   - 再起動後の解除方法: 正規利用者が再起動で解除できることを、攻撃者にも同じ手段を与えない形でどう扱うか。
   評価が終わるまで実装しない。現在はRAMのみで、再起動すると解除される。

## 3. 仕様どおり（変更しない）

- 閲覧と設定は利用者が決める1つのパスワードを使う。
- 初回と紛失時は、機器固有AP秘密＋現地BOOT操作から復旧する。APでのパスワード再設定に旧パスワードを必須にしない。
- AP内の設定セッションへ保存済みSSIDを表示する動作（復旧時の案内のため）。
- 横切り・動き・呼吸候補、グラフ、調整音、QR初期設定、Telegram遠隔操作、旅行モード、電源復旧の各機能。
- **設定用APでのパスワード再設定に旧パスワードを要求しない**。要求すると、パスワードを忘れた利用者が現地復旧できなくなるため、方針として採用しない。復旧の権限は機器固有AP秘密と現地BOOT操作に置く。

## 4. 追加検証が必要

- **次の工程（S3実機）**: 複数端末からのログイン試行と `Retry-After` 表示、Telegramの旧通知先への予告、再起動後の監査記録の読戻しを実機で確認する。作業時点では未実施。
- 実機C3での同等確認。S3の結果をC3の動作・RAM・検知精度の確認として扱わない。
- 実機での `/api/notification/rules`・`/api/notification/travel` の正常系（画面からの保存）と、入れ子入力の拒否。
- ~~GitHub Actions上でのワークフロー実行とC3／S3ビルドの成功~~ → 2026-11-24に実行し、静的チェック・ホスト試験・C3／S3ビルドの成功を確認済み（run 45391574755）。CIのサイズ表示はローカルと同じ値だった。
- 物理読出し対策は未実装のまま。SEC-18〜20を含むMVP仕様の全要件を達成したとは扱わない。
- QRカード生成の実地確認（`--out` 拒否、`--allow-public-output`、`secrets/` への生成）。

## 5. 秘密情報の検査範囲

- 検査した範囲: 追跡ファイル（`git ls-files`）、全コミット・全ブランチの内容、退避・エディタ複製の命名（ダミーで確認）、ビルド生成物とローカル設定の一部（パターン一致のみ）。
- 未検出だった内容: 実SSID／PSKの完全一致、Telegramトークン形式（`数字:英数字`）、秘密鍵PEM、`WIFI:` の実値、実BSSID。
- 「秘密は皆無」とは扱わない。ローカルの `sdkconfig`・`build/`・`secrets/` には実際の接続情報が入り得るため、別PCへ渡すときは `.gitignore` と権限に加えて、パッケージへ含めない確認が必要。
