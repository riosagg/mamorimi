# G0 実測手順（XIAO ESP32C3 / CSI・ヒープ・BOOT）

対象仕様: `Wi-Fi見守りセンサー セルフホスト版 MVP仕様書 v0.5.1` §7.1 / §15.1 / G0

本書は**実測の手順書**であり、結果を書く場所ではない。結果は `docs/g0-report.md` に記録する。

---

## 1. 準備

### 1.1 ESP-IDF の用意

ESP-IDF **v5.4.1**（`docs/idf-version.txt` に固定。別 PC と版を揃える）。G0 では `esp-radar` を使わないため v5.2 以上でも動くが、G1 以降で `esp-radar` を使うため版を揃えておく。

```powershell
# 例: C:\Espressif に導入済みの場合
C:\Espressif\frameworks\esp-idf-v5.4\export.ps1
idf.py --version
```

`idf.py` が見つからない場合は、ESP-IDF のインストーラで導入してから本手順を続ける。
**版は `docs/idf-version.txt`（v5.4.1）に揃える。**

### 1.2 機材

| 機材 | 条件 |
|---|---|
| XIAO ESP32C3 | 1台。基板リビジョンを撮影する |
| 付属アンテナ | IPEX 端子へ**無通電で**接続（仕様 §2.1 / R13） |
| USB-C ケーブル | データ通信可能なもの |
| 2.4GHz ルーター | WPA2-Personal。BSSID・チャンネルを控える |
| PC | ビルドとシリアル受信 |

### 1.3 測定用ネットワークと設定

家庭 LAN から隔離した 2.4GHz の試験用 SSID と専用 WPA2 パスワードを用意する。
認証情報は書き込み後のモニター入力に使う。
設定を再起動後も使う場合は、[G0 ファームウェアの手順](../firmware/README.md#暗号鍵の準備) に従って基板に保護済みの鍵を用意する。

初期要求レートは `G0_PING_RATE` の既定値の 50 件/s を使う。実行中は `r50` などで変更できる。
キュー長などのビルド設定を変えたい場合は `idf.py menuconfig` を使う。

トラフィックの宛先は既定ゲートウェイを自動で使う（設定不要）。

公開する記録では SSID を伏せる。

---

## 2. ビルドと書き込み

```powershell
cd firmware
idf.py set-target esp32c3
idf.py -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -p COM7 flash monitor
```

同じターゲットでの再ビルドは `idf.py build` でよい。

- ポートは `idf.py -p COMx` で指定する。XIAO は native USB（USB Serial/JTAG）なので、通常の UART ブリッジは無い。`monitor` が繋がらない場合は BOOT を押しながら RESET。
- 暗号鍵を準備した基板の初回は、[スマホの設定画面](../firmware/README.md#スマホで-wi-fi-を設定する) で試験用の Wi-Fi を設定する。未準備の検証用基板で `G0 Wi-Fi setup` が出た場合は、モニターの各プロンプトで入力する。
- `got ip` で接続を確認し、`G0 ready` を待って測定を始める。暗号化保存が済んだ基板は、次回の起動から入力を待たずに接続する。
- 保存した設定を変更する場合は `G0 console ready` の後で `w` と Enter を押す。暗号化保存が利用できず RAM で計測している場合は、基板を再起動して入力し直す。

---

## 3. 30分測定

### 3.1 開始

モニタに次が出ていることを確認する。

```
I (1220) g0.main: target bssid aa:bb:cc:dd:ee:ff ch=6
I (1234) g0.main: got ip 192.168.1.42 in 2100 ms
I (1250) g0.csi: CSI started (queue=64)
# uptime_s,rx_total,rx_valid,rx_invalid,other_ap,q_drop,...
1,50,49,1,0,0,...
```

`SNTP` の結果も確認する。`time synchronized` が出ていれば TLS 計測が正しく検証できる。

```
I (3400) g0.main: SNTP started; waiting up to 10 s
I (3600) g0.main: time synchronized
```

### 3.2 記録

Windows、Linux、macOS で `tools/g0-capture.py` を使い、**30分以上**の計測行を保存する。
ツールは 15 列がすべて整数の行を検証し、固定ヘッダー付きの CSV に書き出す。`# TLS` などの診断行は `g0-50pps.csv.g0.log` に保存する。
同名の診断ログがある場合は収録を開始する前に停止する。再収録には別の `--out` を指定する。

```bash
python tools/g0-capture.py --port /dev/ttyACM0 --minutes 35 --out g0-50pps.csv
# Windows: python tools\g0-capture.py --port COM7 --minutes 35 --out g0-50pps.csv
# macOS:   python3 tools/g0-capture.py --port /dev/cu.usbmodem1101 ...
```

ポートを開き直すと基板が再起動する場合は、同じ `idf.py monitor` 接続で `Ctrl+T`、`Ctrl+L` と押してログを収録する。元のログは `measurements/` に置き、同じツールの `--stdin` で検証済み CSV に変換する。

```bash
python tools/g0-capture.py --stdin --out g0-50pps.csv < measurements/monitor.log
```

```powershell
Get-Content measurements\monitor.log | python tools\g0-capture.py --stdin --out g0-50pps.csv
```

収録後に起動中の基板へモニターをつなぎ直すには `idf.py -p COM7 monitor --no-reset` を使う。

**注意**: 書き込み中（`idf.py flash`）はこのスクリプトを動かさない（ポートを取り合う）。

### 3.2.1 集計

集計は `tools/g0-analyze.py` で行う。

```powershell
python tools\g0-analyze.py g0-50pps.csv
python tools\g0-analyze.py g0-25pps.csv g0-50pps.csv g0-100pps.csv --compare
python tools\g0-analyze.py *.csv --md > g0-summary.md
```

出力は `docs/g0-report.md` の「2. CSI 取得レート」にそのまま対応する。平均だけでなく、`rx_valid=0` の回数と `5秒以上連続0` の回数、`other_ap`（近隣 AP 混入）を必ず見る。

### 3.3 レート比較（25 / 50 / 100）

仕様 CSI-07 のとおり、3 条件を別々に測る。`rate` コマンド（例 `r25`）で即時変更できるため、**再ビルドは不要**。ただし条件を切り替えた直後の 30 秒は集計が混ざるので、切り替え後 1 分待ってから記録を始める。

| 条件 | 記録ファイル |
|---|---|
| 25 /s | `g0-25pps.csv` |
| 50 /s | `g0-50pps.csv` |
| 100 /s | `g0-100pps.csv` |

各 10 分で比較し、最良の条件で 30 分の本測定を行う。

### 3.4 TLS とヒープ

モニタで `t` を押す。1 回の HTTPS 試行の結果が 1 行で出る。

```
# TLS host=api.telegram.org err=ESP_OK http=404 elapsed_ms=1543
  free_before=182344 free_after=156112 peak_used=41560
  min_free=139784 min_largest=110592 delta=-26232 samples=288
```

- `peak_used` が **TLS 中の最大消費**
- `min_largest` が **同時刻の最大連続空き**
- 30 分測定の**中盤と終盤**にもう一度 `t` を押し、値が悪化していないか確認する（ヒープ漏れの検出）

`http=404` は正常（`/` は Telegram の API ではない）。TLS ハンドシェイクとリクエストが通ったことだけを見る。

**時刻の確認**: 起動時のログに `time synchronized` が出ていること。`time NOT synchronized` の場合は証明書の日付検証で失敗し、`err=ESP_ERR_MBEDTLS_X509_...` のような値になる。この場合も `peak_used` は参考値になるが、**合格判定には使わない**。NTP が通るネットワークで再測定する。

### 3.5 BOOT の実測

`boot_probe` は押下時間を常時記録している。

| 操作 | 期待ログ |
|---|---|
| 2 秒押す | `BOOT released: 2013 ms -> SHORT` |
| 6 秒押す | `... -> AP_WINDOW(5-15s)` |
| 16 秒押す | `... -> FACTORY_STAGE1(>=15s)` |

**各 5 回ずつ**行い、ばらつきを記録する。特に 5 秒と 15 秒の境界で、意図しない分類が出ないかを見る。

電源投入時に押していた場合は `BOOT was held at startup for N ms` が出る。ここで**ブートローダに入ってしまう**場合は、`g0_main` が起動しない。その事実自体が G0 の重要な結果（仕様 §17 の BOOT 実装可否）になる。

### 3.6 タスクとスタック

`v` を押すと、各タスクのスタック残量が出る。**`min_free` が 1KB を切るタスクがあれば記録する**（仕様 §15.1 のタスク余裕）。

---

## 4. 合格・記録の判断

### 4.1 記録必須（仕様 §15.1）

`docs/g0-report.md` に次を書く。

1. 基板型番・リビジョン・アンテナ接続の写真
2. ルーター型番、SSID 構成、BSSID、チャンネル、距離、障害物
3. CSI 受信総数・有効数/秒、不正率、欠測連続長の分布
4. 25 / 50 / 100 の比較結果
5. ヒープのピーク、最大連続空き、TLS 時消費
6. BOOT 5 秒 / 15 秒の実測ばらつき
7. LAN GET・Telegram 送信・`getUpdates` の CSI への影響（G2 以降で追記）

### 4.2 G0 通過の条件

| 項目 | 条件 |
|---|---|
| CSI | **30 分連続**で有効 CSI が取れる |
| レート | 有効 CSI/s が測定でき、要求レートと区別して記録できる |
| ヒープ | TLS 後も空きが確保でき、`min_largest` が TCP/TLS に必要な量を上回る |
| BOOT | 5 秒と 15 秒が実機で区別できる（不能なら不能と記録） |

**満たせない場合は、満たせないと記録する。** 数値を丸めたり、PIR を足して合格扱いにしない（仕様 §15 / §18）。

### 4.3 30分測定で見るべきこと

- `rx_valid` が 0 の秒が連続していないか（＝CSI が止まっていないか）
- `max_gap_ms` が大きい秒が散発していないか（＝欠測の分布）
- `q_drop` が増えていないか（＝キュー長が足りているか）
- `min_free` が時間とともに下がり続けていないか（＝漏れ）

---

## 5. 既知の制約

- 本ファームは **CSI の保存をしない**。レートと品質だけを測る。
- `rate` コマンドは表示のみ。実レートの変更は再ビルド＋再起動で行う。
- このファームは G0 の数値を取るためだけのもの。
- TLS 計測は **証明書検証を有効**にしている（CA バンドル・`api.telegram.org` のホスト名・日付。`firmware/main/g0_tls.c`）。そのため起動時に SNTP で時刻を合わせる。同期に失敗すると `t` の結果は証明書エラーになるが、`peak_used` のメモリ値は有効。
- `rate` コマンドは即時反映。再ビルド不要。
