# 開発用のCSI・DNS診断

Wi-Fi接続中に計測が途切れたとき、CSIが届いた段階、選別された段階、判定結果を公開した時刻を分けて調べる。C3・S3ともに [`sdkconfig.dev-metrics` を使うビルド](../experiments/c3-csi-live/README.md#開発用のcpu使用率とチップ内部温度)が対象。配布版では無効。検知条件、通知、ダッシュボード、Telegram、本体の12時間ログは従来どおり。

## PCで記録する

1. 開発版で計測中の本体をUSBで接続する。シリアルモニターや別の記録プログラムと同じポートを共有しない。
2. pyserial を使えるPython環境で、リポジトリのルートから実行する。保存先には新しいディレクトリを指定する。

   ```sh
   python3 tools/csi_capture.py --port /dev/ttyACM0 --out measurements/c3-csi-run1 --minutes 720
   ```

3. 指定時間の経過、Ctrl+C、または保存先に `stop` という空ファイルを作ると終了する。途中までのデータも残る。記録中のCSVを上書きしない。

毎秒およそ1回、115200 baud で `perf`、`csi-health`、`csi-diag` を順に問い合わせる。診断用の追加の無線通信は行わない。PCには数値と既知の切り替え理由のみを保存し、USBの生の出力、電波データ本体、アドレス、認証情報を保存しない。記録には時刻や活動状況が含まれるため、Gitの対象外の `measurements/` に置く。

- **perf.csv** に応答ごとの状態と累計、前回との差を残す。旧版で `csi-diag` がない場合や、直結時に `csi-health` がない場合は、取得できた項目だけを残す。
- **events.csv** に切り替え1件ごとの理由、切り替え前後の条件、判定履歴を破棄したかを残す。イベントの発生時刻は `eventMs`。PCの `timestampJST` は読み出し開始時刻なので、過去のイベントとは時差がある。

## 途切れたときに見る順番

まず `diagnosticSeq` と `deltaMs` でPCの取得が続いていたことを確認する。空欄は不明。差分の0はその区間に増加がなかったことを示す。

| 観測結果 | 次に確認すること |
|---|---|
| `csiCallbackTotalDelta` が0 | Wi-FiドライバーからCSIコールバックに届いた件数が0。DNSの送信・応答、接続の世代 `epoch` と照合する |
| コールバックは増え、`csiReceivedTotalDelta` は0 | 事前の除外、キューの満杯、古いフレーム、処理待ちを確認する |
| 選別前の件数は増え、採用数が減った | 条件不一致、信号が無効なフレーム、切り替え理由と受信区間数を調べる |
| 採用数は増え、従来の `received` や `pps` は0 | `historyReset` と `sampleAgeMs` を確認する。計測の履歴を破棄した秒や、公開が遅れた秒もある |
| `dnsPending` と `dnsOldestPendingMs` が増えた | 応答の確認待ちが長引いている。送信の延期、照合できた応答、CPU使用率と突き合わせる |

### 時刻と累計

- `uptimeMs` は `perf` の取得時、`diagnosticMs` は `csi-diag` の集計時の起動後ミリ秒。`publishedMs` は最後の計測結果に付いた時刻で、無効化した結果も含む。`sampleAgeMs` はその経過時間。未公開のときは両方とも空欄。
- `diagnosticSeq` は起動後の読み出し番号。`diagnosticWindowMs` は前回の読み出しからの時間で、初回は起動からの時間。各 `Total` は64ビットで、本体再起動まで累積する。計測のリセットやログの開始・終了、Wi-Fi再接続で消えない。
- PCは連続した読み出しで `TotalDelta` と実際の間隔 `deltaMs` を計算する。先頭、欠測をまたぐ区間、時刻や累計が戻った場合は空欄。従来の `dnsSentDelta` と `dnsRepliesDelta` は同じ接続でDNSを使用し、計測結果の `second` が連続する場合だけ計算する。こちらは計測の公開タイミングに左右される。
- `csiCallbackTotal` は事前判定前の全件。`csiRejectedTotal` はバッファ・帯域・宛先・相手の条件で除外した件数。`csiQueuedTotal` と `csiQueueDropTotal` はキューへの投入成功と失敗。`csiStaleTotal` は接続変更や古い区間などで処理せず破棄した件数。
- `csiReceivedTotal` は選別直前の件数。内訳はグループ不一致や選択待ちの `csiProfileDropTotal`、信号が無効な `csiInvalidTotal`、採用した `csiAcceptedTotal`。処理待ちや集計境界をまたぐフレームがあるので、各段階の単一区間の差だけで損失を判定しない。

### 選択の変更

`oldMode` と `newMode` は家庭のpingが0、家庭のDNSが1、直結のpingが2。`before` と `after` で始まる列はフレーム長、チャンネル、信号形式、レート、STBC、アンテナ。長さ0は未選択。`oldBins` と `newBins` はそれぞれのグループが届いた200ミリ秒区間の数。1秒で最大5区間。リセット時は途中までの情報も含む。

| `reason` | 意味 |
|---|---|
| `INITIAL` / `REACQUIRED` | 起動後の初選択／選択が解除された後の再選択。この選択自体では履歴を破棄しない |
| `SPARSE` | 現在のグループが3区間以下で、より多くの区間を満たした候補に変更 |
| `BETTER_COVERAGE` | 前回も5区間に満たず、今回4区間から5区間の候補に変更 |
| `TIMEOUT` | 選択中のグループに2秒以上一致しないため解除 |
| `WIFI_CHANGE` | 接続の世代が変化。必ずしも無線の切断を意味しない |
| `MODE_CHANGE` | ping、DNS、直結の方式が変化 |
| `STALE_HISTORY` | 計測処理の進みが履歴の保持期間を超えて遅れた |

後ろの3理由は同時に起きると縦線で連結する。`historyReset` は判定用の履歴を破棄したときに1。無反応通知の計時をリセットしたかは本体ログの `idle_reset_reason` で確認する。

1回の `csi-diag` で未読の `MAMORIMI_CSI_EVENT` を古い順に最大2件、最後に `MAMORIMI_CSI_DIAG` を1件出力する。両CSVを `diagnosticSeq` で対応付ける。16件の未読枠を超えると古い順に上書きし、`eventLostTotal` を増やす。`perf.csv` の `eventSeq` は発生済みの最新番号、`eventReadSeq` は本体が読み出した番号、`eventsReceived` はPCがその回に受け取った件数。USB経路での欠落は本体の上書き件数に含まれない。`events.csv` の `eventSeq` の飛びも確認する。

### DNS応答時間

開発用（`CONFIG_CSI_LIVE_DEV_METRICS=y`）では、応答が途切れたら、次の問い合わせまで200ミリ秒待ち、以降は400ミリ秒間隔で送信する。通常・配布ビルドの上限は3.2秒。8回連続で応答がない場合、最後の1秒の待機を含め、最初の未応答の問い合わせからpingに戻るまでの目安は開発用で3.6秒、通常・配布用で13.6秒。比較時はビルドと上限を記録する。

`sdkconfig.dev-metrics` では、lwIPのUDP受信キュー（`CONFIG_LWIP_UDP_RECVMBOX_SIZE`）をソケットごとに12件とする。通常・配布ビルドは6件。比較試験では、開発版のDNS送信間隔の上限を400ミリ秒にそろえ、キューを6件から12件に増やしたときに応答遅延時の `dnsExpiredTotalDelta` と空きヒープがどう変わるかを確認する。DNSの照合枠は両方とも8件で、失効件数だけでは受信キューのあふれを断定できない。

送信成功から、既存の計測処理が応答を読み取り照合するまでを測る。確認間隔は通常約100ミリ秒で、最初の2応答までは約200ミリ秒。処理待ちの時間も含むので、ルーター内の処理時間やネットワークだけの往復時間は分離できない。

- `dnsSentTotal` は送信成功、`dnsReplyTotal` は照合済みの応答。8件の照合枠と送信時刻を対応付け、順不同の返信を数え、重複を除く。
- `dnsLatencyCount`、`dnsLatencyAvgMs`、`dnsLatencyMaxMs` は直前の診断読み出しから今回までに確認した件数、平均、最大。ミリ秒未満は切り捨て。応答ゼロの区間では平均・最大は空欄。`dnsPending` は応答待ち件数、`dnsOldestPendingMs` は最も古い応答待ちの経過時間。
- `dnsExpiredTotal` は照合枠の上書きか応答待ち打ち切りで失効した件数。`dnsAbandonedTotal` は接続変更や送信失敗で中止した未照合分。`dnsSendErrorTotal` は送信処理の失敗回数。`dnsBackoffTotal` は未応答で送信を延期した判定回数で、1件の問い合わせで複数回増えることがある。

## 開発時の確認

`IDF_PATH` を設定し、リポジトリのルートから `bash experiments/c3-csi-live/tests/run-host.sh` を実行する。毎秒16件の受信を続けたままパケット選択を2回変更する試験、DNSの遅延・順序逆転・重複・送信失敗、履歴の上書き、USB出力からCSVへの変換を含む。

実機で比較するときは同じ場所、電源、記録間隔で変更前後のCPU使用率、空きヒープ、スタックの最低余裕、チップ内部温度、計測不能秒を比較する。USBの読み出し処理も負荷に含まれる。デバッグログをオンにした状態でダッシュボードのログイン、Telegramの通知、CSV送信が重なる場合も確認する。
