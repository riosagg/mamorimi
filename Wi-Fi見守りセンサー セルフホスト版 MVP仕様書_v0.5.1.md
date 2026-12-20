# Wi-Fi見守りセンサー MVP仕様書 v0.5.1

**XIAO ESP32C3 1台／Wi-Fi CSIのみ／QR初期設定／Telegram直接通知／独自コードMIT**

| 文書属性 | 内容 |
|---|---|
| バージョン | **0.5.1**（v0.5レビューのA〜Jを反映。v0.4を全面的に置き換える独立した全体仕様） |
| 改訂日 | 2026-11-21 JST |
| 状態 | **基本MVPの実装基準＋付録Dの試作拡張**。S3の短時間試験済み、C3はビルド確認まで。MVPの全件実装・実機評価は未完了 |
| 試作の更新日 | 2026-11-23 JST。現在の機能・検証範囲と残作業は [開発状況](docs/development-status.md) |
| 対象基板 | Seeed Studio XIAO ESP32C3 **1台**。家庭用2.4GHz Wi-Fiルーターを利用 |
| 機能 | 電波のCSIから動作を推定し、指定時間の「有効観測下で動作未検知」を家族のTelegramへ通知 |
| オンボーディング | USB-C給電 → QRで設定AP接続 → スマートフォンのブラウザー → Wi-Fi／Telegram／監視条件 → 校正＋歩行確認 |
| 配置 | 家庭内にPC・Raspberry Pi・Pico・自社中継サーバーは**置かない**。Telegramという外部サービスは使用する |
| OSS | 独自実装はMIT、第三者依存はそれぞれの原ライセンスを保持 |
| 判定 | **自宅で成立性を検証する試作品**。高齢者の安否・転倒・本人の在室を保証しない |

> **重要な安全上の限界**：CSIは人体を個人識別せず、隣室・上下階の動作による偽活動が警告を抑制し得る。また停電、端末故障、家庭回線断時には端末自身から遠隔家族へ警告できない。MVPを唯一の安否確認手段にしない。システムの「稼働」と「通知可能」は常に別表示する。

**規範**：本文中の「必須」は実装上の約束、「暫定」は仮の検証パラメータ、「未検証」はG0以降に実測が必要な項目。**本文と矛盾する古いv0.1～v0.4の記述は適用しない**。この文書内のenum・状態遷移・計算式を正とし、例やUI文言はそこから導出する。

**試作拡張の適用範囲**：2026-11-23時点の利用者合意に基づく認証・LAN設定変更・Telegram遠隔操作は、末尾の付録Dを優先する。本文の管理コードと閲覧専用LAN、通常運転中のTelegram受信停止は、試作では付録Dの方式に置き換える。本文の品質・校正・ジョブ・復旧の契約は、今後の統合に必要な基準として残す。

---

## 0. 決定事項と改訂管理

### 0.1 利用者が確定した選択

| ID | 決定 | v0.5で固定する動作 |
|---|---|---|
| D-01 | 歩行試験はTelegramから開始（A） | 校正後、登録管理者のボタンACKで120秒計測を開始 |
| D-02 | 家庭LANで画面を閲覧（B） | **STA-LANは閲覧専用**。状態・設定の表示は可能。設定変更・ジョブ開始は不可 |
| D-03 | 初回失敗時は設定APを自動再開（A） | `setup_complete=false`のジョブ終端後に限り10分。導入済みでは自動公開しない |
| D-04 | 校正品質確認は独立（A） | 退室30秒 → 準備30秒 → 静穏60秒 → VALID連続30秒 → ACK → 安定5秒 → 歩行120秒 |
| D-05 | 監視時間帯を設定可能（B） | `ALL_DAY`または同日内`DAILY_WINDOW`。2分テストは時間帯に左右されない |
| D-06 | Wi-Fi環境変化では再校正（A） | BSSID／チャンネル等の必須指紋変更を検出したら直ちに監視停止、元に戻っても自動復帰しない |
| D-07 | 16文字管理コード（A） | Crockford Base32相当のランダム16文字＝80bit。QR・URLへ埋めない |
| D-08 | 通信復帰後に過去の警告を報告（A） | 発生時点と現在を区別し、古い警告を新規発生のように表示しない |
| D-09 | 追加センサーなし | XIAO ESP32C3×1、**Wi-Fi CSIだけ**。PIR・ミリ波・複数ESP32は禁止 |

### 0.2 v0.4レビュー10件への修正と回帰試験

| # | 原因 | v0.5での一元化 | 回帰試験 |
|---|---|---|---|
| 1 | 2種類の120秒試験で品質基準が違う | 共通`QUALITY_120`（有効114秒以上、連続UNKNOWN5秒未満、UNKNOWN累計6秒以下） | JOB-07, JOB-10, QLT-04 |
| 2 | ジョブ合否とTelegram配送が混ざる | **ジョブは評価後に終端**。`evaluation_result`と`delivery_result`を独立、再送はジョブ期限外 | JOB-12, NOT-06 |
| 3 | 1秒UNKNOWNで`monitor_state`が点滅 | 1～4秒のUNKNOWNは`ACTIVE`を維持、`coverage_status=TRANSIENT_GAP`のみ | QLT-01 |
| 4 | 「再計時」が累積破棄と誤読可能 | **「累積を保持して計時再開」**に統一。新規エピソードと明確に区別 | QLT-02, MON-04 |
| 5 | BOOT中断・AP・初期化が競合 | **押下開始時の状態で用途を固定**。ジョブ中は中断のみ（回復APは別ルール） | PHY-01～04 |
| 6 | 時刻未確定と通知状態が不整合 | `clock_state`、`notification_state=TIME_UNTRUSTED`を追加。TLS証明書の日付検証を有効化 | CLK-01～05 |
| 7 | 1回通知後は無期限に黙る | エピソードが未解消なら初回警告後**24時間ごと**に継続確認依頼（MVP暫定） | MON-09, NOT-08 |
| 8 | 時計異常で校正まで無効 | 時計の問題は校正を変更しない。日中窓は`WAITING_TIME`、全日はローカル計時を継続 | CAL-09, CLK-04 |
| 9 | UI-04の設定値取得APIがない | **`GET /api/config`**を追加（秘匿値なし、LAN閲覧可） | API-03 |
| 10 | 閲覧資格の90日が長い | **絶対30日／最終利用7日**、個別失効、期限検証には信頼できる時刻が必要 | AUTH-05～07 |

> **相互整合規則**：同じ事柄は①§4の状態定義、②§5の時刻・品質・計時規則、③§8のジョブ、④§11のAPI契約、⑤§14の試験の順で参照する。状態値・イベント名・エラーコードの**未登録の新設は禁止**。変更時はこの表と試験を同時修正する。

### 0.3 v0.5レビュー指摘の修正（v0.5.1）

| # | 指摘 | v0.5.1での処置 | 参照 |
|---|---|---|---|
| A | 1秒UNKNOWNで`service_health`が点滅 | `service_health=READY`の品質条件を`GOOD`または`TRANSIENT_GAP`へ変更。`LIMITED`は`DEGRADED`以上、加えて5秒のヒステリシス。あわせて計画待機（窓外・時刻待ち）を`STOPPED`から`LIMITED`へ訂正 | §4.2、INV-19、MON-11、MON-14 |
| B | `MAINTENANCE`のAP寿命・監視復帰が未定義 | MAINTENANCEにも無操作10分／最大30分を適用。APを閉じた時点でウォームアップ→品質ゲート→新規エピソード。残り時間をUIに表示 | §3、§6.3、UI-00、MON-12 |
| C | 校正ジョブの品質工程の合格条件が未定義 | `QUIET_CAPTURE`60秒の有効秒下限と`QUALITY_CONFIRM`（30秒連続・上限45秒）を数値化。**`PAUSED_JOB`中は本番品質ラッチと`SENSOR_UNAVAILABLE`を生成しない**（評価はジョブ専用規準のみ） | §5.3、§8.5.1、§8.5.2、QLT-05、JOB-16 |
| D | `OBSERVATION_INCOMPLETE`が直後に`INACTIVITY`と矛盾 | 発火に`incomplete_grace`（暫定15分）を設定。猶予中に`INACTIVITY`が成立した場合は不完全警告を生成しない | §5.4、MON-13 |
| E | SEC-04からTelegram deep-link例外が消失 | 10分・一回限りの登録nonceをSEC-04の例外へ復帰（管理コード等は引き続き禁止） | §13.1、SEC-T04 |
| F | 時計24時間失効で事前通告なく通知停止 | `TRUSTED`残り20時間で`CLOCK_EXPIRING`を1回通知。送れない場合はAP画面と未配送マーカーに残す | §5.1、§9.2、CLK-06 |
| G | 時計未確定時の閲覧Cookie拒否にエラーコードなし | `403 CLOCK_UNTRUSTED`を追加 | §11.5、AUTH-06 |
| H | `WALK_RUNNING`がactive校正で評価される曖昧さ | 歩行評価は**candidate校正を適用した検出器**で行い、PASS時のみatomic commitすることを明記 | §8.3、JOB-17 |
| I | 隣室偽検知の「警告遅延時間」の定量記録が消失 | DET-06に偽動作1件ごとの**警告遅延分数**の記録を復活 | §14.1、DET-06 |
| J | 時刻不調時に2分試験が実行できない | `INACTIVITY_TEST`は`clock_state`を前提にしない。測定は実行し、配送のみ`QUEUED`で保留する | §8.2、§8.4、CLK-07 |

**v0.1〜v0.4からの継続的な方針**：誤警報の抑制と「黙って止まらない」ことを、検知率の見かけの向上より優先する。v0.5.1の追加修正（A〜J）はすべてこの方針に基づく。

---

## 1. 目的・非目標・判定レベル

### 1.1 MVPで検証すること

1. 既存家庭用ルーターとXIAO ESP32C3 1台で、十分な頻度の**品質評価可能なCSI**を取得できるか。
2. CSIだけで室内歩行と無人を区別できるか。隣室・玄関外・上下階に由来する偽活動で無活動警告が抑制されないか。
3. 利用者がPCでファームを書き込んだあと、スマートフォンでQRからWi-Fi・専用Telegram Bot・時間帯・警告時間を設定できるか。
4. 欠測が一瞬生じても累積計時を失わず、長い欠測を「動きなし」と偽らずに別途確認を依頼できるか。
5. Telegramへの直接通知と、通信断・時計異常・再起動・候補校正失敗・物理ボタン操作を決定的に処理できるか。
6. 家庭LANから閲覧してもCSIが実用上の品質を維持し、LANから安全に関わる操作をできないか。

### 1.2 非目標

- 人体の本人識別、静止した人の存在判定、転倒・疾病検出、医療・介護向け安全認定。
- 居室の境界や隣家の人物を電波から確実に識別する機能。
- 追加PIR・ミリ波、2台目ESP32、ローカル常時PC、中央サービスの設置。
- LINE、専用スマホアプリ、OTA配信、遠隔操作、クラウド死活監視、複数世帯管理（将来検討）。
- Telegramの配達・既読・家族の対応完了保証。

### 1.3 合格の意味

| レベル | 判定 |
|---|---|
| 技術的動作 | G0～G3のAPI、UI、通知、復旧が試験どおり動いた |
| 自宅での暫定成立 | G4で検知率・無人時の偽活動・隣接空間外乱・耐久性を評価し、許容可能な結果が出た |
| 実用見守りとして認証済み | **本MVPでは到達しない**。別途安全・脅威・運用・長期試験が必要 |

---

## 2. ハードウェア／ソフトウェア／ライセンス

### 2.1 ハードウェア

| 項目 | 仕様・確認内容 |
|---|---|
| 機器 | **Seeed Studio XIAO ESP32C3 1台**、4MB Flash・400KB SRAMを前提とする |
| 電源 | USB-Cケーブル＋適切な5V USB電源アダプター。ACコンセントへ基板を直接差さない |
| アンテナ | **付属アンテナをIPEX端子へ無通電で接続**。基板版数と公式手順をG0で確認。抵抗移設を一律要求しない |
| Wi-Fi | 既存の2.4GHz WPA2-Personalを基準。5GHz専用・企業認証・キャプティブポータルは対象外 |
| スマートフォン | カメラ・通常ブラウザー・Telegramが使える。常時稼働は不要 |
| PC | 初期ファーム書込と開発・USB診断のみ。家庭での通常運転には不要 |
| 設置 | USB給電、露出端子の保護・発熱・アンテナ断線・水濡れのリスクを確認 |

### 2.2 採用候補（版固定前）

| 用途 | ベース | ライセンス方針 |
|---|---|---|
| SDK | ESP-IDF `esp32c3` | 主要部分Apache-2.0、依存の最終監査 |
| CSI | ESP-IDF CSI API＋ESP-CSIのルーター受信例 | 公式参照、ESP-CSIリポジトリApache-2.0 |
| 動作特徴量 | `espressif/esp-radar` **v0.3.4を仮候補** | コンポーネントおよび依存の個別監査。C3の実機適合は未確認 |
| Wi-Fi設定・Web | `esp_wifi`／`esp_http_server`＋自作静的UI | 独自部分MIT |
| 設定保存 | ESP-IDF NVS＋自作バージョン管理 | 独自部分MIT。秒ごとのNVS書込禁止 |
| 通知 | `esp_http_client`＋mbedTLS＋Telegram Bot API | 独自部分MIT。Bot APIはOSSライセンスではなくサービス利用条件 |
| LAN名前解決 | `espressif/mdns` **任意**。不成立ならIP直指定 | ESP-IDF v5.0以降別管理のcomponent。Flash/RAM使用量をG0/G2で計測 |
| QR生成 | 配布時は書き込みサイトを開いたPCに端末別のQRと管理コードを表示。開発時はローカル生成ツールを使用 | 独自部分MIT。使用ライブラリの原ライセンスを保存 |

SDK版・依存commit・`sdkconfig`・`dependencies.lock`・パーティション構成・ビルドハッシュを実装時に固定し、`THIRD_PARTY_NOTICES`／SBOMに記録する。**自作ソースがMITであることは、組み込みバイナリ全体がMITであることを意味しない。**

**G0停止条件**：STA＋CSI取得・Web HTTP・Telegram TLS・ジョブ・診断が同一4MB/400KB内で成立しない場合、メモリを計測して機能を縮退し、満たせない要件を明示する。勝手にPIRや2台目へ変更しない。

---

## 3. 通信境界と動作モード

```mermaid
flowchart LR
  R["家庭用2.4GHzルーター"] -->|"既知BSSIDのパケット→CSI"| E["XIAO ESP32C3\n検知・計時・設定保存"]
  P["スマートフォン"] -->|"初期設定・再設定: 設定AP/現地"| E
  P -->|"通常: 家庭LANで閲覧のみ"| E
  E -->|"HTTPS: 警告・試験通知"| T["Telegram Bot API"]
  T --> F["家族のTelegram"]
  E -.-> X["自社中央サーバーなし\n生CSIのクラウド送信なし"]
```

| モード | AP | STA | ローカルHTTP | CSI本番 | 設定変更 |
|---|---|---|---|---|---|
| `UNPROVISIONED` | ON（**無操作15分／最大30分**） | Wi-Fi接続試験時のみ | AP側管理 | OFF | APのみ |
| `MAINTENANCE` | ON（物理操作で期限付き。**無操作10分／最大30分**） | 必要なら同時使用 | AP側管理。STA側は閲覧可でも本番停止を明示 | **OFF** | APのみ |
| `MONITORING` | OFF | 家庭Wi-Fi接続 | **STA側の閲覧のみ** | ON | **すべて禁止** |
| `OPERATION` | 退室猶予後OFF | 維持 | 退室猶予後は**両側停止** | ジョブ専用・本番OFF | ジョブ中禁止 |
| `RECOVERY_AP` | 初回ジョブ失敗後のみ10分ON | 必要なら接続 | AP側管理 | OFF | APのみ |

- 家庭LANの管理系POSTは管理コードを知っていても**403 `AP_REQUIRED`**。ポート開放・UPnP・遠隔管理APIなし。
- **`MAINTENANCE`と`UNPROVISIONED`のAPは無操作タイマーで必ず閉じる**（`UNPROVISIONED`は15分、`MAINTENANCE`は10分、いずれも1セッション最大30分）。閉じた後に`MONITORING`へ戻す場合は**WARMUP→VALID30秒の品質ゲート**を通してから新しいエピソードを開始する。APを開いたまま放置しても監視停止が恒久化しない。
- AP+STA同時動作でチャンネルが切り替わる制約を初期設定試験で扱う。**APを開いた時点で本番エピソードを終了**するため、AP中の欠測を本番無活動として継続算入しない。
- 通常時の閲覧GETは監視を停止・再起動させない。アクセス負荷がCSI品質へ影響すればUNKNOWNとして扱い、G2の性能不合格を記録する。
- 生CSI・スコア時系列・詳細な個人活動ログは外部へ送信しない。Telegramへの通知文の時刻・区分・集計値は外部サービスへ渡ることを明示する。

---

## 4. 唯一の状態・列挙型定義

### 4.1 全状態モデル

**独立して管理する。別項目の失敗を他の項目へ勝手に伝播させない。**

| フィールド | 許される値 | 永続化 | 意味 |
|---|---|---|---|
| `setup_complete` | `true`／`false` | NVS | 初回設定・校正歩行が成立した履歴。現在監視可能かとは独立 |
| `calibration_status` | `NOT_CALIBRATED`, `VALID`, `REQUIRED`, `FAILED` | 確定値＋起動時再評価 | 保存済み校正が**現環境で使用可能か** |
| `observation_quality` | `WARMUP`, `CALIBRATING`, `VALID`, `UNKNOWN` | RAM | 当該秒のCSI判定可能性 |
| `coverage_status` | `GOOD`, `TRANSIENT_GAP`, `DEGRADED`, `FAULT` | RAM | 現在の観測品質と復帰ゲート（履歴は別カウンター） |
| `monitor_state` | `STARTING`, `ACTIVE`, `OUTSIDE_WINDOW`, `WAITING_TIME`, `PAUSED_SETUP`, `PAUSED_JOB`, `PAUSED_CALIBRATION`, `PAUSED_QUALITY`, `ERROR` | RAM・導出 | 本番CSI観測を進められるか |
| `clock_state` | `UNTRUSTED`, `TRUSTED`, `STALE` | RAM・再評価 | 信頼できる絶対時刻があるか。電源断後の古いNVS日時は信頼しない |
| `notification_state` | `DISABLED`, `READY`, `RETRYING`, `NETWORK_DOWN`, `TIME_UNTRUSTED`, `INVALID_CREDENTIALS`, `RATE_LIMITED` | RAM・導出 | **今**Telegramへ認証済み送信できる見込み |
| `service_health` | `READY`, `LIMITED`, `STOPPED` | 導出のみ | 人に見せる遠隔見守りの総合状態（§4.2の手順で導出。`OUTSIDE_WINDOW`等の計画待機は`LIMITED`） |
| `operation_type` | `CALIBRATION_WALK`, `INACTIVITY_TEST` | ジョブ記録 | ジョブ種別 |
| `operation_state` | §8.1の進行・終端値 | 受付・終端をNVS | ジョブ処理段階。**合格を意味しない** |
| `evaluation_result` | `NOT_EVALUATED`, `PASS`, `FAIL`, `INCONCLUSIVE` | 終端時NVS | ジョブの**測定側の判定** |
| `detection_result` | `NOT_EVALUATED`, `MOTION_DETECTED`, `NO_MOTION`, `INCONCLUSIVE_QUALITY` | 終端時NVS | **検出内容**。種別ごとにPASS条件が異なる |
| `delivery_result` | `NOT_REQUIRED`, `QUEUED`, `RETRYING`, `ACCEPTED_BY_TELEGRAM`, `FAILED_PERMANENT`, `EXPIRED` | 通知イベントに保存 | **通知配送のみ**。ジョブ終端後も変化する |

`reason`、`event_type`、`operation_state`の完全列挙は§8.1・§9.1に記載。未定義の文字列を実装者が追加してはならない。デバッグ時の付加情報は非秘密の`detail_code`整数／`detail_message`（固定文言）へ入れる。

### 4.2 状態の決定順位・矛盾禁止

`monitor_state`は毎秒、次の**優先順位で最初に該当した1件**を表示する。

1. 制御不能・不可逆内部異常 → `ERROR`。
2. 校正・2分テスト実行中 → `PAUSED_JOB`。
3. AP管理・初期設定中 → `PAUSED_SETUP`。
4. `setup_complete=false`または`calibration_status!=VALID` → `PAUSED_CALIBRATION`（初期未導入ならUIに「導入中」表示）。
5. `DAILY_WINDOW`で時刻が非`TRUSTED` → `WAITING_TIME`。
6. `DAILY_WINDOW`で窓外 → `OUTSIDE_WINDOW`。
7. STA非接続、CSIが5秒以上UNKNOWN、または品質復帰ゲート中 → `PAUSED_QUALITY`。
8. 起動／監視復帰のウォームアップ・VALID確認中 → `STARTING`。
9. それ以外 → `ACTIVE`。

**特例**：**直前にACTIVEで、STA接続と校正指紋が維持され、内部エラーがない場合に限り**、CSIのUNKNOWNが連続1～4秒なら`monitor_state=ACTIVE`を維持し、`coverage_status=TRANSIENT_GAP`、その秒の有効観測は加算しない。**STA切断・校正変化・内部異常はこの特例に含めない**。CSIのUNKNOWNが5秒連続となったら`PAUSED_QUALITY`へ移る。

`coverage_status`は：通常`GOOD`、1～4秒欠測中`TRANSIENT_GAP`、5秒以上欠測／VALID復帰ゲート中`DEGRADED`、品質障害確定後`FAULT`。**品質障害`FAULT`がラッチされた間は`PAUSED_QUALITY`、VALID連続300秒でのみ復旧**。長期欠測歴は`episode_has_long_gap`として別保持する。

`notification_state`は独立。優先度は`DISABLED`（未登録）→`INVALID_CREDENTIALS`（既知）→`TIME_UNTRUSTED`（時計）→`NETWORK_DOWN`→`RATE_LIMITED`→`RETRYING`→`READY`。`service_health`は**表示用の総合状態**であり、次の順で決める。

1. `ERROR`、`PAUSED_QUALITY`、または（`PAUSED_CALIBRATION`かつ`setup_complete=true`） → `STOPPED`（**意図しない停止。利用者の対応が必要**）
2. `PAUSED_SETUP`、`PAUSED_JOB`、`PAUSED_CALIBRATION`かつ`setup_complete=false` → `LIMITED`（**利用者が自分で開始した停止、または導入作業中**）
3. `OUTSIDE_WINDOW`／`WAITING_TIME`／`STARTING` → `LIMITED`（**計画された待機であり故障ではない**）
4. `notification_state!=READY`、`coverage_status`が`DEGRADED`／`FAULT`、または`clock_state=STALE` → `LIMITED`
5. それ以外（`ACTIVE`かつ上記条件なし） → `READY`

**時間帯外や時刻同期待ちを`STOPPED`にしない**。毎晩`STOPPED`と表示すると利用者が表示に慣れてしまい、本当の停止を見落とす。`OUTSIDE_WINDOW`は「本日は監視時間外」、`WAITING_TIME`は「時刻同期待ち」と文言で区別し、`STOPPED`は**利用者の介入が必要な状態だけ**に使う。初回導入中の`PAUSED_CALIBRATION`（`setup_complete=false`）も作業中の状態であり`STOPPED`にしない。

**`coverage_status=TRANSIENT_GAP`（1〜4秒の欠測）は`READY`を維持する**。§4.2特例で`monitor_state=ACTIVE`を保つのと同じ理由であり、1秒の欠測で総合状態を見出しレベルで点滅させない。`LIMITED`→`READY`への復帰は**5秒連続**で条件を満たした場合に限り、1秒ごとの往復を防ぐ。`STOPPED`は即時反映し、ヒステリシスを置かない。**`monitor_state=ACTIVE`を「通知できる」表示へ直結しない**。

### 4.3 エピソードを終了する条件と維持する条件

| 契機 | エピソードID | 累積有効観測 |
|---|---|---|
| VALID→UNKNOWN 1～4秒→VALID | **同じ** | **保持**。欠測秒は増やさない |
| UNKNOWN 5秒以上、品質停止／復帰ゲート | **同じ** | **保持し、復帰後に再開**。未評価秒だけ欠測として記録 |
| 品質障害30秒／300秒中累計60秒 | **同じ** | 保持。復旧まで計時加算は停止 |
| 確定動作 | **新規** | 0から |
| 監視窓終了、手動AP、ジョブ、再起動、校正指紋不一致、時間帯モードの時計失効 | **終了** | 引き継がない。停止中の活動は不明 |

**絶対不変条件**：CSIの短い欠測・品質復帰ゲートで**同じエピソードの累積観測秒を0に戻さない**。時間帯外・AP中・電源断を「観測なしの継続」と捏造しない。

---

## 5. 時計・品質・無活動を混同しない計時仕様

### 5.1 時計の2系統

- **単調時計**（`esp_timer_get_time`等）：起動中の1秒評価、エピソードの実経過、ジョブ期限、長押し、Telegram ACK相対期限に使用。NTP時刻補正の影響を受けない。**再起動をまたいで補算しない**。
- **信頼できるUTC**：JSTでの監視時間帯、TelegramのTLS証明書有効期間検証、通知文の絶対時刻、LAN閲覧資格情報の期限に使用。SNTP取得時に異常な飛び・不合理な日時を拒否し`clock_state=TRUSTED`へ。
- MVPの`TRUSTED`は最終同期からの単調時計経過が**24時間以内**かつ現在値に異常がない場合。超過なら`STALE`。**24時間は安全寄りの暫定値であり、通知停止リスクもG0で評価する**。リセット後は再同期まで`UNTRUSTED`。
- **失効の事前通告**：`TRUSTED`の残りが**20時間**（`clock_expiry_notice_hours`）を切った時点で、まだ送信できるうちに`CLOCK_EXPIRING`を1回生成する（§9.2）。再同期に成功したら抑止状態を解除し、次の失効時に再度1回だけ生成する。この通知が送れなかった場合は未配送重要マーカー（§9.4）へ移し、AP画面にも「時刻同期が失効に近づいています」と表示する。**残り時間の表示は管理APおよびLAN閲覧で常時参照できる**。
- TLSはホスト名・CA・日付を検証し、採用SDKで`CONFIG_MBEDTLS_HAVE_TIME_DATE`等を有効化してテストする。**`clock_state!=TRUSTED`ならTelegramへの新規HTTPS要求を保留**し、`notification_state=TIME_UNTRUSTED`を表示する。通信できないことを隠さない。
- `ALL_DAY`は絶対時計がなくても**ローカルCSIと相対無活動計時を継続**できる。ただし**Telegram送信・LAN閲覧トークンの期限検証は不可**。`DAILY_WINDOW`は時計失効で`WAITING_TIME`へ移り現エピソードを終了する。校正値そのものは時計異常で無効化しない。

### 5.2 秒の分類と同一式

本番エピソードの毎秒は、**排他的に次の一方**へ分類する。

- `VALID_OBSERVED`：`monitor_state=ACTIVE`、CSI品質`VALID`、復帰・準備ゲート外、確定動作検査が実施できた秒 → `valid_observation_seconds += 1`。
- `UNOBSERVED`：同じエピソード内のUNKNOWN、5秒以上の欠測停止、品質復帰確認など、動作を正常に評価できない秒 → `unobserved_seconds += 1`。

エピソード開始から1秒刻みで`wall_elapsed_seconds += 1`し、**常に**

```text
wall_elapsed_seconds = valid_observation_seconds + unobserved_seconds
```

を満たす（秒境界の丸め差は表示時±1秒まで、ロジックでは整数カウンターを正とする）。時間帯外・AP・ジョブ・再起動では**エピソードを終了するため**この式の対象外。欠測補完による`valid`増加は禁止。

エピソード開始時に必要なWARMUP＋VALID30秒の事前ゲートは**エピソード外**。エピソード中に5秒以上のUNKNOWNが生じた場合、復帰ゲートの秒は**同じエピソード内の`UNOBSERVED`**。長期欠測後に動作があった可能性は除外できず、通知文に「欠測期間中の活動は不明」と書く。

### 5.3 CSI品質の閾値（G0/G1で再評価する暫定値）

| 条件 | 現在の表示・処理 | エピソード |
|---|---|---|
| **STA接続が維持された状態で**CSI UNKNOWN連続1～4秒 | `ACTIVE + TRANSIENT_GAP` | 保持、有効秒は加算せず欠測秒を加算。VALID復帰後は即計時再開 |
| UNKNOWN連続**5秒** | `PAUSED_QUALITY + DEGRADED` | 保持、VALID**30秒連続**を再開条件とする。ゲート中は未観測 |
| **STA接続切断（長さを問わない）** | **直ちに`PAUSED_QUALITY`**。再接続後に同一fingerprintを確認し、VALID30秒ゲート（障害ラッチ済みなら300秒）を通す | 復帰できる場合エピソードと有効累積を保持し、切断中・ゲート中は未観測。fingerprint変化ならエピソード終了・再校正要求 |
| UNKNOWN連続**30秒**または直近300秒のUNKNOWN合計**60秒** | `PAUSED_QUALITY + FAULT`、`SENSOR_UNAVAILABLE`を1件 | 保持。VALID連続**300秒**の復旧を要求 |
| 品質障害後VALID連続300秒 | `ACTIVE + GOOD`、`SENSOR_RECOVERED`を1件（再開事前条件が満たされる場合） | 累積保持で再開。旧300秒窓が即再発しないよう窓をリセット |
| fingerprint変更 | `PAUSED_CALIBRATION`、`CALIBRATION_REQUIRED` | **終了**。条件が元に戻っても自動有効化なし |

- **品質判定は1秒ごと**。5秒という評価窓、CSI/s閾値、未知連続秒と300秒移動窓の数値は**実機未検証**。キューあふれや不正CSIを動作スコア0として扱わない。
- **ジョブ中の扱い（必須）**：`PAUSED_JOB`の間、本番の品質ラッチ・`SENSOR_UNAVAILABLE`／`SENSOR_RECOVERED`は生成しない。ジョブ内の品質評価は§8.5の`QUALITY_120`と§8.5.1〜8.5.2の工程別規準だけを使用する。ジョブ終了後は本番品質判定を新しい1秒評価から再開し、ジョブ中の欠測を本番の300秒移動窓へ持ち込まない。
- `SENSOR_UNAVAILABLE`が発生済みなら、一時VALID復帰だけで「正常復旧」と通知しない。**VALID300秒連続後にのみ復旧**。その間は`PAUSED_QUALITY`。
- 30秒ゲート／300秒復旧ゲートの途中でUNKNOWNが出た場合、連続カウンターを0に戻して待機を継続する。**エピソードの累積有効時間は保持したまま**。
- 「品質不良なのに警告を抑制し続ける」リスクは、§5.4の`OBSERVATION_INCOMPLETE`／§9の`SENSOR_UNAVAILABLE`で明示する。ただし通信不能時は遠隔送信できない。

### 5.4 本番無活動エピソードと発火条件

**エピソード開始**：`setup_complete=true`、校正`VALID`、監視窓内、STA接続、AP／ジョブなし、WARMUPとVALID30秒を満たした時点。確定動作の発生時は旧エピソードを終了し**新エピソード**を0秒から開始。`DAILY_WINDOW`は窓終了で終了し翌日に持ち越さない。

`T = inactivity_hours × 3600`秒。**評価のたびに以下をこの順で実行**する。

1. 有効な確定動作を検知したら現エピソードを閉じ、新しいエピソードを開始する。先に警告があれば`MOTION_RESUMED`を生成する。
2. **`valid_observation_seconds >= T`**、確定動作なし、当該エピソードで未通知なら`INACTIVITY`を1件生成。「**有効観測合計T時間**で動作未検知」とし、`wall`と`unobserved`、長期欠測の有無を示す。**実時間T時間連続、または人が無事／在室とは書かない**。
3. **`wall_elapsed_seconds >= T`かつ`valid_observation_seconds < T`**で、`unobserved_seconds >= 300`または`valid/wall < 0.95`の場合、`OBSERVATION_INCOMPLETE`の**候補**を立てる。ただし即時生成せず、**`wall = T` から `incomplete_grace`（暫定15分）の猶予**を置く。猶予中に`valid`が`T`へ到達して手順2が成立した場合は**候補を取り消し**、不完全警告を生成しない。猶予満了時になお`valid < T`なら1件生成し、「設定時間が過ぎたが監視不足」と記載する。小さな欠測だけでは早すぎる不完全警告を出さず、観測が進めば手順2を満たす。
   - 例：6時間設定・欠測5分 → `wall=6h`で候補を立てるが、猶予中に`valid=6h`（実経過6時間5分）へ到達するため`OBSERVATION_INCOMPLETE`は**出さず**、`INACTIVITY`だけを送る。
   - `incomplete_grace`はG1の欠測分布で再評価する暫定値。**「判断できない」と「動きなし」を数分差で連続送信しない**ことを設計意図として固定する。
4. `INACTIVITY`または`OBSERVATION_INCOMPLETE`が**解消されないまま24時間**経過したら、`FOLLOWUP_REQUIRED`を生成（§9.3）。基準は最後の確認依頼生成時刻からの**単調時計**。同じエピソードにつき最大1件／24時間、通信断中の複数件は統合する。

**順序上、`INACTIVITY`が出た後に`OBSERVATION_INCOMPLETE`を追加しない**。`OBSERVATION_INCOMPLETE`後に有効観測がTへ到達したら、理由を区別した`INACTIVITY`を追加可。その際、継続通知の24時間起点は新しい`INACTIVITY`の発生へ更新する。

**例1**：5時間59分有効→UNKNOWN1秒→VALID60秒 → 有効6時間・実経過6時間1秒 → `INACTIVITY`。エピソードIDを変えず、30秒復帰ゲートなし。

**例2**：実経過6時間・UNKNOWN30分・有効5時間30分 → `wall=T`で候補、猶予15分後も有効5時間45分なので`OBSERVATION_INCOMPLETE`（実経過6時間15分）。有効6時間まで積み上がれば、後で`INACTIVITY`を追加してよいが、欠測の不確実性を必ず表記。

**例3**：品質障害で30秒・60秒基準に達した → `SENSOR_UNAVAILABLE`。実経過がTになれば**猶予後に**観測不足の`OBSERVATION_INCOMPLETE`も別途1件。**センサー異常自体は家庭内に居ない証明ではない**。品質停止が続く限り`valid`は増えないため、猶予で取り消されず生成される。

**継続通知**：`ALL_DAY`では上記24時間間隔を使う。`DAILY_WINDOW`では窓終了時にエピソードを閉じるため、同じエピソードの継続通知は窓外へ持ち越さず、翌日無活動なら**新しいエピソードの初回確認依頼**を生成する。過去の未配送イベントは消さない。実時間24時間であっても停電／再起動をまたぐ繰り返し時刻は補算しない。

**未解消の意味**：当該エピソードで確定動作がなく、ジョブ・AP・監視窓外・校正変更・再起動で終了していないこと。品質不良で観測できない場合も「異常が解消した」と扱わず、継続通知の文面を**「前回の確認依頼後も状況不明／現在の観測品質」**へ変える。

### 5.5 監視時間帯と閾値

| キー | 初期値 | 制約 |
|---|---|---|
| `schedule_mode` | `ALL_DAY` | `ALL_DAY`／`DAILY_WINDOW` |
| `daily_window` | `07:00–22:00` | `DAILY_WINDOW`でのみ適用。JSTの同日1区間、長さ2時間以上、跨日・曜日指定はMVP対象外 |
| `inactivity_hours` | 6 | 整数1～24。`DAILY_WINDOW`では**`inactivity_hours×3600 < 窓長秒`**。07:00–22:00なら1～14 |
| `motion_sensitivity` | `NORMAL` | `LOW`／`NORMAL`／`HIGH`。G1実測で特徴量閾値を固定 |
| `notify_resume` | true | 警告後の確定動作時に一度だけ通知 |
| `notify_fault` | true | 品質・校正無効・回復を通知（MVPではON推奨） |
| `followup_hours` | 24 | **MVP固定・暫定**。ユーザー画面で変更しない。実用化前に評価 |
| `incomplete_grace` | 15分 | **MVP固定・暫定**。`OBSERVATION_INCOMPLETE`発火前の猶予（§5.4手順3）。ユーザー画面で変更しない |
| `clock_expiry_notice_hours` | 20 | **MVP固定・暫定**。`TRUSTED`残りがこの値を切ったら`CLOCK_EXPIRING`を1回生成（§5.1）。ユーザー画面で変更しない |

検証はUIと`POST /api/config/commit`で共通実装。設定が変化すれば旧エピソードは終了、新条件でWARMUP→品質ゲート後に新規開始し、`CONFIG_CHANGED`を記録・通知試行する。**`motion_sensitivity`の変更は校正条件の変更と扱い、`calibration_status=REQUIRED`へ移して再校正を必須にする**（G1で感度を校正非依存にできると証明するまでは例外なし）。UI-04で保存直後に「再校正完了まで見守り停止」を表示し、続けてUI-05を起動できるようにする。時刻・閾値のみの変更は校正値を無効化しない。

**時間帯の限界**：窓内でも最後の活動が終了間際なら、設定T時間を積み上げる前に窓が終了し、その日は通知されない場合がある。「朝からの無活動保証」と誤説明しない。時刻不明時は窓計算を行わない。2分テストの時間帯独立は§8.3。

---
## 6. QR初期設定、権限、BOOTの物理操作

### 6.1 初回セットアップ手順（UI-00～05）

利用者は対応するESP32基板を自分で用意し、USBでPCにつないで配布サイトからファームを書き込む。書き込み後、その基板専用の設定QRと管理コードを利用者のPCで確認して、以下のスマートフォンでの設定に進む。QRの印刷は任意。

| 順 | 利用者の操作 | 画面・端末の確認条件 |
|---|---|---|
| 0 | 家庭専用BotをBotFatherで作成しトークンを控える | 1世帯1Bot、共通事業者トークンなし。Bot作成はQRだけでは自動化されない |
| 1 | 本体へUSB-C給電し、その基板専用のQRを読む | 端末固有のWPA2設定APにスマートフォンを接続 |
| 2 | `http://192.168.4.1/`を開き機器別の管理コードを入力 | 管理セッションを開始。自動ポータルが出なければURL手入力可 |
| 3 | 家庭の2.4GHz Wi-Fiを登録して接続試験 | STA、BSSID、チャンネル、インターネット、NTPを確認 |
| 4 | Telegram Botトークン登録・通知先ペアリング | `getMe`成功、Webhook競合なし、個人／グループ1件、テスト受信を確認 |
| 5 | 無活動閾値・時間帯・感度を設定 | UIとAPIの共通バリデーションを通過 |
| 6 | 任意で家庭LAN閲覧端末をペアリング | APで一時コード発行→LANでコード交換、閲覧専用Cookie |
| 7 | AP画面から校正・歩行ジョブを開始 | HTTP 202と`operation_id`を受信、30秒退室猶予の後AP／HTTPを閉じる |
| 8 | Telegramの「歩行試験を開始」ボタンを押す | 登録管理者ACK後、5秒安定化→歩行120秒を開始 |
| 9 | Telegram結果を確認する | `setup_complete`と実際の`monitor_state`／`service_health`を分けて表示 |

設定APはインターネットをスマホへ中継しない。BotFather操作・Telegram閲覧に必要なら、スマホのモバイル通信へ切り替え、接続が戻ったときに保存済みセットアップ手順を再開できる。**ファームの書き込みはPCで行い、その後の家庭内設定はスマートフォンで行う。**

### 6.2 QRと長期秘密

| 資格情報 | 仕様 |
|---|---|
| Wi-Fi接続QR | 標準`WIFI:`形式の**機器固有設定AP SSID＋WPA2パスワード**。ラベルは非公開扱い |
| URL用QR | `http://192.168.4.1/`**だけ**。管理コード／Botトークン／閲覧トークンを入れない |
| 固定ラベルID | 印刷QRに対応、工場初期化後も維持 |
| `installation_id` | 機器内のランダム論理識別子。工場初期化で再生成 |
| APパスワード | 機器の初回準備時に発行する128bit相当以上の値。管理コードと別。工場初期化後も既存QRとの整合のため維持 |
| 管理コード | Crockford Base32相当の16文字（**80bit**）。利用者のPCに**4-4-4-4**で表示し、非公開で保存・印刷できる。手入力・貼付可。大文字小文字等の正規化を定義 |
| Telegramペアリングnonce | 128bit以上、一回限り、単調時計10分（登録操作中）。Botのdeep-link以外の公開URLには入れない |
| LAN閲覧コード | 8桁数字、10分有効、試行5回上限。管理者がAPで発行 |
| LAN閲覧Cookie | 128bit以上の乱数、端末内は**検証ハッシュ**のみ保存。上限3件 |

**管理コードは必ずPOST本文のみ**。URL query・fragment・QR・ログ・LocalStorageへ格納しない。秘密をシリアル・例外表示・診断CSVへ出さない。初期設定の`WIFI:`QRは**AP接続秘密を含む**ため外部公開しない。

### 6.3 APの公開・セッション

- 未導入初回起動：APを開き、無操作15分・1回の公開は最大30分。必要なら現地BOOTで再公開する。
- 初回ジョブが**失敗・中断**し`setup_complete=false`：ジョブ終端処理の後、自動で設定APを**10分**公開。導入済みジョブでは**自動公開しない**。
- 導入済み管理：本体BOOTの物理操作によって`MAINTENANCE`へ。**開いた瞬間に本番観測を終了**し、ユーザーへ`MONITOR_PAUSED`を通知試行。
- **`MAINTENANCE`の寿命（必須）**：設定APは**無操作10分／1セッション最大30分**（未導入時と同じ規則）で閉じる。画面とログイン直後に残り時間を表示する。セッションが切れてもAPは閉じず、無操作タイマーで閉じる。
- **APを閉じた後の復帰（必須）**：APを閉じた時点で`PAUSED_SETUP`を解除し、**STAへ戻してWARMUP→VALID30秒の品質ゲート**を通した後に**新しいエピソード**を開始する。MAINTENANCE中に停止していた時間は本番の無活動へ算入せず、「停止中は不明」として扱う。`MONITOR_RESUMED`は実際に`ACTIVE`へ戻った時点で送る（前提不足なら`MONITOR_PAUSED`の理由を更新するのみ）。
- **APが閉じないまま放置された場合を想定しない**：最大30分で必ず閉じるため、BOOT操作後に電源を切らずに放置しても恒久的な監視停止にはならない。G0で無操作タイマーの実測を行う。
- AP管理セッション：絶対30分／無操作10分の短い方。HttpOnly・SameSite=StrictのCookie、CSRFトークン。**API認証とAPが閉じた後のジョブ寿命は独立**。
- APのHTTPは専用WPA2配下だが、ブラウザー上のHTTP自体はTLSではない。環境内の悪意あるAP接続者・端末乗っ取り・物理侵害を完全には防止できない。

### 6.4 家庭LANの閲覧と期限（UI-06）

- **管理コードによるLANログインは禁止**。LANで許されるのは閲覧Cookieを使った`GET /api/status`, `GET /api/config`, `GET /api/operations/{id}`, `GET /api/diagnostics.csv`およびその公開ログイン画面のみ。
- 閲覧ペアリングはAP管理者から8桁コード発行→スマホを家庭LANへ戻し、`POST /api/viewer/redeem`で交換。**このPOSTだけがLANの認証系書き込み例外**。Cookieは`HttpOnly; SameSite=Strict; Path=/; Max-Age`相当、`Cache-Control: no-store`。HTTPのため`Secure`は使えず、盗聴防止は保証できない。
- 閲覧資格は**発行から30日絶対期限**、**最終利用から7日**で失効。失効期限と最新利用日をUTCで保存。最終利用日の永続化は**1トークンあたり原則1日1回以下**とし、再起動後は記録済み時刻で安全側に失効させる（誤差最大24時間程度、**期限を延長しない**）。自動無期限延長なし。
- **時計が非`TRUSTED`なら閲覧Cookieの期限を検証できないため、認証を拒否**する。未認証画面は「時刻未確定で閲覧できません」という一般的案内のみを出し、在宅状況を表示しない。現地APでの管理は単調時計セッションで可能。
- APから個別Cookie失効可、上限3ブラウザー。`GET /api/config`を含むLAN閲覧は**状態変更不可**。LANのHTTP盗聴・改ざんリスクは**MVPとして残り、商用製品にそのまま転用しない**。
- 閲覧GETから機密情報・長期秘密を返さず、レスポンス量・同時接続を制限。結果を閲覧しても本番CSI・ウォームアップ・エピソードに一切影響させない。

### 6.5 BOOT操作の完全な優先順位（PHY）

**用途判定は「押し始めた瞬間のモード」を固定して行い、指を離した時点の長さで一度だけ実行する**。しきい値に達した瞬間には動作を発火しない。ボタンチャタリング・ブートストラップへの影響はG0で検証する。

| 押下開始時の状態 | 離した時の押下長 | 行動 | その押下によるAP起動／初期化 |
|---|---:|---|---|
| **ジョブ中**（退室猶予を含む） | 5秒以上 | **`INTERRUPTED`、`reason=USER_CANCELLED`**。ジョブ候補を破棄 | **ボタン自体ではAPを開かず、初期化も行わない** |
| ジョブ中 | 5秒未満 | 何もしない | なし |
| 通常監視／待機（ジョブなし） | 5秒以上15秒未満 | `MAINTENANCE`へ入り設定APを開く | APのみ |
| 通常監視／待機（ジョブなし） | 15秒以上 | **初期化の第1段階**。60秒以内の2回目操作を待つ | 第1段階だけではAPも初期化もしない |
| 初期化第1段階の待機中 | 5秒以上（60秒以内） | 初期化確認ウィンドウを5分間開きAPを起動 | **画面上の最終承認までは消去しない** |
| 初期化第1段階の待機中 | 5秒未満または60秒超過 | 第1段階を破棄、通常規則へ | 勝手に初期化しない |
| それ以外 | 5秒未満 | 何もしない | なし |

**ジョブ中断後のAP復帰は別処理**：`setup_complete=false`ならD-03に基づき**終端処理後**10分の`RECOVERY_AP`を自動起動。`setup_complete=true`ならAPは開かず、再操作が必要。このため「ジョブ中のBOOTはAPを開かない」と「初回失敗でAP自動復帰」は矛盾しない。

**操作失敗・再起動の扱い**：長押し中にジョブが自然終了しても押下開始モードを用いる。ジョブ中の15秒長押しを初期化第1段階へ昇格させない。タイムアウト・電源断で未完の初期化ウィンドウは破棄し、設定消去なし。

### 6.6 管理コード紛失時の復旧（UI-10）

- §6.5の物理2段階操作で、**5分だけ**初期化確認AP／専用画面を公開。AP接続には印刷済みの端末固有Wi-Fi QRを使用する。
- この専用画面で「家庭Wi-Fi／Bot／管理コード／校正／閲覧権限などを消去」と明示し、管理コード不要の**現地最終確認POST**で確定。通常のAPやSTAからこのAPIを使えない。
- 消去時に`installation_id`・**新しい管理コード**を再生成し、Webに**一度だけ**表示して保存を促す。印刷済み固定ラベルID・AP SSID／パスワードは**維持**する。
- 消去前にTelegramへ通知を試行するが、回線断・権限喪失時の確実な通知はできない。物理的に端末を奪われた場合の初期化防止はできない。
- G0でBOOTが安定動作しなければ**この機能は未達**と明記し、試作段階の代替はUSB再書込・再プロビジョニング。スマホだけで必ず復旧できるとは約束しない。

---

## 7. CSI取得、校正指紋、感度、旧値復帰

### 7.1 CSI入力の要件

| ID | 規則 |
|---|---|
| CSI-01 | 2.4GHzルーターの既知BSSIDの対象パケットを元にCSI取得。ルーターへの送信・応答からのCSI利用方式をG0で実測 |
| CSI-02 | `esp_wifi_set_csi_rx_cb`等の公式APIを使用。**Wi-Fiコールバック内で重い処理・HTTP・TLSを行わずキューへ渡す** |
| CSI-03 | `first_word_invalid`、長さ、サンプル不足、ドロップ、キューあふれ等を検査し無効サンプルを**動作なしの0点で埋めない** |
| CSI-04 | RSSI、パケット数／秒、有効CSI／秒、品質UNKNOWN分布、BSSID、チャンネル、キュー水位、メモリを計測 |
| CSI-05 | 他のAPをソフトウェア上で混ぜない。ただし**自宅APの電波経路に隣人の動作が乗る可能性は排除できない** |
| CSI-06 | パケット要求25／50／100件/s等は**試験条件**。有効受信数は環境・ルーターにより異なり、50/sを保証しない |

### 7.2 動作の確定と感度

- 解析器のスコアへ時間窓・閾値・ヒステリシス／多数決を適用し、**単発の電波スパイクを確定動作としない**。`LOW/NORMAL/HIGH`はG1データから決めるプロファイル。
- 評価不能秒はUNKNOWNとし、確定動作イベントを発生させない。解析の精度を「人体95%検出」等の未測定値で説明しない。
- 隣室・上下階の動作から生じた確定動作は対象者の活動と区別できない可能性があり、**偽活動によるタイマー再初期化が高齢者見守りで危険**。G1／G4で検知率と偽活動抑制の両方を評価する。

### 7.3 校正指紋と保存

- `calibration_fingerprint`は少なくとも接続先BSSID、チャンネル、取得可能なチャネル幅、検知エンジン版／感度定義版、校正方式版を含む。取得不能な項目は`UNKNOWN`として記録し、**取得できていないのに一致とみなさない**。
- ルーターの再起動・チャンネル変更・BSSID変更・幅変更が検出されたら**`calibration_status=REQUIRED`で監視を停止**。後に元条件に戻っても自動復帰しない（D-06）。設置場所・アンテナ向きの変更はユーザーによる**手動再校正要求**。
- 永続化は`active_calibration`（最後に歩行試験PASSで確定したデータ）と`candidate_calibration`（実行中候補）を分離する。候補を**atomic commit**する前に停電・失敗しても旧activeを保持。
- `calibration_status=VALID`は「active値が存在し、指紋が現環境に一致し、強制再校正フラグがない」のみ。旧値を**保存することと使用許可することは別**。
- 再起動では保存フラグだけを信用せず指紋比較・CSI準備と品質ゲートを通す。再起動によって無活動エピソードの経過時間は復元しない。

### 7.4 ジョブ失敗時の旧校正値の決定表

| 校正ジョブの結果・理由 | 旧activeがあり指紋一致 | 旧activeなし／指紋不一致 |
|---|---|---|
| 案内送信失敗、ACK期限切れ（測定に入る前） | **旧値で復帰可**。ただしSTA・品質ゲート後。本番再開は別通知 | `REQUIRED`／初回のみ`FAILED` |
| ユーザー中断（候補commit前） | **旧値で復帰可**。STA・品質ゲート後 | `REQUIRED`／初回のみ`FAILED` |
| **時計異常`CLOCK_UNTRUSTED`**（本番校正品質には無関係） | **旧校正の`VALID`を維持**。時間帯監視／通知には時刻ゲートを適用 | 校正状態を時計理由で変更しない。初回は既存状態のまま |
| 歩行に動作なし／品質不良 | 旧値保持、**`REQUIRED`で停止**。無言で復帰しない | `REQUIRED`／初回のみ`FAILED` |
| Wi-Fi断・指紋変化・内部異常・ジョブ中再起動 | 旧値保持、**`REQUIRED`で停止**。G3で再検証 | `REQUIRED`／初回のみ`FAILED` |
| PASSした校正歩行 | candidateをCRC検査後、atomic commitし`VALID` | 同左 |

**時計の障害だけを理由に校正を破棄しない**。ただし校正PASS後に時刻が失効した場合、`setup_complete=true`でも時間帯指定は`WAITING_TIME`、Telegramは`TIME_UNTRUSTED`になり、総合サービスはREADYではない。`INACTIVITY_TEST`の失敗は原則**校正を無効化しない**（別途、指紋変化や実CSI障害が確認された場合を除く）。

---

## 8. 校正・2分試験：共通の非同期ジョブ

### 8.1 状態・評価・理由の完全列挙

**進行`operation_state`**：`QUEUED`, `EXIT_GRACE`, `WARMUP`, `QUIET_CAPTURE`, `QUALITY_CONFIRM`, `ANNOUNCE_PENDING`, `WAIT_USER_ACK`, `ACK_SETTLE`, `WALK_RUNNING`, `TEST_RUNNING`。

**終端`operation_state`**：`COMPLETED`, `FAILED`, `INTERRUPTED`。**配送失敗によって終端状態を変更しない**。

**`evaluation_result`**：`NOT_EVALUATED`, `PASS`, `FAIL`, `INCONCLUSIVE`。

**`detection_result`**：`NOT_EVALUATED`, `MOTION_DETECTED`, `NO_MOTION`, `INCONCLUSIVE_QUALITY`。

**`delivery_result`**：`NOT_REQUIRED`, `QUEUED`, `RETRYING`, `ACCEPTED_BY_TELEGRAM`, `FAILED_PERMANENT`, `EXPIRED`。

**`reason`（これ以外は実装不可）**：

```text
NONE
CSI_RATE_LOW, CSI_SAMPLE_INVALID, CSI_QUEUE_OVERFLOW,
CSI_FINGERPRINT_CHANGED,
UNKNOWN_DURING_QUIET, UNKNOWN_DURING_CONFIRM,
UNKNOWN_DURING_WALK, UNKNOWN_DURING_TEST,
NO_MOTION_DURING_WALK, MOTION_DURING_INACTIVITY_TEST,
TELEGRAM_ANNOUNCE_FAILED, TELEGRAM_ACK_EXPIRED,
WIFI_DISCONNECTED, CLOCK_UNTRUSTED,
RESOURCE_EXHAUSTED, NVS_WRITE_FAILED,
TIMEOUT_STAGE, TIMEOUT_HARD,
USER_CANCELLED, RESET_DURING_OPERATION, INTERNAL_ERROR
```

**用語の一意性**：旧版の`FAILED_QUALITY`, `FAILED_DELIVERY`, `FAILED_CLOCK`, `PASSED`は**`operation_state`の値としては使用しない**。品質不足は`COMPLETED + evaluation_result=INCONCLUSIVE + reason=UNKNOWN_DURING_*`等で表し、結果を評価する前の障害は`FAILED + NOT_EVALUATED`。送信失敗は**`delivery_result`だけ**で表す。`COMPLETED`は「測定工程を終えた」意味で、合格ではない。

### 8.2 全ジョブに共通する規則

1. AP管理認証＋CSRF＋前提条件（Wi-Fi／校正／Bot／メモリ）を確認し、**`CALIBRATION_WALK`のみ追加で`clock_state=TRUSTED`を要求**する。**`INACTIVITY_TEST`は時計を前提にしない**（§8.4）。同期前提不足は**202前の4xx/5xx**で拒否しジョブを作らない。
2. 同時ジョブ**1件**。`operation_id`は乱数128bit以上、`Idempotency-Key`で再送を同じジョブへ結びつける。受付印・ID・種別をNVSへ書いてから202を返す。
3. 202返却後`EXIT_GRACE`30秒。APの`POST .../cancel`はこの期間のみ有効。**受付後から終端まで、キャンセル以外の設定変更・追加ペアリング・別ジョブなどの管理POSTは409 `OPERATION_BUSY`で拒否**する。その後はAPとSTA HTTPを停止し、STA＋ジョブCSI／Telegramのみ動作。**実行中HTTPポーリングはしない**。
4. 実行中の現地BOOT 5秒以上は**中断のみ**（§6.5）。通常監視の計時とジョブ計時を混合しない。
5. ジョブが測定を終えるか失敗した時点で、結果をNVSへ確定し**必ず終端**へ。結果のTelegram配送は**別イベントキュー**へ追加し、**ジョブの15／20分期限に含めない**。
6. ジョブ終端後、家庭LAN閲覧HTTPを復帰。校正適用可否・監視窓・品質ゲートを評価し、必要条件が満たされたときのみ本番へ戻る。結果画面を閲覧する操作は一切本番へ影響しない。
7. `operation_active=true`が再起動で見つかったら、終端確定記録がない限り**`INTERRUPTED + RESET_DURING_OPERATION`**として確定。中間段階へ自動復帰しない。先に終端記録があればそちらを正として再評価する。
8. ジョブの終端記録・`operation_active=false`は**順序保証されたNVS更新**（終端先、実行印解除後）。結果未保存なら`ERROR`と診断し、成功したと虚偽表示しない。

### 8.3 `CALIBRATION_WALK`の工程と時間

| 順 | `operation_state` | 工程 | 期限 |
|---|---|---|---|
| 0 | `QUEUED` | 202応答を作成、NVS受付印を確定 | 同期前提条件は受付前検証 |
| 1 | `EXIT_GRACE` | 退室猶予。APは期間末で停止 | **30秒** |
| 2 | `WARMUP` | STA CSIを安定化 | **30秒** |
| 3 | `QUIET_CAPTURE` | 静穏CSIを**`candidate_calibration`**へ格納。原則無人（合格条件は§8.5.1） | **60秒** |
| 4 | `QUALITY_CONFIRM` | 前工程と**重複させず**VALID連続30秒の品質確認（§8.5.1）。達成した時点で早期終了 | **最大45秒** |
| 5 | `ANNOUNCE_PENDING` | Telegramへ「開始」ボタン送信。0/5/20秒の最大3試行 | **60秒** |
| 6 | `WAIT_USER_ACK` | 登録管理者のボタンACKを`getUpdates`で受信・検証 | **案内受付から10分** |
| 7 | `ACK_SETTLE` | ACK直後の測定干渉を安定化し、品質を確認 | **5秒**（暫定） |
| 8 | `WALK_RUNNING` | 歩行の有無・品質を**120秒**測定。**`candidate`適用の検出器**で評価（§8.5.2） | **120秒** |
| 9 | 終端 | ローカル結果をNVS確定。通知は別キューで配送 | **ジョブ総ハード期限20分** |

- 測定4工程：**30+60+30+120=240秒**（`QUALITY_CONFIRM`は30秒連続の達成で早期終了するため通常30秒、上限45秒）。退室30秒とACK安定化5秒を加えた**理論最短275秒**に、案内送信と利用者のACK待ち・処理時間が加わる。最長20分は**受付から単調時計で**判定する。
- `ANNOUNCE_PENDING`の試行上限に達したら`FAILED + TELEGRAM_ANNOUNCE_FAILED`。無限再試行禁止。ACK期限切れは`FAILED + TELEGRAM_ACK_EXPIRED`。
- `WAIT_USER_ACK`での`getUpdates`は**Webhook設定が無い場合だけ**。`chat_id`／管理者`user_id`／ジョブID／nonce／10分期限を照合し、offsetでリプレイを防ぐ。`callback_data`は64byte以内のbase64url等で構成する。ACK後は受信ポーリングを停止。
- `ACK_SETTLE`中にCSI品質が悪化したら**試験を開始せず**`FAILED`と`UNKNOWN_DURING_CONFIRM`。正常なら120秒の歩行測定を開始する。
- G1で評価に必要なCSI品質・動作確定規則を満たすか検証。歩行での確定動作を「家族本人の歩行」とは断定しない。

### 8.4 `INACTIVITY_TEST`の工程

`QUEUED → EXIT_GRACE(30秒) → WARMUP(30秒) → QUALITY_CONFIRM(VALID連続30秒、上限45秒) → TEST_RUNNING(120秒) → 終端`。**総ハード期限15分**。`QUALITY_CONFIRM`の合格条件と上限は§8.5.1の共通規則を使う。

- このジョブは明示的な診断操作であり、**通常監視の時間帯指定をこの測定と試験用イベントに限って適用しない**。23時に07:00–22:00設定でも試験を実行する。
- **時刻同期を前提にしない（必須）**：`INACTIVITY_TEST`は`clock_state`が`UNTRUSTED`／`STALE`でも受付・実行する。時刻不調はTelegram再送の前提を壊すが、それは配送の制約であって測定の前提ではない。**通信・時刻が壊れているときこそ診断価値がある**。
- 測定結果は常にNVSへ確定し、`TEST_RESULT`イベントは配送キューへ入れる。`notification_state=TIME_UNTRUSTED`なら`delivery_result=QUEUED`のまま保持し、時刻回復後に§9.4の規則で送る。**配送待ちを理由に測定を拒否しない**。
- 通常の`inactivity_hours`、`daily_window`、`active_calibration`を変更しない。品質不足や動作検知による診断不合格は**校正値そのものを無効にしない**。
- `INACTIVITY_TEST`の**開始にTelegram ACKは不要**。退室猶予後に本体が120秒測定する。試験通知は`TEST_RESULT`イベントとして本番警告と区別する。

### 8.5 共通120秒品質基準 `QUALITY_120`

**校正の`WALK_RUNNING`と2分試験の`TEST_RUNNING`は同一基準。**

| 指標 | 合格条件（暫定） | 結果 |
|---|---|---|
| 検査窓 | 連続する単調時計120秒 | 短縮された成功判定は禁止 |
| VALID秒数 | **114秒以上** | 有効観測が114秒未満なら品質不足 |
| UNKNOWN累計 | **6秒以下** | 7秒以上なら品質不足 |
| UNKNOWN最大連続 | **5秒未満**（0～4秒） | 5秒連続なら品質不足 |
| CSI指紋 | 測定中変化なし | 変化時は`FAILED + CSI_FINGERPRINT_CHANGED` |

120秒は各秒をVALIDかUNKNOWNの一方へ分類するため、`valid>=114`と`unknown<=6`は等価だが、**両数値を結果へ記録して検証しやすくする**。UNKNOWN5秒以上はその時点で品質不合格を確定できる。あくまでG0/G1実測後に更新する暫定基準。

**判定の優先順位**：指紋変化・資源/通信など実行不能→品質不足→動作有無。歩行試験では**品質PASS＋確定動作1件以上→`evaluation_result=PASS, detection_result=MOTION_DETECTED`**、品質PASS＋動作0件→`FAIL, NO_MOTION`。2分テストでは**品質PASS＋動作0件→`PASS, NO_MOTION`**、品質PASS＋動作1件以上→`FAIL, MOTION_DETECTED`。品質不足なら両者とも`COMPLETED, INCONCLUSIVE, INCONCLUSIVE_QUALITY`とし、`reason=UNKNOWN_DURING_WALK`／`UNKNOWN_DURING_TEST`。

| ジョブ | 測定結果 | 終端`operation_state` | `evaluation_result` | `detection_result` | `reason` |
|---|---|---|---|---|---|
| `CALIBRATION_WALK` | 品質PASS・動作あり | `COMPLETED` | `PASS` | `MOTION_DETECTED` | `NONE` |
| `CALIBRATION_WALK` | 品質PASS・動作なし | `COMPLETED` | `FAIL` | `NO_MOTION` | `NO_MOTION_DURING_WALK` |
| `INACTIVITY_TEST` | 品質PASS・動作なし | `COMPLETED` | `PASS` | `NO_MOTION` | `NONE` |
| `INACTIVITY_TEST` | 品質PASS・動作あり | `COMPLETED` | `FAIL` | `MOTION_DETECTED` | `MOTION_DURING_INACTIVITY_TEST` |
| いずれも | 品質不足 | `COMPLETED` | `INCONCLUSIVE` | `INCONCLUSIVE_QUALITY` | `UNKNOWN_DURING_*` |
| いずれも | 案内不能・断線・時刻異常等で評価開始できず | `FAILED` | `NOT_EVALUATED` | `NOT_EVALUATED` | 対応するenum |
| いずれも | 本体操作・再起動で中断 | `INTERRUPTED` | `NOT_EVALUATED` | `NOT_EVALUATED` | `USER_CANCELLED`／`RESET_DURING_OPERATION` |

### 8.5.1 校正ジョブの工程別合格条件（`QUIET_CAPTURE`／`QUALITY_CONFIRM`）

`QUALITY_120`は120秒の歩行・試験区間にだけ適用する。校正の**前段2工程**は目的が異なるため、次の独立した規準を使う。

| 工程 | 長さ | 合格条件（暫定） | 不合格時の終端 |
|---|---|---|---|
| `WARMUP` | 30秒 | 合格判定なし。CSIが`VALID`へ向かうことを確認するだけ | 30秒経過で自動的に次工程。ここでのUNKNOWNは失敗理由にしない |
| `QUIET_CAPTURE` | 60秒 | **有効秒57秒以上**（連続要求なし）。`WARMUP`の後半から数えない | `COMPLETED, INCONCLUSIVE, INCONCLUSIVE_QUALITY, reason=UNKNOWN_DURING_QUIET` |
| `QUALITY_CONFIRM` | 最大45秒 | **30秒連続でVALID**。途中でUNKNOWNが出たら連続カウンターを0へ戻して数え直す。**30秒連続を達成した時点で早期終了**し、45秒を使い切らない。45秒以内に達成できなければ不合格 | `FAILED, NOT_EVALUATED, NOT_EVALUATED, reason=UNKNOWN_DURING_CONFIRM` |

- `QUALITY_CONFIRM`は`QUIET_CAPTURE`の末尾と**重複させない**。`QUIET_CAPTURE`終了後に改めて30秒を測る。
- `QUIET_CAPTURE`の失敗は「静穏データが足りない」であり、**動作の有無を評価していない**。したがって`evaluation_result`は`INCONCLUSIVE`であり、歩行の`FAIL`と混同しない。
- 30秒窓内の再達成を認めるのは、開始直後の1秒欠測で4分の校正をやり直させないため。**連続30秒という意味は変えない**（0秒リセットして同じ窓内で数え直す）。
- 暫定値はG1で欠測分布を測定して更新する。更新時はQLT-05とJOB-16を同時に修正する。

### 8.5.2 校正測定中の検出器（candidate適用）

`WALK_RUNNING`および`QUIET_CAPTURE`の特徴量計算には、**そのジョブで構築した`candidate_calibration`を適用した検出器**を使用する。`active_calibration`で評価すると「commitされる基準」と「試験した基準」が食い違い、PASS後に挙動が変わる。

- `candidate`はRAM上で構築し、`PASS`時のみ§7.3のatomic commitでNVSへ確定する。
- ジョブ失敗・中断時は`candidate`を破棄し、`active`は変更しない。
- `candidate`の構築に失敗した場合は`WARMUP`で終端し、`FAILED, RESOURCE_EXHAUSTED`（メモリ不足）または`INTERNAL_ERROR`。

### 8.6 ジョブと配送の独立（最優先の不変条件）

- **ジョブ終端は測定・内部判定の終了であり、TelegramへのAPI受付ではない**。`INACTIVITY_TEST`が品質PASS・動作なしなら、送信に失敗しても`operation_state=COMPLETED, evaluation_result=PASS`のまま。
- その際`delivery_result=QUEUED→RETRYING→ACCEPTED_BY_TELEGRAM`、または最終的に`FAILED_PERMANENT`／`EXPIRED`へ変化する。**配送だけ後から変わり、測定結果は変わらない**。
- UIの「**測定＋Telegram API受付まで確認**」（`api_delivery_pass`）は、`evaluation_result=PASS`**かつ**そのジョブの`TEST_RESULT`等の`delivery_result=ACCEPTED_BY_TELEGRAM`でのみtrue。**スマートフォンへの実際の配達・既読・対応を示さない**。初期登録の「利用者がメッセージを目視で受け取った」確認は別の手動チェックであり、API受付だけを「端末まで届いた」と表現しない。
- 校正PASSなら`candidate`のatomic commit後に`setup_complete=true`にできるが、配信が未達なら`notification_state`と`service_health`に**「API送信未確認」**を明示し、**総合テスト成功とは表示しない**。
- 通常の結果通知はジョブのハード期限／`ANNOUNCE_PENDING`の3回再試行とは別の**通知キューの有限再試行**に任せる（§9.4）。結果が配送できなくてもジョブが永久に実行中にならない。

### 8.7 失敗後・時刻失効・AP復帰

- **202前の時計不足**：422 `TIME_UNTRUSTED`、ジョブIDなし、校正には影響なし。**`CALIBRATION_WALK`は`clock_state=TRUSTED`を前提とする**（歩行案内がTelegram ACKを必要とするため）。**`INACTIVITY_TEST`は時刻を前提にしない**（§8.4）。
- **歩行測定前の時計失効**：Telegram ACKを取得できなくなる場合は`FAILED, reason=CLOCK_UNTRUSTED`で終端。**旧校正は維持**して§7.4に従う。
- **測定が終わった後の時刻失効**：測定結果と校正確定は維持。結果通知だけ`QUEUED/RETRYING`、`notification_state=TIME_UNTRUSTED`。時間帯監視は`WAITING_TIME`。
- **2分試験失敗**：本番設定と校正値は変更せず、STA/CSI品質の通常ゲートをやり直して復帰。自身の結果を失敗理由として表示する。
- **初回未導入の失敗/中断**：NVSで終端確定後に`RECOVERY_AP`を10分公開。導入済みはLAN閲覧・Telegram通知を試行するが自動AP公開はしない。
- **ハード期限**：校正20分／2分試験15分。途中でも単調時計期限超過で**必ず`FAILED + reason=TIMEOUT_HARD`へ**。結果通知は別キューに引き継ぐ。

---
## 9. Telegram登録・イベント・配送・継続通知

### 9.1 Telegram連携の登録と権限制御

1. 利用者がBotFatherで世帯専用Botを発行。設定APの管理画面でトークンをPOSTし、`getMe`により検証する。
2. `getWebhookInfo`で既存Webhookがあれば**無断解除せず登録を拒否**する。`getUpdates`とWebhookを併用しない。
3. 128bit以上の登録nonce（10分・一回限り）を作り、個人チャット／家族グループで開始コマンドを実行した`chat_id`と管理者`user_id`を照合・保存する。`chat_id`は符号付き64bitに対応する**文字列**として保存し、32bitへ切り詰めない。
4. 登録直後にテスト送信し、家族が受信を確認して確定。Botトークンを共通ファームやGitに埋め込まない。
5. 通常監視では`getUpdates`を停止。**初期登録と歩行ACK中だけ受信**し、`offset`とnonceで古い操作を排除する。通常運転中にTelegramから設定や監視停止の遠隔コマンドは受け付けない。
6. Botトークンを含むAPI URL／ヘッダー、`chat_id`、Cookie等をログ・CSVへ出さない。HTTPS接続はホスト名・CA・有効期間を検証する（§5.1）。

### 9.2 イベント名・意味（唯一のリスト）

| `event_type` | 発生条件／内容 | 重要度 |
|---|---|---|
| `TEST` | 登録時のテスト送信（通常警告ではない） | 通常 |
| `CALIBRATION_RESULT` | 校正歩行の終端結果、`evaluation_result`等 | 通常 |
| `TEST_RESULT` | 2分無活動テストの終端結果 | 通常 |
| `INACTIVITY` | 同一エピソードの有効観測累積が設定Tに達し、動作未確定 | **重要** |
| `OBSERVATION_INCOMPLETE` | 実経過Tで品質不足・有効観測未達。無活動とは断定しない | **重要** |
| `FOLLOWUP_REQUIRED` | 未解消の確認依頼から24時間経過。**継続中と観測不能を区別** | **重要** |
| `MOTION_RESUMED` | 事前の警告があるエピソードで確定動作を検知 | 重要 |
| `SENSOR_UNAVAILABLE` | 品質障害が確定。無活動と同義にしない | **重要** |
| `SENSOR_RECOVERED` | VALID連続300秒で品質障害ラッチを解除 | 通常 |
| `CALIBRATION_REQUIRED` | 校正指紋変更、再校正失敗等で停止 | **重要** |
| `CONFIG_CHANGED` | 閾値・時間帯・感度・通知先などの変更 | **重要** |
| `MONITOR_STARTED` | 初回、`monitor_state=ACTIVE`へ実際に移行 | 通常 |
| `MONITOR_PAUSED` | 管理操作／ジョブ／時計失効等により本番を停止 | **重要** |
| `MONITOR_RESUMED` | 本番の停止要因が解消し、実際にACTIVEへ復帰 | 通常 |
| `RESTARTED` | 再起動後の設定・校正・監視状況の要約 | 重要 |
| `DELIVERY_GAP_SUMMARY` | 配送できなかった重要イベントを、回線・認証復旧後に集約報告 | **重要** |
| `CLOCK_EXPIRING` | 時刻同期の信頼残りが20時間を切った。再同期を促す（§5.1） | **重要** |

- `event_id`（乱数または安全な起動ID＋カウンター）と`episode_id`を付与。通常イベントは必要な場合だけ`episode_id`を持つ。**型が同じでも別エピソードは別イベント**。シリアル番号・本名・住所は通知へ入れない。
- `INACTIVITY`本文例：「**有効に測定できた時間の合計が6時間に達しましたが、動きを検知していません**。実経過7時間20分／測定できない時間1時間20分。欠測中の活動は不明です。電話等でご確認ください」。医学的断定禁止。
- `OBSERVATION_INCOMPLETE`本文例：「6時間経過しましたが、電波測定が不足しています。**安否は判断できません**。機器／ご本人の確認が必要です」。
- `FOLLOWUP_REQUIRED`本文例：「前回の確認依頼から24時間経過しました。**確定した動作は新たに確認されていません**。現在の測定品質：FAULT（活動の有無は不明）」等。静止した本人の状態は断定しない。
- `MOTION_RESUMED`は「電波から動作を検出した」とし、本人の生存・安全を保証する文言にしない。
- `CLOCK_EXPIRING`本文例：「まもなく時刻同期が失効します。この状態が続くと通知を送れなくなります。ルーターのインターネット接続をご確認ください」。**残り時間を明示**する。再同期で解除された場合は**新しいイベントを生成せず**、画面と`clock_state`の更新だけで通知を出さない（抑止状態だけ解除する）。

### 9.3 初回警告・再通知・解消

- **同一エピソードで**`INACTIVITY`と`OBSERVATION_INCOMPLETE`は各最大1件。ただし観測不足の後で有効Tに到達した場合には、種類を変えて追加可能。
- 初めて警告した単調時計時刻（または追加`INACTIVITY`の発生時刻）を起点に**24時間ごと最大1件**`FOLLOWUP_REQUIRED`を生成する。短時間のCSI欠測では起点を更新しない。確定動作でエピソードが解消されたら停止。
- `DAILY_WINDOW`では窓外へエピソードを持ち越さない。翌日、警告条件を満たせば**新しいエピソード**として送る（前日の継続とは表現しない）。時間帯外に継続通知を生成しない。
- 手動AP、ジョブ、再起動、校正無効でエピソードが終了した場合は、**自動的に安否確認が完了したとは見なさない**。未配送の重要イベントは§9.4の集約へ残す。
- **見逃し対策の限界**：通知は既読を保証せず、クラウド死活監視もない。24時間ごとの再通知は家族の実際の確認を代替しない。

### 9.4 配送キューと有限再試行

**ジョブの状態マシンと配送は完全に独立**。TelegramのAPI成功応答は**APIがリクエストを受け付けた**ことのみを意味し、スマホへの配達・既読を保証しない。

1. 送信イベント発生時に重要度と`event_id`を付け、端末内キューへ格納。送信が初回成功すれば`delivery_result=ACCEPTED_BY_TELEGRAM`。
2. 可逆的失敗は**1分→2分→5分→以後最大15分間隔**で試行。HTTP 429時は`retry_after`を考慮。**イベント単体の配送期限は発生から24時間**（起動中は単調時計、再起動をまたぐ場合は**発生時の信頼できるUTC**でのみ判定）。**再起動後に発生時刻が確認できないイベントは期限を推測せず、個別再送を保留して重要イベントなら集約マーカーへ移す**。
3. 24時間を超えた個別イベントは`EXPIRED`で終了し、**重要イベントは`DELIVERY_GAP_SUMMARY`用の永続マーカーへ集約**する。単発イベントの再送を永久に続けず、復旧後に「過去の未配送／現在の状態」を1通で送る。失効させたイベントが何件あったか、集約で詳細が欠落したかを表示する。
4. トークン無効・チャット不存在など確定した恒久エラーは`FAILED_PERMANENT`とし、無限ループ送信しない。重要イベントの集約マーカーは保ち、**利用者が認証を修復した後に**再通知する。
5. 時計が非`TRUSTED`ならTLS送信要求を作らず`notification_state=TIME_UNTRUSTED`、重要マーカーは保持。回線だけ不通なら`NETWORK_DOWN`／`RETRYING`、復旧後に再試行する。
6. RAMキューは小さくし、NVSには**重要な未配送イベント最大4件相当＋集約マーカー**を保存（数値はG0で容量検証）。あふれたら同一種別をまとめ、**重要な未配送が存在した事実を消さない**。不要な活動時系列を永続化しない。
7. 再起動後は事件発生時刻を捏造しない。信頼できるUTCが記録されていればその時刻を、未同期なら「時刻不明／前回稼働中」として報告。**再起動や電源断中の活動を推定しない**。
8. 応答を受け取る前に通信が切れた場合、Telegram側ですでに送信されている可能性がある。**厳密な一度きり配送は保証できない**。イベントIDを本文へ含め、重複を利用者が識別できるようにする。

**`ANNOUNCE_PENDING`だけ別ルール**：歩行ACK案内は**最大60秒・3試行（0／5／20秒）**で打ち切り、通常イベントの24時間再送キューに入れない。期限切れの古い「開始」ボタンで試験を動かしてはならない。**`CALIBRATION_RESULT`と`TEST_RESULT`は通常の通知配送キュー**に入れ、ジョブ終端を遅らせない。

### 9.5 ネットワーク・時刻の障害と復帰

| 状況 | 観測 | 遠隔通知 | 復帰後の扱い |
|---|---|---|---|
| WANのみ断、STAとCSIは正常 | **継続** | 送れずキュー保持 | 過去イベント＋現在状態を区別して通知 |
| STA／家庭Wi-Fi全断 | **UNKNOWN／品質停止**。長期で障害ラッチ | 送れない | 不明区間を示し品質ゲートからやり直す。指紋変更なら校正要求 |
| 電源断／機器故障 | **実行不能** | **機器からは送れない** | 再起動後エピソードは新規、過去の重要未配送は要約 |
| 時刻未同期、`ALL_DAY` | ローカル相対計時は継続 | `TIME_UNTRUSTED`で保留 | 時刻復帰後、古い警告を現在の事象と混同せず送信 |
| 時刻未同期、`DAILY_WINDOW` | `WAITING_TIME`、窓内判定を停止 | 同上 | 時刻復帰後に**新しい**窓内エピソードを開始 |
| Botトークン失効 | ローカル計時継続 | `INVALID_CREDENTIALS` | APで再登録、未配送要約を送信 |
| TelegramのAPI受付成功 | ローカル計時継続 | `ACCEPTED_BY_TELEGRAM` | 配達・既読は未保証 |

**中央監視がない以上、機器が止まった瞬間に外部へ知らせることは不可能**。この製品の遠隔見守りに関する最重要制約としてセットアップにも明記する。

---

## 10. 保存形式・再起動時の復旧・端末の負荷

### 10.1 保存対象

| 対象 | 保存場所 | 再起動時・初期化時 |
|---|---|---|
| 固定ラベルID、機器固有AP SSID／パスワード | 保護された端末固有領域 | 工場初期化後も**保持**。印刷QRを継続使用 |
| `installation_id`、管理コード検証ハッシュ | 利用者NVS | 再起動時復元、工場初期化で**再生成** |
| 家庭Wi-Fi、Botトークン、通知先`chat_id`、管理者`user_id` | 利用者NVS | 復元／工場初期化で消去 |
| 閲覧ハッシュ・発行UTC・期限・最終利用日（最大3件） | 利用者NVS | 時計確認後に検証、初期化で全失効 |
| `setup_complete`、監視設定、指紋変更ラッチ | 利用者NVS | 復元・妥当性再評価 |
| `active_calibration`／`candidate_calibration`、版、CRC、指紋 | NVS独立スロット | candidate失敗ではactiveを破棄しない |
| ジョブ受付印・ID／種別・終端記録・理由 | NVS（イベント時） | 実行中印が残れば`INTERRUPTED/RESET_DURING_OPERATION` |
| 未配送イベント最大4相当＋`DELIVERY_GAP_SUMMARY`マーカー | NVS（イベント時） | 過去として復元、現在の活動とは混同しない |
| 1秒CSI品質・特徴量・タイマー・エピソード | **RAMのみ** | 再起動で破棄し**0から開始** |
| 診断スコア／集計 | RAMの有界リング | 再起動で破棄。生CSIは通常保存しない |

**atomic commit**：candidateをCRC・版・指紋で検査→未使用スロットに確定書込→active選択マーカーを最後に変更。途中で電源断なら最後に正常確定したactiveへ戻す。候補データだけで監視を開始しない。

**ジョブ終端の書込順序**：終端結果レコード確定→`operation_active=false`。再起動で実行中印と終端結果の両方があれば終端レコード優先。中途半端な成功扱いをしない。NVS書込失敗は`monitor_state=ERROR`等の診断・停止にする。

**書き込み頻度**：秒ごとのNVS更新禁止。校正開始・終端、認証変更、設定commit、重要通知発生・状態更新、閲覧最終利用日（最大1件/日/トークン）等に限る。Flash寿命・ヒープ・最大連続空き・TLSハンドシェイクピーク・CSIキューあふれを実測する。

### 10.2 再起動時の判定順序

1. 起動理由・ファーム版・NVS CRC／スキーマ版を検査。重大な不整合は`ERROR`として**安全に停止**。
2. ジョブ受付印と終端レコードを読み、未終端なら`INTERRUPTED + RESET_DURING_OPERATION`を確定。旧校正と候補は§7.4の決定表で処理。
3. `clock_state=UNTRUSTED`としSNTP取得を試す。絶対時刻のNVS値をそのままTLSに使用しない。
4. STAへ接続しBSSID・チャンネル・指紋を再評価。変更を検知すれば`REQUIRED`、元に戻っても無言で有効化しない。
5. `setup_complete`と設定バリデーション、時刻（時間帯指定時）、校正`VALID`、CSI品質を順に検証。必要なら`PAUSED_SETUP`／`PAUSED_CALIBRATION`／`WAITING_TIME`へ。
6. WARMUP→VALID30秒後に**新しいエピソード**を開始。再起動前の有効観測秒・無活動時間を再現しない。
7. `RESTARTED`と未配送の重要情報は、時刻と通信が整ってから送信。通信断中の活動を推定しない。

### 10.3 エピソードと通知の永続化境界

- **活動時系列は端末内であっても、不要に永続保存しない**。再起動前後を連続無活動として結びつけない。
- ジョブ結果と重要通知イベントは断電復旧のため低頻度で保存し、実機でNVS断電試験を行う。
- Factory Resetは利用者設定・管理秘密・通知先・校正・閲覧資格・未配送マーカーを消去するが、**印刷済み端末AP用ラベルIDとWi-Fi QRは維持**。

---

## 11. ローカルHTTP APIの契約（v0.5.1正式）

### 11.1 API権限と一覧

**すべての機密・状態レスポンスは`Cache-Control: no-store`。** 認証が必要なAPIは認証なしで個人の在宅状況を返さない。書込系は**設定APからのみ**、例外はLAN閲覧用`redeem`。

| Method / Path | 内容 | 許可インターフェース／権限 |
|---|---|---|
| `GET /` / `GET /viewer` | 公開設定・ログイン画面の枠（状態なし） | AP／LAN、公開 |
| `POST /api/session` | 管理コードをPOSTして管理Cookieを取得 | **APのみ**。LANから認証不可 |
| `POST /api/viewer/pair-code` | 8桁一時ペアコード発行 | **AP管理者のみ** |
| `POST /api/viewer/redeem` | 一時コードと閲覧Cookie交換 | **LANのみ**。例外POST、期限／回数・Origin検証 |
| `POST /api/viewer/revoke` | 閲覧資格情報の個別失効 | **AP管理者のみ** |
| `GET /api/status` | 監視・品質・時計・通知・エピソード集計 | **LAN閲覧Cookie／AP管理者** |
| **`GET /api/config`** | **監視条件の現在値、編集可否、通知登録有無。秘密は返さない** | **LAN閲覧Cookie／AP管理者** |
| `GET /api/operations/{id}` | 終端結果・配送結果・理由 | **LAN閲覧Cookie／AP管理者** |
| `GET /api/diagnostics.csv` | 上限付きの非秘密診断CSV | **LAN閲覧Cookie／AP管理者** |
| `POST /api/wifi/test` | 家庭Wi-Fi候補接続試験 | **AP管理者のみ** |
| `POST /api/telegram/validate` | `getMe`、Webhook等の事前確認 | **AP管理者のみ** |
| `POST /api/telegram/pair` / `POST /api/telegram/confirm` | 通知先登録・管理者の確認 | **AP管理者のみ** |
| `POST /api/notification/test` | Telegram試験送信要求 | **AP管理者のみ** |
| `GET /api/notification/operations/{id}` | 通知テストの30秒以内の初期受付結果／後続配送 | **LAN閲覧Cookie／AP管理者** |
| `POST /api/config/commit` | 閾値・時間帯・感度・通知設定を保存 | **AP管理者のみ** |
| `POST /api/operations` | `CALIBRATION_WALK`／`INACTIVITY_TEST`を開始 | **AP管理者のみ**、HTTP 202＋ID |
| `POST /api/operations/{id}/cancel` | `EXIT_GRACE`中だけ取消 | **AP管理者のみ**、猶予後409またはHTTP停止 |
| `POST /api/user-config/reset` | 管理コード保持下の通常設定消去 | **物理操作で開いたAP＋管理者**、二重確認 |
| `POST /api/factory-reset/confirm` | 管理コード紛失時の最終消去 | **2段階物理ウィンドウ中のAPのみ**。通常AP／LANから拒否 |

**インターフェース拒否が最優先**：LANの管理系POSTは、Cookieや管理コードを所持しても403 `AP_REQUIRED`。**LANでの`POST /api/viewer/redeem`以外に状態を書き換える例外はない**。閲覧用GETは状態を変更しない。UIが誤ってボタンを出してもサーバー側が拒否する。

### 11.2 `GET /api/config`のレスポンス（長期秘密なし）

```json
{
  "schedule_mode": "DAILY_WINDOW",
  "daily_window": {"start":"07:00", "end":"22:00", "timezone":"Asia/Tokyo"},
  "inactivity_hours": 6,
  "allowed_inactivity_hours": {"min":1, "max":14},
  "motion_sensitivity": "NORMAL",
  "notify_resume": true,
  "notify_fault": true,
  "followup_hours": 24,
  "telegram_configured": true,
  "viewer_can_modify": false
}
```

**禁止フィールド**：`wifi_password`, `bot_token`, `chat_id`, `admin_user_id`, `admin_code`, `ap_password`, `viewer_token`, `nonce`等。設定値の読み取りは閲覧のみで、`GET`を発火条件にして計時や校正をリセットしない。

`GET /api/status`は`service_health`の導出根拠を返す（`monitor_state`・`notification_state`・`coverage_status`・`clock_state`）ため、閲覧者が「なぜLIMITEDなのか」を自分で確認できる。**導出をUI側で再計算させない**。

### 11.3 `GET /api/status`の代表例

```json
{
  "setup_complete": true,
  "calibration_status": "VALID",
  "monitor_state": "ACTIVE",
  "service_health": "READY",
  "observation_quality": "VALID",
  "coverage_status": "GOOD",
  "clock_state": "TRUSTED",
  "notification_state": "READY",
  "episode_id": "ep_0015",
  "wall_elapsed_seconds": 21601,
  "valid_observation_seconds": 21600,
  "unobserved_seconds": 1,
  "episode_has_long_gap": false,
  "sensor_fault_latched": false,
  "inactivity_alert_sent": true,
  "coverage_warning_sent": false,
  "incomplete_candidate_at": null,
  "clock_trusted_remaining_seconds": 68400,
  "current_utc": "2026-11-21T09:00:00Z"
}
```

**注**：数値は仮のJSON例であり、`wall = valid + unobserved`を満たす。`service_health=READY`は現在の状態のみ示し、**過去に1秒の欠測があったことをなかったことにはしない**（カウンターに残す）。`current_utc`は時刻不明なら`null`。`incomplete_candidate_at`は`OBSERVATION_INCOMPLETE`の猶予開始時刻（未開始なら`null`）、`clock_trusted_remaining_seconds`は`TRUSTED`の残り秒数（`STALE`なら`null`）。

### 11.4 非同期ジョブのAPI応答と照会

```http
POST /api/operations
Idempotency-Key: 7a0b85e2-40c8-4725-87ac-708f36591b03
Content-Type: application/json

{"type":"INACTIVITY_TEST"}
```

```http
HTTP/1.1 202 Accepted
Content-Type: application/json
```

```json
{
  "operation_id":"op_W2qUtt7RZgoJ2GnlXZKGGQ",
  "type":"INACTIVITY_TEST",
  "operation_state":"QUEUED",
  "grace_seconds":30,
  "progress_channel":"TELEGRAM",
  "web_paused_during_run":true
}
```

ジョブ終端後に閲覧する例（**検知はPASS、配送は再試行中**）：

```json
{
  "operation_id":"op_W2qUtt7RZgoJ2GnlXZKGGQ",
  "type":"INACTIVITY_TEST",
  "operation_state":"COMPLETED",
  "evaluation_result":"PASS",
  "detection_result":"NO_MOTION",
  "reason":"NONE",
  "valid_observation_seconds":117,
  "unobserved_seconds":3,
  "delivery_result":"RETRYING",
  "notification_event_id":"evt_044",
  "api_delivery_pass":false,
  "monitor_state":"STARTING",
  "last_updated_utc":"2026-11-21T09:00:00Z"
}
```

配送の再試行が後に成功したら、**同じ`operation_id`で`delivery_result=ACCEPTED_BY_TELEGRAM`と`api_delivery_pass=true`になるが、`COMPLETED`／`PASS`／`NO_MOTION`は変えない**。`api_delivery_pass`は`evaluation_result=PASS && delivery_result=ACCEPTED_BY_TELEGRAM`の計算フィールド。

`Idempotency-Key`は受付要求ハッシュと対応付けて、**終端から24時間**は同一キーを既存`operation_id`へ解決する。異なる本文で同じキーなら409。再起動後の時計不明で期限判定が曖昧なら、重複開始を許すより**再送を拒否または既存IDを返す**。

### 11.5 エラーコードとHTTPステータス

| HTTP | `error.code` | 条件 |
|---|---|---|
| 401 | `AUTH_REQUIRED` | Cookie／管理セッションなし |
| 401 | `SESSION_EXPIRED` | 閲覧・管理の期限切れ |
| 403 | `AP_REQUIRED` | LANから管理操作を試行 |
| 403 | `CSRF_REJECTED` | CSRF／Origin／Host検証に失敗 |
| 403 | `CLOCK_UNTRUSTED` | 時刻未確定で閲覧Cookieの期限を検証できない（§6.4） |
| 404 | `NOT_FOUND` | 対象IDの履歴なし（権限確認の後） |
| 409 | `OPERATION_BUSY` | 同時実行ジョブあり |
| 409 | `OPERATION_NOT_CANCELABLE` | キャンセル受付期間外 |
| 409 | `IDEMPOTENCY_CONFLICT` | 同じキーで別要求 |
| 410 | `VIEWER_PAIR_EXPIRED` | 一時コード失効／無効化 |
| 422 | `INVALID_CONFIG` | 設定値の制約に違反 |
| 422 | `CALIBRATION_REQUIRED` | 校正不足の2分テストを拒否 |
| 422 | `TIME_UNTRUSTED` | 受付前の時刻未確定。**`CALIBRATION_WALK`だけに適用**し、`INACTIVITY_TEST`は時刻不調でも実行する（§8.4、CLK-07） |
| 429 | `RATE_LIMITED` | 認証・ペアリング試行上限 |
| 503 | `RESOURCE_NOT_READY` | CSI・Wi-Fi・Telegram・資源不足等で開始不可 |
| 500 | `INTERNAL_ERROR` | 保存異常・システム内部失敗 |

### 11.6 Webの基本保護とライフサイクル

- 管理Cookie／閲覧Cookieに`HttpOnly; SameSite=Strict`、ログイン情報をURL・LocalStorageへ置かない。`Cache-Control: no-store`、`Referrer-Policy: no-referrer`、制限されたCSP・入力長検証・HTML出力エスケープを実装。
- Host／Origin／CSRF検査を実施。外部JS・CDN・解析タグを使用しない。ブラウザー上の「http://」はMVPのLANプライバシーの弱点であることを明記。
- `GET`は読み取り専用、`POST`は適切な権限・インターフェースのみに限定。ジョブ中はHTTPが止まるため、**実行中ステータスポーリングを前提にしない**。
- 各APIの応答JSONはenumを§4・§8から生成し、**未定義コード／未認証の機密露出を単体テストで拒否**する。

---

## 12. 画面一覧とユーザーへの状態表示

| UI ID | 名称 | モード／権限 | 重要な表示・操作 |
|---|---|---|---|
| UI-00 | AP接続・管理コード認証 | AP管理 | 4-4-4-4表示・手入力／貼付、QRだけでは認証完了しない。`MAINTENANCE`時は**AP残り時間**を表示 |
| UI-01 | 家庭Wi-Fi設定・検証 | AP管理 | 2.4GHz、接続結果、STA切替の案内 |
| UI-02 | Bot設定・検証 | AP管理 | BotFather操作案内、トークン入力、Webhook競合表示 |
| UI-03 | 送信先ペアリング・テスト送信 | AP管理 | 個人／グループを1件登録、受信試験、テスト配送結果 |
| UI-04 | 監視条件 | AP管理は変更可／LAN閲覧は**`GET /api/config`表示のみ** | 窓長と閾値の許可範囲、変更による計時再開始を警告 |
| UI-05 | 校正・歩行試験 | APから開始、TelegramボタンACK | 202＋操作ID、退室30秒、各工程、失敗時の復帰案内 |
| UI-06 | 状態・診断 | LAN閲覧／AP管理 | `monitor_state`・`service_health`・CSI品質・有効／欠測／実経過を**別々**に表示 |
| UI-07 | 2分無活動テスト | APから開始 | 時間帯外でも実行可能、120秒品質と結果／配送を分離表示 |
| UI-08 | 認証・閲覧端末管理 | AP管理／LAN閲覧登録 | ペアリング、閲覧Cookie失効、30日／最終利用7日、紛失対応 |
| UI-09 | 障害の原因・復旧 | LAN閲覧／AP管理 | CSI品質異常、時刻異常、通信失敗、指紋変更を混同しない |
| UI-10 | 工場初期化の最終確認 | **物理2段階操作後の専用AP** | 消去内容・新管理コード一回表示。誤操作を防ぐ |

### 12.1 UI表示の強制ルール

- 「設定完了」「監視中」「通知可能」を**別のラベル**にする。`setup_complete=true`でも`monitor_state=WAITING_TIME`や`notification_state=TIME_UNTRUSTED`なら「見守り正常」と出さない。
- 観測1～4秒欠測中は**`ACTIVE／一時的に測定できない秒あり`**。5秒以上なら**`PAUSED_QUALITY／測定再安定化中`**。障害ラッチ中は**`PAUSED_QUALITY／センサー異常`**。状態が1秒ごとに停止と再開を点滅させない。
- **`service_health`も同様に点滅させない**：`TRANSIENT_GAP`では`READY`を維持し、`LIMITED`へ落とすのは`DEGRADED`／`FAULT`／`notification_state!=READY`／`clock_state=STALE`、または計画待機（`OUTSIDE_WINDOW`／`WAITING_TIME`／`STARTING`）のいずれか。`LIMITED`からの復帰は5秒連続を条件とする。`STOPPED`は`ERROR`／`PAUSED_QUALITY`／導入済みの`PAUSED_CALIBRATION`のみ。
- `MAINTENANCE`中は「**管理モード：見守り停止中**」とAP残り時間（無操作10分／最大30分）を表示し、閉じた後に自動で品質ゲート→監視再開することを案内する。
- 時刻同期の残り時間が20時間を切ったら「**時刻同期の失効が近づいています**」を画面に常設表示する（`CLOCK_EXPIRING`に対応）。
- `INACTIVITY_TEST`が検知合格・配送失敗の場合は「**測定合格／通知未確認**」と表示し、「試験失敗」のひと言へ潰さない。
- 校正合格でも時計が失効していれば`setup_complete=true`と`monitor_state=WAITING_TIME`、`notification_state=TIME_UNTRUSTED`を並記する。
- 時刻未確定のLAN Cookie検査ができない間は認証画面に留め、在宅情報を返さない。
- ジョブ結果画面の「閉じる」は**画面遷移のみ**。CSI・校正・無活動エピソードを変更しない。
- 色だけに依存せず「稼働」「停止」「通知不能」「観測不足」を文字でも表示。縦幅360pxからの操作性を検証する。すべてのUI資産は端末内に同梱。

### 12.2 ESP32本体での検出設定（将来案）

スマートフォンやPCのブラウザーで、ESP32-S3／ESP32-C3本体が配信する設定画面を開く。設定APの管理画面で「横切りのみ」「呼吸のみ」「両方」を選び、感度は検出方式ごとに調整する。

- **横切り**は、数秒の間に起きるCSIの大きな変化を使う。
- **呼吸**は、数十秒にわたって繰り返すCSIの小さな変化を使う。

スコアがしきい値を超えたときに検出する方式では、感度を下げるとしきい値が上がる。設定は保存時に本体へ反映し、再起動後はNVSから復元する。感度を変更した場合は§5.5の再校正を経て監視を再開する。

ESP32単体で検出まで行うには、現在PCで試験している判定処理をファームウェアに移す。普段どおりの呼吸を検出できる条件と、機種ごとの検出性能は実機で確認する。

---
## 13. セキュリティ・プライバシーと実用化境界

### 13.1 必須セキュリティ要件

| ID | 要件 | 対応する試験 |
|---|---|---|
| SEC-01 | 端末固有の管理コード80bit・AP秘密・世帯専用Bot。全世帯共通秘密なし | SEC-T01 |
| SEC-02 | 設定APは初期導入・現地物理操作・初回ジョブ失敗時のみ公開。WPA2設定AP | SEC-T02 |
| SEC-03 | 管理認証、CSRF、Host/Origin、試行回数、入力検証、HTML出力エスケープ | SEC-T03 |
| SEC-04 | 管理コード・Botトークン等をURL query／fragment、QR、ログ、CSV、LocalStorageへ埋めない。**例外は次の2つだけ**：(a) 設定APへの接続専用`WIFI:`QR（APパスワードを含む）、(b) **Telegram登録用の10分・一回限りnonce（Botのdeep-linkのみ）**。いずれも用途と漏えい範囲を限定し、管理用秘密はPOST本文でのみ入力 | SEC-T04 |
| SEC-05 | 閲覧／管理の状態取得APIへ長期秘密を返さない。管理コードの認証検証ハッシュのみ保存 | SEC-T05 |
| SEC-06 | Botトークンを含むAPI URLやヘッダーを診断ログ・例外・シリアルへ出さない | SEC-T06 |
| SEC-07 | HTTPSホスト名・CA・証明書の日付を検証し、非TRUSTED時計では送信しない | SEC-T07 |
| SEC-08 | UIは端末内に同梱。CDN・広告・解析・外部JSなし | SEC-T08 |
| SEC-09 | ペアリングnonce・ACKのchat_id／user_id／job_id／有効期限・重複offsetを検証 | SEC-T09 |
| SEC-10 | WANから本体へポートを公開せず、通常のTelegramメッセージで管理操作を受けない | SEC-T10 |
| SEC-11 | トークン紛失・失効・再発行・通常リセット・工場初期化の手順がある | SEC-T11 |
| SEC-12 | 家庭LAN HTTPの盗聴・改ざんを防げない試作上の限界を明示し、商用へそのまま転用しない | SEC-T12 |
| SEC-13 | ジョブID・Idempotency-Key・受付永続印・時刻期限・電源断終端が安全 | SEC-T13 |
| SEC-14 | 家庭LANは**閲覧専用**。管理用POSTは管理コード・Cookieがあっても403 | SEC-T14 |
| SEC-15 | 閲覧コード8桁10分5回、Cookie128bit、絶対30日・最終利用7日、個別失効 | SEC-T15 |
| SEC-16 | 管理による停止・閾値変更・通知先変更・ジョブ開始／中断を記録しTelegramへ通知試行 | SEC-T16 |
| SEC-17 | 初期化は物理2段階＋専用AP画面最終確認。長押し単独では消去しない | SEC-T17 |
| SEC-18 | 一秒UNKNOWNで累積消失なし。長い欠測・品質異常を無活動と誤表示しない | SEC-T18 |
| SEC-19 | 校正／試験の検知結果と通知配送状態を分離し、失敗を成功・成功を失敗に誤表示しない | SEC-T19 |
| SEC-20 | 時刻不能・通知不能では`service_health`をREADYにしない | SEC-T20 |

**本MVPの脅威モデル**：設定APと家庭LANは利用者の管理下にあり、同居者や管理者を概ね信頼する。LAN HTTPは認証Cookieの盗聴・応答改ざんから保護できないため、**信用できない共有Wi-Fiやゲストネットワークでの運用は禁止**。MITのソース公開はコード透明性に寄与するが、物理侵害、脆弱性、通知サービス停止を自動的に防ぐわけではない。

**保存秘密の弱点**：試作でNVS暗号化を未実装なら、フラッシュの物理解析からBotトークン／家庭Wi-Fi秘密が漏れ得る。実機を無制限に配布しない。製品化前にNVS Encryption、Flash Encryption、Secure Boot、秘密のローテーション、署名付きアップデート、脆弱性窓口を評価。**不可逆eFuse設定を検証用基板へ無断で適用しない**。単なるNVS削除ではフラッシュ上の過去データが完全消去される保証もない。

### 13.2 変更通知と通知先の乗っ取り防止

- 見守りに影響する`config/commit`、管理AP開始、校正・試験開始、校正失敗、通知先変更は**監査イベントを記録**し、Telegramへ送信試行。**送信に失敗しても物理的な回復操作を永久に禁止しない**が、「変更済み・通知未達」をAP画面に表示し重要未配送へ残す。
- 通知先の変更前に**旧チャットへの予告を試行**し、新チャットへのテスト配送成功・利用者確認後に切り替える。予告不能ならその事実を表示し、未配送へ残す。旧トークンを誤ってログ化しない。
- 管理コードが無い者でも物理初期化が可能となるため、盗難時の完全防御を主張しない。定期的な運用者の確認手順を文書化する。

### 13.3 プライバシー・電波検出境界

- 通常は生CSI・特徴量時系列を外部へ送信しない。デバッグ専用USB診断を有効にした時のみ、利用者の明示操作で取得する。
- Telegramには「確認依頼・試験・状態変更」と必要最小限の集計時間が送られる。**Telegram側には通知時刻やチャット情報が残り得る**。
- 家庭用ルーターのCSIパケットを選んでも、隣接住戸を通る電波経路の変動を排除できない。見守り対象以外の人物の行動を個別追跡する機能は作らない。
- 無人測定を行うときは自宅内の条件を記録する。隣戸の「真値」は協力が無ければ分からないため、「隣人の動きを完全に除外した」と宣伝しない。

### 13.4 MITと商用利用

- 独自開発したファーム／Web UI／QR用ツール／見守りロジック／API／テストを**MIT**として公開する。第三者のESP-IDF、ESP-CSI、esp-radar、mDNSなどは個別の原ライセンスとNOTICEを保つ。
- `LICENSE`、`THIRD_PARTY_NOTICES`、`SBOM`、依存固定表、再現可能なビルド手順、セキュリティ制約をリポジトリに置く。
- **将来の中央管理サブスクは本仕様外**。MVPの利用に課金や運用者サーバーを要求しない。

---

## 14. 受入試験（値は暫定・未実施）

**合格手順の原則**：①決定的なロジックはPC上の単体テストで障害・時計を注入し、②実機でCSIサンプルとメモリ使用量を計測し、③実住宅で本人歩行・無人・隣接外乱を比較する。**検知アルゴリズムを調整したデータと最終評価データを分ける**。

### 14.1 動作検出・無活動・欠測（DET／MON／QLT）

| 試験ID | 注入・操作 | 合格条件・記録 |
|---|---|---|
| DET-01 | 自室の決めた20回の歩行 | 18/20回以上検知を**暫定目標**。回ごとのスコアと見逃しを記録 |
| DET-02 | 歩行開始から確定までの遅延 | 5秒以内を暫定目標、中央値／最大／見逃しを記録 |
| DET-03 | 6時間30分以上自室を無人にする | 偽確定動作0件を暫定目標。無活動か観測不足かを正しく区別する |
| DET-04 | エアコン／扇風機／ドア／家電の変化 | 偽動作件数・累積リセット数を記録 |
| DET-05 | 着席／静止／睡眠を模擬 | 存在証明と誤説明せず、動作検知のみ評価 |
| DET-06 | 自室別室・壁越し・玄関外・許可ある廊下の歩行 | **対象空間外の偽動作**でタイマーが消える頻度と、**偽動作1件ごとに警告が何分遅れたか**を記録する。累積の遅延分数を必須記録とし、隣室由来で警告が抑制される場合は§14.6のとおり不合格判定に用いる |
| DET-07 | 近隣活動がありそうな時間帯の無人測定 | 誰が動いたかを憶測で断定せず偽活動を記録 |
| DET-08 | 機器設置位置・アンテナ向き・感度を変更 | 室内検出率と外乱による警告抑制の両方を評価 |
| QLT-01 | **STA接続を維持したまま**ACTIVEの5時間59分目にUNKNOWN **1秒** | `monitor_state=ACTIVE`, `coverage_status=TRANSIENT_GAP`、有効累積保持。VALID復帰後30秒待たず続行 |
| QLT-02 | UNKNOWN **5秒** → VALID30秒 | `PAUSED_QUALITY`へ移行、**同じepisode_id・既存のvalid保持**。VALID30秒後に**累積を保持して計時再開** |
| QLT-03 | UNKNOWN連続30秒／300秒窓で累計60秒 | FAULTラッチ、`SENSOR_UNAVAILABLE`1件。VALID300秒後に`SENSOR_RECOVERED`1件、旧窓で即再発しない |
| QLT-04 | 120秒の測定にUNKNOWN累計6秒（最大連続4秒）／7秒／連続5秒を注入 | **両ジョブ共通**。6秒・最大4秒は品質PASS、7秒または連続5秒は品質不足 |
| QLT-05 | 校正`QUIET_CAPTURE`60秒にUNKNOWN 3秒／4秒、`QUALITY_CONFIRM`にUNKNOWN 1秒（1回）／30秒連続を45秒以内に達成できない | 静穏は3秒まで合格・4秒で`INCONCLUSIVE`。確認は1秒欠測後に30秒を再達成すれば合格、未達なら`FAILED, UNKNOWN_DURING_CONFIRM`。**本番の`SENSOR_UNAVAILABLE`を生成しない** |
| MON-01 | `valid=5h59m`→UNKNOWN1秒→VALID60秒 | **`valid=6h`, `wall=6h+1秒`**、同じエピソードで`INACTIVITY`1件 |
| MON-02 | 120秒の診断が失敗しても本番校正VALID | `INACTIVITY_TEST`の不合格では校正を変更しない |
| MON-03 | `wall=T`, `valid=T-30分`, `unknown=30分` | 猶予15分の満了後に`OBSERVATION_INCOMPLETE`を1回。無活動と断定しない。猶予中に`valid=T`へ到達した場合は生成しない |
| MON-04 | `OBSERVATION_INCOMPLETE`後に有効観測T到達 | `INACTIVITY`を後から追加可能。過去の欠測・episode_id保持 |
| MON-05 | 品質停止中に実経過T到達 | センサー異常を表示し、条件を満たせば観測不足の確認依頼を別イベントで作る |
| MON-06 | 動作確定 | 現エピソード終了・新ID・計時0。事前警告がある場合のみ`MOTION_RESUMED`1件 |
| MON-07 | `DAILY_WINDOW`が終了 | エピソード終了、翌日は新ID。窓外で無活動／継続警告なし |
| MON-08 | 6時間しきい値、07:00–22:00の設定と21:00に動作 | 翌日へ5時間を持ち越さない。届かない場合があることを仕様どおり説明 |
| MON-09 | `ALL_DAY`で未解消の警告後24時間経過 | `FOLLOWUP_REQUIRED`1件。動作検知で停止、品質不良では「状況不明」を含む |
| MON-10 | 継続通知が配送失敗・再起動した | 未配送要約を残し、再起動による秒の捏造・大量再通知なし |
| MON-11 | `coverage_status=TRANSIENT_GAP`（1秒UNKNOWN）中の`service_health` | **`READY`を維持**し、見出しがLIMITEDへ点滅しない。`DEGRADED`へ移った時点で直ちに`LIMITED` |
| MON-12 | 導入済みでBOOT 5秒→`MAINTENANCE`→無操作10分／最大30分放置 | APが自動で閉じ、WARMUP→VALID30秒後に新エピソード開始。`MONITOR_PAUSED`→`MONITOR_RESUMED`が対で1件ずつ。停止中の時間を無活動へ算入しない |
| MON-13 | 6時間設定・欠測5分（`wall=6h`で`valid=5h55m`） | **`OBSERVATION_INCOMPLETE`を生成しない**。猶予中に`valid=6h`へ到達し`INACTIVITY`のみ1件。欠測30分なら猶予満了後に`OBSERVATION_INCOMPLETE`1件 |
| MON-14 | `DAILY_WINDOW`の窓外（毎晩）、NTP同期待ち、初回導入中の`PAUSED_CALIBRATION` | `service_health=LIMITED`であり**`STOPPED`にしない**。文言は「本日は監視時間外」「時刻同期待ち」。`ERROR`／`PAUSED_QUALITY`／導入済み`PAUSED_CALIBRATION`のみ`STOPPED` |

### 14.2 校正・指紋・時計（CAL／CLK）

| 試験ID | 条件 | 合格条件 |
|---|---|---|
| CAL-01 | BSSID変更 | `REQUIRED`、監視停止、旧値を自動再採用しない |
| CAL-02 | ルーターチャンネル変更 | 同上 |
| CAL-03 | チャンネル幅／その他取得可能な指紋項目変更 | 取得可能なら差分判定。取得不能は**未検証と記録** |
| CAL-04 | 設置位置・アンテナ方向変更 | 利用者操作による再校正要求。勝手に有効としない |
| CAL-05 | 保存済みVALIDで同条件起動 | 現条件再評価＋WARMUP→VALID30秒、新エピソード0から |
| CAL-06 | 旧VALIDで歩行案内失敗・ACK失効 | 旧校正指紋一致なら旧値で品質ゲート後に復帰可能 |
| CAL-07 | 旧VALIDで歩行動作なし・品質不良 | 旧値**保持**、`REQUIRED`で自動復帰しない |
| CAL-08 | candidate書込途中で電源断 | 旧activeスロットをCRC検証して復元。部分書込候補は使わない |
| CAL-09 | 旧VALIDで時計失効・`CLOCK_UNTRUSTED` | 校正は**VALIDのまま**。時間帯監視はWAITING_TIME、通知はTIME_UNTRUSTED |
| CAL-10 | 指紋変更後に元のBSSID／chへ戻す | **再校正要求ラッチを保持**。自動でVALIDへ戻さない |
| CAL-11 | 初回**歩行・品質判定**が不合格・旧値なし（時計エラーを除く） | `setup_complete=false`、`calibration_status=FAILED`、APを10分再公開。**CLOCK_UNTRUSTEDだけなら校正状態は変更しない** |
| CLK-01 | SNTP未同期で`CALIBRATION_WALK`をPOST | **422 TIME_UNTRUSTED**、ジョブIDを発行しない（`ALL_DAY`でも） |
| CLK-02 | `ALL_DAY`で同期後24時間経過 | CSI・相対観測を継続、**通知TIME_UNTRUSTED／service_health LIMITED** |
| CLK-03 | `DAILY_WINDOW`で時計失効 | 現エピソード終了、`WAITING_TIME`、再同期後に新規開始 |
| CLK-04 | 時刻だけで校正を再度要求していないか | 校正指紋一致なら`VALID`維持 |
| CLK-05 | 不正な日付のTLS証明書／時計とCA検査 | 日付・ホスト名・CA不一致を拒否。時刻検証を弱めて送信しない |
| CLK-06 | 同期成功から20時間経過（残り4時間）／再同期あり | `CLOCK_EXPIRING`を**1件だけ**生成し残り時間を表記。再同期で抑止解除、再度20時間到達で1件。24時間超過時は`STALE`＋`TIME_UNTRUSTED`で送信停止 |
| CLK-07 | SNTP未同期・`STALE`で`INACTIVITY_TEST`をPOST | **受付・実行する**（422にしない）。測定結果をNVS確定し、`TEST_RESULT`は`delivery_result=QUEUED`で保持。時刻回復後に送信 |

### 14.3 UI・認証・物理操作（UI-T／AUTH／PHY／API）

| 試験ID | 操作 | 合格条件 |
|---|---|---|
| UI-T01 | QRで初期設定する | 端末固有AP→機器別の管理コード→家庭Wi-Fi・Telegram・校正までスマホだけで進む |
| UI-T02 | キャプティブポータルが開かない | URL用QRまたは手入力`192.168.4.1`で続行できる |
| UI-T03 | BotFatherのため接続を切り替える | 手順保存、Wi-Fiに戻って再開。秘密をURLに載せない |
| UI-T04 | AP+STAチャンネル変化・Wi-Fi誤入力 | 復旧案内／AP再接続、保存済み値を破損しない |
| UI-T05 | 設定途中に再起動 | 勝手に監視READYにしない |
| UI-T06 | LAN閲覧GETを連続発行 | 本番を止めず、CSIレート・キュー・欠測変化を記録 |
| UI-T07 | 23時、監視時間帯07:00–22:00で2分試験 | 試験は120秒評価・試験通知可能、通常設定は不変 |
| UI-T08 | 結果画面を閉じる／再表示 | **計時・校正・エピソードに影響しない** |
| UI-T09 | mDNSの名前解決失敗 | ルーターのLAN IPで閲覧、現地APで再設定可能 |
| AUTH-01 | AP管理コード入力 | 16文字80bit、4文字区切り・貼付可、誤り上限が機能 |
| AUTH-02 | APで8桁ペアコード発行→LANでredeem | 10分・最大5回・閲覧専用Cookieの発行 |
| AUTH-03 | 閲覧CookieでLAN管理POSTを試行 | **管理コードを持っていても403**。状態・設定不変 |
| AUTH-04 | LANで管理コードを`POST /api/session` | **403 AP_REQUIRED**。管理コードをLANへ送らせない |
| AUTH-05 | 発行30日経過／最終利用7日経過 | 閲覧を失効、APで再ペアリング可能 |
| AUTH-06 | 時計UNTRUSTEDで閲覧Cookie送付 | `403 CLOCK_UNTRUSTED`で状態情報を返さず安全に拒否。認証回復後に閲覧可能 |
| AUTH-07 | 閲覧トークンを1件失効 | 当該端末だけ失効、他2件は維持 |
| PHY-01 | ジョブ中BOOT5秒／15秒 | **中断のみ**。その押下でAP起動・初期化第1段階なし |
| PHY-02 | 導入済みジョブ中BOOT5秒 | 中断・STA結果復帰、AP自動公開しない |
| PHY-03 | 未導入ジョブ中BOOT5秒 | 中断確定後、D-03により**別処理でAP10分自動復帰** |
| PHY-04 | 通常監視5～15秒／15秒＋5秒 | 前者AP、後者初期化確認ウィンドウ。画面承認前はデータ無消去 |
| PHY-05 | ジョブ中に押し始め、終了後に離す | 押下開始時のモードに従い処理、初期化へ昇格しない |
| API-01 | 同時`POST /api/operations` | 409 `OPERATION_BUSY`で二重起動なし |
| API-02 | 同じIdempotency-Keyを再送／異なる本文で再送 | 同じIDを返す／409 `IDEMPOTENCY_CONFLICT` |
| API-03 | `GET /api/config`をAP・LANから呼ぶ | 権限適合、正しい値が返り、**長期秘密は含まれない** |
| API-04 | LANから`POST /api/config/commit`, `/api/operations` | 常に403。監視停止・閾値変更できない |

### 14.4 ジョブ・通知・電源復旧（JOB／NOT／PWR）

| 試験ID | 操作 | 合格条件 |
|---|---|---|
| JOB-01 | 202直後の退室猶予、終了後Web停止 | 30秒は取消可能、以降はAP/STA HTTP停止、ジョブ単独進行 |
| JOB-02 | 校正全工程の時系列 | **30+60+30+120=240秒**（確認工程は30秒連続達成で早期終了、上限45秒）、退室30＋安定5で最短275秒＋送信／ACK待ち |
| JOB-03 | 案内送信失敗を3回 | **60秒以内**で`FAILED, reason=TELEGRAM_ANNOUNCE_FAILED` |
| JOB-04 | ACKが遅い／他人／期限切れ／古いnonce | 管理者だけ通す、期限10分、5秒安定化後に120秒歩行 |
| JOB-05 | 校正120秒歩行・有効な動作あり | `COMPLETED + PASS + MOTION_DETECTED`。配送とは独立 |
| JOB-06 | 校正120秒歩行・動作なし | `COMPLETED + FAIL + NO_MOTION`、旧校正失敗表に従う |
| JOB-07 | 校正120秒でUNKNOWN累計6秒／7秒／連続5秒 | 共通品質規則を適用。6秒・最大4秒は品質PASS、他はINCONCLUSIVE |
| JOB-08 | 2分無活動試験120秒・動作なし | **`COMPLETED + PASS + NO_MOTION`**。本番設定を変えない |
| JOB-09 | 2分無活動試験120秒・動作あり | `COMPLETED + FAIL + MOTION_DETECTED`。校正値を無効化しない |
| JOB-10 | 2分試験にUNKNOWN 6／7秒、連続5秒 | **JOB-07と同じ**品質基準 |
| JOB-11 | ジョブ中再起動／タイムアウト | `INTERRUPTED + RESET_DURING_OPERATION`／`FAILED + TIMEOUT_HARD`へ必ず終端 |
| JOB-12 | 2分試験の測定PASS後、Telegramが失敗→5分後成功 | **ジョブ`COMPLETED/PASS`不変**、配送のみRETRYING→ACCEPTED。`api_delivery_pass`だけfalse→true（**スマホ受信は保証しない**） |
| JOB-13 | ジョブ終端時のNVS書込途中に電源断 | 終端記録優先・未終端はINTERRUPTED。成功を捏造しない |
| JOB-14 | 検査中のfingerprint変更 | 評価より先に失敗扱い。旧校正を勝手に復帰しない |
| JOB-15 | 管理Cookie失効／APが止まる | ジョブ自体は消えず、終端後に閲覧資格で照会できる |
| JOB-16 | 校正前段の品質不良（静穏4秒UNKNOWN／確認30秒未達） | `INCONCLUSIVE, UNKNOWN_DURING_QUIET`／`FAILED, UNKNOWN_DURING_CONFIRM`。**本番の`SENSOR_UNAVAILABLE`を生成せず、ラッチも残さない** |
| JOB-17 | 歩行120秒の評価検出器 | **`candidate`適用の検出器**で評価。PASS後に同条件で本番へ移っても検出挙動が変わらない |
| NOT-01 | 正常なTelegram送信 | `ACCEPTED_BY_TELEGRAM`はAPI受付であり既読ではないと表示 |
| NOT-02 | Botトークン失効 | `INVALID_CREDENTIALS`、通知の無限再試行を止め、集約マーカー保持 |
| NOT-03 | WANだけ断、CSI継続 | ローカル計時維持・送信保留。復旧後過去と現在を区別 |
| NOT-04 | Wi-Fi全断 | 活動不明、品質停止。遠隔へ即時送信できないことを明示 |
| NOT-05 | API応答消失後の再試行 | 同じ`event_id`、重複配信の可能性を許容し記録 |
| NOT-06 | ジョブ結果の配送が24時間失敗 | `operation_state`不変、`delivery_result=EXPIRED`、重要イベントなら未配送要約へ |
| NOT-07 | 時計未同期→後に復旧 | 秘密TLSの検証を弱めず、復旧後に古い通知を要約 |
| NOT-08 | 未解消の無活動確認依頼から24時間 | 同一エピソードに`FOLLOWUP_REQUIRED`1件。品質不良時は無活動断定を避ける |
| NOT-09 | 期限切れイベントが複数・NVS上限超え | 重要マーカーへ集約、詳細の欠落と発生件数を隠さない |
| NOT-10 | 管理AP起動・設定変更・通知先切替 | 監査記録・変更通知を試行。旧送信先へ事前予告を試行 |
| PWR-01 | 再起動／停電 | エピソードと単調時計の継続不可、0から。旧設定・重要未配送・校正指紋を再評価 |
| PWR-02 | 完全電源断のまま6時間 | **端末だけでは遠隔警告不能**。失敗を成功と判定しない |
| PWR-03 | NVS候補校正更新中の強制断 | 最後に正常なactive校正へ戻れる |

### 14.5 SEC要件→試験の対応規則

`SEC-01`～`SEC-20`のすべてに対し、**同番号の`SEC-T01`～`SEC-T20`**を生成・実行する。各試験は§13.1の「対応する試験」列に記載した要件をそのまま検証する。以下の重点ケースを除き、テストの実装は§13.1の文章を受入条件として採用する。

| 試験 | 特に再現すること |
|---|---|
| SEC-T03 | AP Host偽装／Origin不一致／CSRFなし／連続誤認証／パラメータ長超過を拒否 |
| SEC-T04 | QR・ブラウザーURL・redirect先・シリアル・例外・CSVに長期秘密がない。**例外は`WIFI:`QRと10分のTelegram登録nonceだけ**で、nonceが他用途へ流用できないことも確認 |
| SEC-T07 | 不正時刻／期限切れ証明書／CA不一致／ホスト名不一致を拒否 |
| SEC-T13 | 202→NVS印→中断／断電／終端／配送状態という境界で取り違えがない |
| SEC-T14 | LANで管理コード／閲覧Cookieがあっても安全関連のPOSTを**全面拒否** |
| SEC-T15 | 30日／7日の期限、Cookie失効、時計未確定時の拒否 |
| SEC-T17 | ジョブ中長押し／通常長押し／初期化二段階の優先順位 |
| SEC-T18 | UNKNOWN 1秒／5秒／30秒／移動窓60秒、累積維持、観測不足警告 |
| SEC-T19 | 2分試験合格後に通知が遅れても測定PASSを変えない |
| SEC-T20 | 通知TIME_UNTRUSTEDやCSI停止で「総合見守りREADY」にならない |

### 14.6 長時間運転・住宅実測

- **72時間以上連続運転**：再起動・ウォッチドッグ・最大連続ヒープ、Flash/RAM、TLSハンドシェイク時最大消費、NVS書込回数、CSI受信・欠測分布、Telegram負荷、LAN閲覧あり／なしを測定。
- **6時間30分以上の無人試験**：偽確定動作ゼロを暫定目標。`INACTIVITY`または`OBSERVATION_INCOMPLETE`の**理由別発火**を検証。品質不足でも無活動合格にしない。
- **隣接環境の偽検出**：自宅の別室壁越し／玄関外／許可のある廊下を実施。近隣住戸については協力なしに「隣室を除外できた」と主張しない。隣室由来と思われる偽活動で警告が抑制されれば**見守り用途として不合格**。
- **本番データと診断データ**：意図的なウォークテスト・2分テストは本番無活動タイマーをカウントしない。1秒CSIログをUSB診断用のみにして外部クラウドへ送らない。

---
## 15. 実装ゲート・リスクと中止基準

| ゲート | 実装・検証対象 | 進行条件／不成立時の対応 |
|---|---|---|
| **G0：ハードウェア／CSIスパイク** | XIAO基板・アンテナ、CSI受信・レート、1秒品質計測、25/50/100要求比較、Flash/RAM/TLS/BOOT、mDNS増分 | 30分以上の実ルーター測定。**CSIが取得できない・リソースが収まらない場合は原因と限界を報告**し、PIR追加に逃げない |
| **G1：動作・欠測エンジン** | esp-radar適合、動作確定、`QUALITY_120`、UNKNOWN復旧、valid／wall／unobserved計時、隣接外乱 | まず単体・シミュレーションで**状態と計時の不変条件を全件合格**させ、実機で歩行／無人の分離可能性を評価 |
| **G2：QR／AP／LAN閲覧** | スマホWi-Fiプロビジョニング、Web UI、閲覧ペアリング、`GET /api/config`、HTTP停止・再開、LANからの書込禁止 | 端末1台だけで初期設定でき、閲覧GETがCSIを止めず、LAN管理POSTが全拒否される |
| **G3：Telegram／ジョブ／復旧** | Telegram登録、歩行ACK、共通ジョブ、配送分離、時計失効、候補校正atomic commit、BOOT優先、再起動 | **JOB／CLK／AUTH／PHY／API／NOT**試験を合格。終端と配送が混ざらない |
| **G4：住宅内長時間検証** | 6時間30分無人、隣接外乱、72時間耐久、通信断、継続通知、報告 | 安定性・偽確定動作の観測値を記載。隣室由来の偽活動が警告を抑制するなら**実用見守りとして不合格** |

### 15.1 G0で必ず記録する一次データ

- 使用基板の型番／版数／アンテナ接続写真と公式手順との差異。
- ルーター型番、SSID構成、BSSID、2.4GHzチャンネル、距離、障害物。公開報告ではMACなどは匿名化。
- CSI受信総数・有効数／秒、パケット不正率、欠測連続長の分布、品質ウィンドウの実測値。
- CSIコールバックキュー、Wi-Fi／TLS／HTTPのタスク・スタック、ヒープピーク／最大連続空き、Flashパーティション使用量。
- BOOT 5秒・15秒を実機で認識できるか、ブートモード・リセットに干渉しないか。
- LAN GETアクセス、Telegram送信、`getUpdates`がCSI取得品質へ与える影響。

### 15.2 G0/G1で見直してよい「暫定値」と固定してはいけないもの

| 暫定値 | 変更の条件 | 変えてはならない原則 |
|---|---|---|
| パケット要求25/50/100件/s | 実CSI数・負荷の実測 | 不足サンプルを動作なしに埋めない |
| 品質UNKNOWN 5秒、30秒、300秒窓60秒、復旧VALID30/300秒 | 屋内の欠測分布と検知感度・偽警報の両面で比較 | **1秒欠測で累積を消さない／重い欠測を無活動と断定しない** |
| `QUALITY_120`の114秒／連続5秒 | G1の実測 | **歩行・2分テストは必ず同じ品質基準を参照** |
| 校正前段の`QUIET_CAPTURE`57/60秒・`QUALITY_CONFIRM`30秒 | G1の欠測分布 | **工程ごとに目的が違う規準を混ぜない**。本番の品質ラッチへ流用しない |
| `incomplete_grace`15分 | G1/G4の欠測分布と通知頻度 | **「判断不能」と「動きなし」を数分差で連続送信しない** |
| 観測不足 `unobserved>=300`秒または観測率95%未満 | G1/G4のシミュレーション・住宅実測 | 無活動イベントと品質不足イベントを混同しない |
| 時計の24時間信頼有効期間 | TLS検証・時計ドリフトと通知不能リスクの実測 | 不確かな時計のまま証明書有効期間検証を回避しない |
| 時計失効の事前通告20時間 | 同期失敗の起こりやすさと通知負担の実測 | **黙って通知不能にならない**。残り時間を利用者に見せる |
| 継続通知24時間 | 家族運用・通知負担の検証 | 未解消警告が永久に無言にならない設計意図を保持 |
| BOOT 5秒／15秒 | 実機物理ボタン検証 | **ジョブ中断・AP起動・初期化が同じ押下で多重発火しない** |

値の更新には、仕様改訂番号・測定結果・影響する試験IDを必ず添える。測定していない数値を性能保証へ書き換えない。

---

## 16. 実装モジュールと成果物

### 16.1 モジュール境界（重複した状態ロジックを作らない）

| モジュール | 主な責務 | 真実の保持元 |
|---|---|---|
| `wifi_csi_source` | 既知BSSIDのCSI入力・品質カウンター・欠測注入 | `observation_quality` |
| `motion_detector` | CSI特徴量→確定動作、感度プロファイル | motion event |
| `calibration_store` | 指紋、active／candidate、atomic commit、`calibration_status` | NVSの校正記録 |
| `monitor_engine` | **唯一の無活動エピソード計算／wall・valid・unobserved** | RAMエピソード |
| `time_service` | SNTP／単調時計、`clock_state`、JST窓 | 時計の真偽判定 |
| `monitor_state_resolver` | §4.2の優先順位から状態を**導出** | `monitor_state` |
| `operation_manager` | **唯一のジョブ状態マシン**、期限、BOOT中断、結果永続化 | NVS受付印／終端 |
| `telegram_connector` | Bot登録、Webhook確認、ACK受信、HTTPS送信 | Bot設定・配送API |
| `notification_queue` | イベントID、Retry、期限、配送結果、未配送要約 | NVS重要マーカー |
| `web_api`／`web_ui` | AP書込認証・LAN閲覧・QRウィザード、認可済み操作を担当モジュールへ**指示** | 独自の状態を複製せず各モジュールから読み込む |
| `auth_store` | 管理コード検証、閲覧コード／Cookie／期限／失効 | 資格情報NVS |
| `diagnostics` | 非秘密の状態・試験・メモリ・キュー計測 | リングバッファ |

UIやTelegram処理側に**独自の第2タイマーや第2状態遷移**を持たせない。**`monitor_engine`だけがエピソードを開始・更新・終了**でき、`operation_manager`だけがジョブを終端する。通知の配送成功は`notification_queue`のみが更新する。

### 16.2 リポジトリ成果物

```text
mimamori/
├── firmware/                 # ESP-IDF app、ビルド設定、パーティション
├── web/                      # 端末同梱の日本語Web UI、外部CDNなし
├── tools/                    # 個体秘密／QRの安全な製造用生成器
├── tests/
│   ├── unit/                 # 状態・エピソード・品質・ジョブ・時計
│   ├── integration/          # API、認証、Telegram模擬、NVS故障注入
│   └── hardware/             # G0～G4の実機・住宅内試験記録
├── docs/
│   ├── specification-v0.5.1.md
│   ├── setup-guide.md
│   ├── recovery-guide.md
│   ├── known-limitations.md
│   └── validation-report-template.md
├── LICENSE                   # 独自開発物: MIT
├── THIRD_PARTY_NOTICES
├── SBOM
└── README.md
```

実端末の管理コード・Botトークン・Wi-Fiパスワード・QR接続秘密・生の個人活動データは公開リポジトリへ含めない。テストはダミー値と合成CSI・明示許可されたローカル実測データを使用する。

---

## 17. 仕様内の不変条件・コードレビュー時のチェック項目

**ここに列挙した条件は、例外の追加や実装の都合によって破ってはならない。**

| 番号 | 不変条件 | 検証する試験 |
|---|---|---|
| INV-01 | エピソード中、`wall=valid+unobserved`。UNKNOWNや復旧ゲートは`valid`に加えない | MON-01, QLT-01～03 |
| INV-02 | 一瞬のCSI UNKNOWNは**エピソードを消さず、ACTIVEとTRANSIENT_GAPで表す** | QLT-01 |
| INV-03 | UNKNOWN5秒以上でも累積有効秒は**保持**。復帰後は同一エピソードで再開 | QLT-02, MON-04 |
| INV-04 | 校正・ジョブ・AP・監視窓外・再起動では本番エピソードを終了 | MON-07, PWR-01, UI-T08 |
| INV-05 | 120秒品質判定は**同一の`QUALITY_120`関数**で行う | QLT-04, JOB-07, JOB-10 |
| INV-06 | `operation_state=COMPLETED`は測定終了でありPASSを意味しない | JOB-05～10 |
| INV-07 | 配送再試行・配送失敗では終端したジョブの`evaluation_result`を変えない | JOB-12, NOT-06 |
| INV-08 | ジョブ受付後のBOOTは**中断のみ**。AP自動復帰は導入前失敗時の別ルール | PHY-01～05 |
| INV-09 | 時刻の異常だけで校正VALIDをREQUIREDに変更しない | CAL-09, CLK-04 |
| INV-10 | `ALL_DAY`は相対計時できても、時計が信頼できなければ**TLS通知不可** | CLK-02, CLK-05 |
| INV-11 | LANの閲覧Cookieで安全関連設定・ジョブ開始は絶対不可 | AUTH-03～04, API-04 |
| INV-12 | `GET /api/config`・`GET /api/status`で秘密を返さず、状態を変えない | API-03, SEC-T05 |
| INV-13 | 未解消の警告は**24時間ごと**に継続確認依頼を生成（窓／エピソードの範囲内） | MON-09, NOT-08 |
| INV-14 | 旧校正は候補失敗で消えないが、指紋不一致の旧値を**自動有効化しない** | CAL-07～10 |
| INV-15 | `service_health=READY`は§4.2の手順で `ACTIVE`＋`notification_state=READY`＋`coverage_status`が`GOOD`または`TRANSIENT_GAP`の場合のみ | SEC-T20, MON-11 |
| INV-16 | 未配送の重要警告は有効期限で黙って消えず、**集約マーカーに引き継ぐ** | NOT-06, NOT-09 |
| INV-17 | 1回の押下でAP起動と工場初期化確認を同時に行わない | PHY-01～05 |
| INV-18 | 端末・ネットワーク全断を端末単体で遠隔検知したと主張しない | PWR-02 |
| INV-19 | 1〜4秒の`TRANSIENT_GAP`は`service_health`を`READY`から落とさない。`LIMITED`復帰は5秒連続を条件とする。計画待機（窓外・時刻待ち）は`LIMITED`とし`STOPPED`にしない | MON-11, MON-14 |
| INV-20 | ジョブ中は本番の品質ラッチ・`SENSOR_UNAVAILABLE`を生成せず、ジョブ専用規準だけを使う | QLT-05, JOB-16 |
| INV-21 | `OBSERVATION_INCOMPLETE`は猶予を持ち、猶予中に`INACTIVITY`が成立したら生成しない | MON-13 |
| INV-22 | 時刻の不調で`INACTIVITY_TEST`の**測定**を拒否しない。拒否するのは`CALIBRATION_WALK`だけ | CLK-07 |
| INV-23 | 歩行の評価は`candidate`適用の検出器で行い、PASS時のみactiveへcommitする | JOB-17 |
| INV-24 | 時計失効は事前に通告する。`CLOCK_EXPIRING`を送れない場合は未配送重要マーカーへ残す | CLK-06 |

### 17.1 実装前の仕様チェック（機械的に確認）

- 状態値は§4.1と§8.1の列挙のみで統一し、例／API／試験へ**未登録のenumを持ち込まない**。
- `QUALITY_120`は**1か所の定数・同一の評価関数**を校正歩行と2分テストから参照する。
- 時間の`T`は本番エピソードだけに適用し、**2分試験へ時間帯・6時間閾値を適用しない**。
- `clock_state`、`calibration_status`、`monitor_state`、`notification_state`、`delivery_result`は**独立した責務**。一方の失敗で関係ない状態を壊さない。
- 終端`operation_state`が確定した後は、**配送結果以外のジョブ結果を変更しない**。
- テストコードで`UNKNOWN`の0/1/4/5/6/7/30秒・60秒累計・300秒回復、BOOT4/5/14/15秒、ジョブACK期限±1秒を**境界値テスト**する。
- 校正と試験中にWebが止まることをUI/操作書に明記し、**存在しない実行中ポーリングAPIへ依存させない**。
- `service_health`の導出は1か所（`monitor_state_resolver`）に集約し、`TRANSIENT_GAP`を`LIMITED`へ落とさない。UI側で独自に再計算しない。
- `MAINTENANCE`のAP閉鎖は無操作10分／最大30分の**同じタイマー関数**を未導入時と共有し、閉鎖時に必ず品質ゲートを通す。
- `OBSERVATION_INCOMPLETE`の発火は**候補→猶予→確定**の3段階で実装し、猶予中の`INACTIVITY`成立で候補を取り消す。

---

## 18. 実機未検証事項・MVP停止条件

| 未検証事項 | 判断の条件 |
|---|---|
| ルーター応答でXIAO ESP32C3 1台のCSIが十分取得できるか | G0のCSI/s、欠測分布、解析器入力条件 |
| 4MB Flash・400KB SRAMでWeb／TLS／CSI／ACKが共存するか | G0/G3のピークヒープとFlash余裕。無理ならmDNS等の任意部分を削る |
| ArduinoではなくESP-IDFでのesp-radar実機適合 | SDK版・依存版・解析器APIの実際の動作確認 |
| 1秒UNKNOWN・5秒保留・VALID30／300秒は妥当か | G0/G1のネットワーク負荷・測定精度に基づき再評価 |
| 校正前段`QUIET_CAPTURE`57/60秒・`QUALITY_CONFIRM`30秒は妥当か | G1の欠測分布。実測で厳しすぎる／緩すぎる場合は値を更新しQLT-05・JOB-16を同時修正 |
| `incomplete_grace`15分は妥当か | G4で「判断不能」と「動きなし」の連続通知が起きないことを確認 |
| `MAINTENANCE`の無操作10分／最大30分とBOOT放置時の復帰 | G0/G2でタイマーと品質ゲート復帰を実測 |
| 有効観測114秒／120秒は妥当か | 校正歩行と無人試験で同時評価 |
| 隣住戸の動作を誤検知しないか | 自宅内壁・廊下の代理試験＋可能なら同意を得た隣接テスト。**保証不可** |
| LANの閲覧負荷がCSIへ影響しないか | G2で連続閲覧あり／なし比較。成立しなければD-02要件未達 |
| BOOTの長押しを走行中に安全に扱えるか | G0/G3でブートモード競合やリセットを測定 |
| NVS暗号化なしの物理漏えい | **商用化前の未対策**。このまま他世帯へ配布しない |
| NTP長期不調・停電・ISP断の遠隔未通知 | 中央死活監視なしでは**構造上解決不可**。運用上の制約として告知 |
| Telegramが利用者のBot作成を簡単にできるか | 初期設定の実ユーザーテスト。BotFather操作は残る |
| SDK・依存ライセンスの最終確認 | 採用commit固定後に第三者依存全件を監査 |

**不成立時の原則**：追加センサーや中央サーバーを勝手に足して「同じMVPに合格」としない。単体方式で不成立になった要因、測定条件、回避可能性と限界を実験結果として報告する。

---

## 19. 一次資料（APIと基板仕様の裏付け）

以下は公開仕様・制約の確認用であり、**本書の秒数・検知精度・住宅内合格基準を外部資料が保証するものではない**。参照日：2026-11-21。実装時には使用SDK・ライブラリの実バージョンでAPIを確認し、仕様の破壊的変更があれば文書を改訂する。

- **[R01]** Seeed Studio XIAO ESP32C3 Getting Started — https://wiki.seeedstudio.com/XIAO_ESP32C3_Getting_Started/
- **[R02]** Seeed Studio XIAO ESP32C3 WiFi Usage（付属アンテナIPEX接続・AP利用時の発熱注意） — https://wiki.seeedstudio.com/XIAO_ESP32C3_WiFi_Usage/
- **[R03]** Espressif ESP-CSI `csi_recv_router` — https://github.com/espressif/esp-csi/blob/master/examples/get-started/csi_recv_router/README.md
- **[R04]** ESP-IDF ESP32-C3 Wi-Fi Vendor Features（CSI API／Wi-Fiコールバックの制約） — https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/wifi-driver/wifi-vendor-features.html
- **[R05]** ESP-Radar候補v0.3.4 — https://components.espressif.com/components/espressif/esp-radar/versions/0.3.4/readme
- **[R06]** ESP-IDF HTTP Server — https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/protocols/esp_http_server.html
- **[R07]** ESP-IDF mDNS（ESP-IDF v5.0以降別コンポーネント） — https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/protocols/mdns.html
- **[R08]** ESP-IDF NVS — https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/storage/nvs_flash.html
- **[R09]** Telegram Bot API（`getUpdates`、`sendMessage`、`answerCallbackQuery`、`retry_after`） — https://core.telegram.org/bots/api
- **[R10]** ESP32-C3 NVS Encryption — https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/storage/nvs_encryption.html
- **[R11]** ESP32-C3 Flash Encryption — https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/security/flash-encryption.html
- **[R12]** ESP-IDF本体ライセンス — https://github.com/espressif/esp-idf/blob/master/LICENSE
- **[R13]** ESP-CSIライセンス（Apache-2.0） — https://github.com/espressif/esp-csi/blob/master/LICENSE
- **[R14]** MIT License（OSI） — https://opensource.org/license/mit
- **[R15]** Apache License 2.0 — https://www.apache.org/licenses/LICENSE-2.0
- **[R16]** ESP32-C3 mbedTLS日付検証設定の説明（採用版でKconfigを固定） — https://docs.espressif.com/projects/esp-idf/en/v5.0/esp32c3/api-reference/kconfig.html

---

## 20. MVP完了条件・次の作業

次を**すべて**満たした段階で「セルフホスト版MVPの検証可能な試作が完成」と呼ぶ。

1. **XIAO ESP32C3 1台、CSIのみ、追加センサーなし**で実ルーターとのCSI取得と動作検知が動く。
2. PCでのファーム書き込み後に、QRとスマートフォンで家庭初期設定ができる。BotFatherによるBot作成は手動。
3. 校正歩行と2分試験が**共通の品質関数・別の検知合格条件**を使用し、ジョブ終端と通知配送を混同しない。
4. 欠測時に`valid／wall／unobserved`が正しく進み、1秒UNKNOWNで6時間の積算がゼロにならない。
5. 無活動・観測不足・品質障害・通信断・時計異常を区別し、家庭向けの文面で確認依頼できる（通信できる場合のみ）。時計失効は**事前に通告**され、黙って通知不能にならない。
6. 家庭LANで閲覧できるが、LANから設定変更・ジョブ開始・監視停止を実行できない。
7. 再起動・校正候補失敗・物理BOOT・管理コード紛失時の復帰が、定義した経路どおり動く。`MAINTENANCE`の放置でも監視停止が恒久化しない。
8. 自室歩行・無人・隣接空間による偽動作を測定し、**隣室由来の誤検知で警告が抑制される場合は、見守り用途として不合格**と報告する。偽動作ごとの**警告遅延分数**を記録する。
9. 自作MITと第三者ライセンスを区別し、ビルド手順・既知の制約・実測記録を公開できる。

**現在の工程**：S3でダッシュボードとTelegram遠隔設定、2 MiB領域と閲覧用QRの実装まで進んだ。IP用QRからスマホのグラフ表示は確認済み。固定名QRの家庭LAN確認、家庭Wi-Fiの初回設定、C3実機のG0評価、品質・校正の統合、長時間評価が残る。具体的な未実装・未検証項目は [開発状況](docs/development-status.md#残りの工程) を参照する。暫定値を変更する場合は、関連する不変条件・試験・測定結果を同時に更新する。

## 付録D Telegram遠隔設定の試作拡張（2026-11-23）

`experiments/c3-csi-live` では、§1.2・§6・§9・§11・§12・§20の認証・操作経路を次の方針に更新する。ダッシュボードへのログインと設定変更は利用者が決める1つのパスワードに統一し、同じ画面でしきい値・Telegram・通知条件・旅行モード・パスワードを変更する。管理キーの追加入力は行わない。初回とパスワード紛失時は本体の設定用Wi-Fiから設定する。

本文のD-02（LAN閲覧専用）、D-07（管理コードの別認証）、§6の閲覧ペアリング、§9の通常受信停止と、それに対応する旧AUTH／API試験・§20の条件6は、この試作の認証・遠隔操作には適用しない。試作の回帰試験は `experiments/c3-csi-live/tests/` に保存する。品質・校正・ジョブの未実装項目を達成済みとは扱わない。

- 遠隔操作は初期状態でオフ。本体に登録したチャットと許可したTelegramユーザーIDの両方を照合する。最初の操作担当者はBotの開始リンクを開いた登録者で、ダッシュボードから家族の申請を承認・解除できる。上限は4人。
- 起動時・有効化時に「状態を確認」「設定を開く」のボタンを送り、入力欄のBotメニューにも登録する。ダッシュボードから再送できる。`/status`・`/settings` も引き続き使える。設定では旅行モード、通知条件、横切り・呼吸のしきい値を変更し、確認後に保存する。新しい担当者は登録済みグループのBotメニューから申請するか、`/request@Botのユーザー名` を送る。
- 操作は本人・チャット・メッセージ・ランダムID・5分の有効期限に結び付ける。保存時の世代番号を照合し、ブラウザの変更を古い確認画面で上書きしない。保存成功後に完了を返信する。
- `getUpdates` を通常運転でも使い、Bot登録・通知・受信の通信を1ワーカーで直列化する。通知送信を優先し、応答サイズ・受信件数・再試行間隔を制限する。起動前や有効化前の古い操作を実行しない。
- 設定値、旅行モードの計時、NVSへの保存はブラウザとTelegramで共通化する。通知条件の合計・連続時間とAND／OR、時間帯、終了時の集計も操作対象とする。

試作の具体的な導入手順と制限は `experiments/c3-csi-live/README.md` の「Telegramからの遠隔設定」に記載する。


## 付録E QR導線の実装設計（2026-11-24更新）

[QRからダッシュボードを開く導線](docs/qr-onboarding-design.md) のQ0／Q1を実装した。**家庭Wi-Fiをスマホから登録するQ2は未実装**。S3はIP用QRからログイン・グラフ表示を確認し、固定名はPCで解決・HTTPS応答を確認した。同じテザリング元のスマホはDNSエラーとなるため、固定名QRの受け入れは未完了。[実装と試験結果](docs/qr-dashboard-trial.md) を参照。

- Q0でNVS／PHYの位置を保持した2 MiBアプリ領域と機器情報を実装し、S3を設定維持で更新した。Q1で固定名とPC生成器を追加した。Q2で家庭Wi-Fiの登録と切り替え案内、Q3で復旧・C3実機を確認する。
- 普段のQRは `https://mimamori-<機器ID>.local/`。初回は機器固有APの `WIFI:` QRと `http://192.168.4.1/` のQRを順に使う。QRによるログイン省略はしない。機器IDはSTA MACの12桁小文字16進表記とする。
- mDNSの導入によりIP変更後も同じ閲覧用QRを使うことを目指す。名前解決できない環境では、現地の設定用画面から現在のIPを確認する経路を設ける。Q1段階ではUSBのIP表示を予備経路として残す。
- ラベルの生成は書き込みPCの専用ツールで行い、通常URLに認証秘密を含めない。AP接続秘密を含むカード・生成物は非公開で保管する。
- 設定中だけAP＋STAで接続をテストし、IP取得成功と利用者の保存操作の後にSTAの通常ダッシュボードへ移る。家庭LANから設定用HTTPへアクセスできないようにする。
- 認証は付録Dの単一パスワード方式を継承する。自己署名HTTPSの確認は残るため、初回画面とカードで事前に案内する。
- 接続テストの状態とAPI契約、Q0〜Q3、QR-01〜QR-16の受け入れ試験は上記設計書に定義する。本文§6・§12・§15のQR／オンボーディングをこの拡張へ移す際の基準とし、品質・校正など他の未完工程は引き続き別に検証する。


## 付録F 再起動後の自動復旧の試作拡張（2026-11-24）

`experiments/c3-csi-live` に、保存設定の維持、上限60秒の接続再試行、DHCP待ちの打ち切り、起動後のSNTP成功とCSI30秒安定確認、Telegramの復旧通知を実装した。復旧機能追加時は1 MiB領域でC3が1008.6 KiB、S3が957.7 KiBだった。後続のQR実装で2 MiBへ拡張し、最新はC3が1047.1 KiB、S3が990.7 KiB。最新値は [開発状況](docs/development-status.md#サイズとリソース) に記録する。

通知は起動時の登録先に結び付け、API受理後は同じ起動中に繰り返さない。失敗は30〜300秒の間隔とTelegramのretry_afterで再試行し、宛先変更時は取り消す。停止中・準備中は未検知計時へ加算せず、再起動前の集計を引き継がない。

これは試作の起動・再接続・通知の復旧であり、本文の校正指紋・品質障害ラッチ・時刻信頼期限・未配送イベントの永続化を全件実装したことを意味しない。詳細と回帰・実機試験の範囲は [電源復帰の記録](docs/power-recovery.md) に記載する。
