# ファームウェア（G0 計測と G2 Wi-Fi 初期設定）

対象仕様は v0.5.1 の **G0** と **G2 の Wi-Fi 初期設定**（UI-00、UI-01）。

現在のファームウェアは Wi-Fi 設定を済ませると G0 の計測を始める。

グラフとTelegramを使うダッシュボード版は[実機画像付きの利用者ガイド](../user-guide/index.html)から導入できます。

## 何を測るか

| 項目 | 仕様の根拠 |
|---|---|
| 実ルーターからの有効 CSI レート（25/50/100 件/s の比較） | §7.1 CSI-07, §15.1 |
| 欠測の連続長・不正サンプル率・キューあふれ | §7.1 CSI-03/05 |
| 最小空きヒープ・最大連続空きブロック・TLS 時消費 | §10.1, §15.1 |
| タスクのスタック余裕 | §15.1 |
| BOOT(GPIO9) の 5 秒 / 15 秒の識別可否 | §6.5, §15.1, §18 |

## 構成

```
firmware/
├── CMakeLists.txt
├── partitions.csv           # 4MB / OTA なし / Wi-Fi 設定専用 NVS
├── sdkconfig.defaults       # C3, CSI 有効, TLS 時刻, 省電力なし
└── main/
    ├── CMakeLists.txt
    ├── Kconfig.projbuild    # レート / キュー長 / TLS 計測設定
    ├── g0.h
    ├── g0_main.c            # 起動・STA 接続・タスク起動
    ├── csi_probe.c          # CSI 取得と 1 秒集計
    ├── traffic.c            # ゲートウェイへの UDP（CSI を発生させる）
    ├── boot_probe.c         # BOOT 押下時間の分類
    ├── g0_heap.c            # ヒープ最小値の追跡
    ├── g0_tls.c             # TLS ハンドシェイク 1 回の計測
    ├── g0_report.c          # 1 秒 1 行の CSV
    ├── g0_wifi_store.c      # Wi-Fi 設定の暗号化保存と復元
    ├── g2_wifi_setup.c      # 設定用 Wi-Fi と家庭 Wi-Fi の接続試験
    ├── g2_setup_http.c      # 初回設定の画面と認証
    ├── g2_setup.{html,css,js}
    └── g0_console.c         # 計測の対話コマンド
```

必要な ESP-IDF: **v5.4.1**（`../docs/idf-version.txt` に固定。変更時は全 PC で揃える）

## ビルド

```powershell
cd firmware
idf.py set-target esp32c3
idf.py -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -p COM7 flash monitor
```

同じターゲットでの再ビルドは `idf.py build` でよい。
旧版から更新するときは `idf.py flash` でパーティションテーブルも書き込む。

### 暗号鍵の準備

永続保存には、基板の eFuse に読み出し・書き込み保護済みの `HMAC_UP` 鍵が必要。準備は基板ごとに一度行う。
ファームウェアは、その鍵から ESP-IDF の NVS 暗号鍵を導出し、設定を `wifi_cfg` パーティションに保存する。
標準のスロットは `BLOCK_KEY0`。指定したスロットに HMAC_UP 鍵がなく、別のスロットに保護済みの HMAC_UP 鍵が一つだけあれば、その鍵を使う。開発用にスロットを明示する場合は `idf.py menuconfig` の `G0 measurement` で `G0_WIFI_NVS_HMAC_KEY_ID` を合わせる。
保存済みの設定を復元するには、再書き込み後も同じ基板と鍵スロットを使う。

未設定の検証用基板に鍵を用意する場合は、`idf.py -p PORT efuse-summary` でスロットが未使用であることを確認し、基板ごとに新しい 32 バイトの乱数鍵ファイルを用意する。鍵ファイルはリポジトリ外で管理する。
**eFuse の書き込みは不可逆。対象基板とスロットを確認し、所有者が今回の書き込みを承認した場合にだけ次のコマンドを実行する。**

```text
idf.py -p PORT efuse-burn-key BLOCK_KEY0 HMAC_KEY_FILE HMAC_UP
```

`PORT` と `HMAC_KEY_FILE` を実際のポートと鍵ファイルのパスに置き換える。別スロットを選んだ場合は `BLOCK_KEY0` をそのスロットに置き換える。
実行時のファームウェアは既存の保護済み鍵だけを使う。暗号化領域を開けない場合はログを出し、その起動中だけ RAM で計測できる。

### スマホで Wi-Fi を設定する

利用者は自分で用意した基板に [PC の書き込みサイト](../installer/README.md) からファームウェアを書き込む。書き込み完了時に、その基板用の QR と管理コードを PC で確認できる。
開発中の実機確認では、対象基板にファームウェアを書き込み、[暗号鍵](#暗号鍵の準備)を用意する。基板の eFuse に設定したものと同じ 32 バイトの鍵ファイルを使い、QR と管理コードを含む HTML を生成できる。
リポジトリのルートで実行する。鍵ファイルにはリポジトリ外の非公開パスを指定する。ラベルの出力先にはリポジトリ内の `secrets/`、またはリポジトリ外の非公開フォルダを指定する。ラベル生成には `qrencode` が必要。

```bash
mkdir -p -m 700 secrets
python3 tools/g2-setup-label.py --key-file /path/to/device-hmac.key --out secrets/setup-label.html
```

生成した HTML を PC のブラウザーで開くと、スマホで QR を読み取れる。印刷する場合は、設定用 Wi-Fi の QR と管理コードが別のページに出る。
ラベルにも機器固有の接続情報が入るため、生成したファイルと印刷物は非公開で扱う。

1. 本体に電源を入れ、スマホでラベルの **「本体の Wi-Fi につなぐ」** QR を読み取る。スマホに「インターネット接続なし」と表示された場合も、設定中は本体の Wi-Fi に接続したままにする。
2. **「設定画面を開く」** QR を読んでブラウザーを開く。アドレスで開く場合は `http://192.168.4.1/` を入力する。PC の画面に表示された機器別の管理コードを入力する。
3. 自宅の 2.4 GHz Wi-Fi の名前と WPA2 パスワードを入力して **「接続する」** を押す。試験中にスマホが切り替わった場合は、本体の設定用 Wi-Fi に戻す。
4. **「接続できました」** が表示されたら、スマホを自宅の Wi-Fi に戻す。本体は約 45 秒後までに設定用 Wi-Fi を閉じ、保存した設定で自宅の Wi-Fi に接続する。電源を入れ直した後も自動で接続する。

接続試験で IP アドレスを取得し、暗号化 NVS に保存できた時点で手順 4 の画面を表示する。接続に失敗した場合は設定画面で再入力できる。
設定用 Wi-Fi は無操作 15 分、公開から最大 30 分で閉じる。初回設定の途中で閉じたら、電源を入れた状態で BOOT を約 5 秒押して離すと開き直せる。

### G0 計測用のシリアル入力

暗号化領域が使えない検証用基板では `G0 Wi-Fi setup` が表示される。試験用の SSID と WPA2 パスワードを入力すると、その起動中だけ RAM で計測できる。
モニターには入力した文字が表示されない。SSID は 1～32 バイト、WPA2 パスフレーズは 8～63 バイト（または 64 桁の 16 進 PSK）。
保存済みの設定を計測用に変更するには、`G0 console ready` の後で `w` と Enter を押す。新しい値を保存できた時点で基板が再起動する。

起動中の基板にモニターだけ再接続する場合は `idf.py -p COM7 monitor --no-reset` を使う。

### 計測設定（`idf.py menuconfig`）

| キー | 意味 | 例 |
|---|---|---|
| `G0_PING_RATE` | 初期の要求レート（実行中は `rN` で変更） | `50` |
| `G0_CSI_QUEUE_LEN` | キュー長（あふれの実測用） | `64` |
| `G0_TLS_HOST` / `G0_TLS_PATH` | TLS 計測の送信先 | `api.telegram.org` / `/` |
| `G0_SAMPLE_PERIOD_MS` | ヒープのサンプリング周期 | `5` |
| `G0_WIFI_NVS_HMAC_KEY_ID` | 暗号化 Wi-Fi 設定に使う eFuse の鍵スロット | `0` |

通常は `sdkconfig.defaults` の既定値を使い、キュー長などを変えたいときに `idf.py menuconfig` を使う。

トラフィックの宛先は**既定ゲートウェイを自動で使う**（設定項目はない）。

## 出力

### CSV（1 行/秒）

```
# uptime_s,rx_total,rx_valid,rx_invalid,other_ap,q_drop,len_avg,rssi_avg,max_gap_ms,free_heap,min_free,largest_block,min_largest,boot_presses,boot_max_ms
1,50,49,1,0,0,128,-45,3,182344,182344,110592,110592,0,0
2,51,50,0,1,0,128,-46,2,182320,182320,110592,110592,0,0
```

| 列 | 意味 | 見るポイント |
|---|---|---|
| `rx_total` | 1 秒に受信した CSI の総数 | 有効数との比を確認 |
| `rx_valid` | 接続先 AP から受信し、`first_word_invalid=false` の数 | 0 が続いたら欠測 |
| `other_ap` | 接続先の確定中に、別の送信元から受信した件数 | 近隣 AP の混入率（§7.3） |
| `q_drop` | キューあふれ | 増えるならキュー長不足 |
| `max_gap_ms` | 1 秒内の最大受信間隔 | 大きい値が散発するか |
| `min_free` | 起動からの最小空きヒープ | 単調減少なら漏れ |
| `min_largest` | 起動からの最小最大連続空き | TLS 前後で比較 |

接続先 AP が未確定の間に受けた CSI は `rx_total` だけに計上する。

### TLS 計測（`t`）

```
# TLS host=api.telegram.org err=ESP_OK http=404 elapsed_ms=1543
  free_before=182344 free_after=156112 peak_used=41560
  min_free=139784 min_largest=110592 delta=-26232 samples=288
```

### BOOT（常時記録）

```
I g0.boot: BOOT released: 2013 ms -> SHORT
I g0.boot: BOOT released: 6011 ms -> AP_WINDOW(5-15s)
I g0.boot: BOOT released: 16022 ms -> FACTORY_STAGE1(>=15s)
```

## コマンド

| キー | 動作 |
|---|---|
| `h` | ヘルプ |
| `s` | 状態（BSSID・チャンネル・RSSI・ヒープ・BOOT） |
| `rN` | 要求レートを N/s へ即時変更 |
| `c` | CSI 取得の ON/OFF |
| `p` | CSV 出力の ON/OFF |
| `t` | TLS ハンドシェイク 1 回の計測 |
| `m` | ヒープ最小値の計測開始／終了 |
| `v` | タスクとスタック余裕 |
| `i` | G0 の要約（記録用） |
| `w` | Wi-Fi 設定を暗号化保存して再起動 |

## 実測手順

`../docs/g0-procedure.md` を参照。結果は `../docs/g0-report.md` に書く。

## 既知の制約

- **CSI は保存しない。** レート・品質・欠測だけを測る。
- **TLS は証明書検証を有効にして測る**（CA バンドル・ホスト名・日付）。
  そのため **SNTP で時刻を合わせてから** `t` を押す。起動時に 10 秒待つが、
  同期に失敗しても測定は続行し、警告だけ出す（未同期の場合 `err` が証明書エラーになる）。
- トラフィックは既定ゲートウェイへの UDP:9。ICMP に応答しないルーターでも、
  ビーコン等で CSI は取れる。レートの差を実測値として記録する。
- 本ファームは本番仕様の実装ではない。

## G0 の判定

| 項目 | 通過条件 |
|---|---|
| CSI | 30 分連続で有効 CSI |
| レート | 要求レートと有効レートを区別して記録 |
| ヒープ | TLS 後も必要量を確保（`min_largest` が TLS に足る） |
| BOOT | 5 秒 / 15 秒が実機で区別できる（不能なら不能と記録） |

満たせない場合は**満たせないと記録する**。PIR を足して合格扱いにしない（仕様 §15 / §18）。
