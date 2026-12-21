# 並行開発の手順（2 台以上で進める場合）

実機（XIAO ESP32C3 + 測定用ルーター）は**1 セットを共有する**。共有を前提に、
「コードは全員が並行」「実機は 1 人ずつ」で回す。

---

## 1. 参加者が最初にやること

開発チームで共有しているリポジトリのURLを指定して取得します。

```bash
git clone '<開発用リポジトリのURL>' mamorimi
cd mamorimi
```

環境の確認は OS でコマンドが違う。

| OS | コマンド |
|---|---|
| Windows | `powershell -ExecutionPolicy Bypass -File tools\g0-preflight.ps1` |
| Linux / macOS / WSL | `bash tools/g0-preflight.sh` |

OS 別の導入手順は **`docs/linux-setup.md`**（Arch/CachyOS、Ubuntu、macOS、WSL2）。

ESP-IDF は **v5.5.7** に固定（`docs/idf-version.txt`）。全 PC で揃える。

現在のダッシュボード試作は `experiments/c3-csi-live/`。下のG0とは別のファームなので、試作は [専用README](../experiments/c3-csi-live/README.md) のターゲット別ビルド手順を使う。実装済みと残作業は [開発状況](development-status.md)、S3の測定結果は [試験レポート](esp32s3-csi-trial.md) で共有する。

作業を始める前に、統合済みの `main` を取得します。

```bash
git fetch origin
git switch main
git pull --ff-only
```

共有中の別ブランチで作業するときは、そのブランチ名を使います。作業中の変更を先に保存してから切り替えます。Wi-Fiなどのローカル設定とNVSの保存値は各PC・各基板で管理します。

### ビルド

```bash
cd firmware
idf.py set-target esp32c3
idf.py -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
```

同じターゲットでの再ビルドは `idf.py build` でよい。
暗号鍵を用意した共有基板の初回は [スマホの設定画面](../firmware/README.md#スマホで-wi-fi-を設定する) で試験用 Wi-Fi を設定する。次回からは保存済みの設定で起動する。
計測手順は [G0 実測手順](g0-procedure.md) を参照。

---

## 2. 役割の分け方

| 役割 | やること | 主に触る |
|---|---|---|
| 実機担当 | 書き込み・測定・結果記録 | `measurements/`、`docs/g0-report.md`、`docs/g0-log.md` |
| 解析担当 | 集計、判定基準の検討、仕様の改訂 | `tools/`、仕様書、`docs/` |
| 実装担当 | G1 以降の実装 | `firmware/`（G0 の計測コードには触らない） |

**同じファイルを 2 人が同時に編集しない。** 特に `docs/g0-report.md` は実機担当の専有にする。

---

## 3. 実機の排他

開発用リポジトリで実機を共有するときは、測定を始める前に `docs/g0-log.md` へ 1 行追記する。

```markdown
| YYYY-MM-DD HH:MM | PC-A | 50pps 30分 | running | |
```

終わったら同じ行を更新する。

```markdown
| YYYY-MM-DD HH:MM | PC-A | 50pps 30分 | done | valid=48.9/s, q_drop=0 |
```

- `running` の行がある間は、**書き込みもシリアル接続もしない**。
- ビルドだけなら実機は不要なので、待たずに進めてよい。
- このファイルは**追記専用**。過去の行を書き換えない（競合を小さくするため）。

---

## 4. ブランチ

```
main                     常にビルドが通る。直接 push しない
├── feat/g1-detector     G1 の検出器
├── feat/g2-web          設定画面
├── docs/spec-v0.5.2     仕様の改訂
└── measure/g0            測定条件の調整（成果は main へ）
```

- ブランチは**数日で閉じる**。
- `main` へのマージは PR 経由。CI（`.github/workflows/build.yml`）が通ることを条件にする。
- 仕様を変える PR は、**仕様書と試験 ID を同時に更新**する（v0.5.1 §17.1）。

### コミットメッセージ

```
firmware: G0 のキュー長を 64 -> 128 に変更

- 50pps で q_drop が 12/30分 発生したため
- 影響: MEM-01（キューの余裕）

Refs: docs/g0-report.md#2-2
```

**「なぜ変えたか」と「どの測定に基づくか」を書く。** 数値は根拠とセットで残す。

---

## 5. 衝突しやすいファイル

| ファイル | 対策 |
|---|---|
| `docs/g0-report.md` | 実機担当のみ編集。他は PR でコメント |
| `docs/g0-log.md` | 追記のみ。編集前に `git pull --rebase` |
| 仕様書 | 1 人が専有。改訂は PR でまとめて |
| `tools/g0-analyze.py` | 出力形式を変えるときは、先に使う側へ連絡 |

`docs/g0-log.md` を同時編集して競合したら、**両方の行を残して**時刻順に並べ替える。

---

## 6. CI で守ること

`.github/workflows/build.yml` が次を行う。

1. `python3 tools/check_g0.py`（括弧・宣言の整合）
2. `idf.py build`（ESP-IDF v5.5.7 / esp32c3）
3. バイナリサイズの表示と artifact の保存

**実機を持たない PC でも「壊していない」ことが分かる**状態を保つ。
これが並行開発の生命線なので、CI を赤のまま放置しない。

---

## 7. 測定データの共有

生 CSV は Git にコミットしない（家庭の SSID・BSSID を含むため）。
詳細は `measurements/README.md` を参照。

- 集計結果は `docs/g0-report.md` に貼ってコミット
- 生データは USB / 共有フォルダで受け渡し
- プライベートリポジトリでも生データは置かない

---

## 8. よくある詰まり

| 症状 | 原因 | 対応 |
|---|---|---|
| `idf.py` が見つからない | ESP-IDF を有効化していない | Windows: `export.ps1` / Linux・macOS: `. ~/esp/esp-idf/export.sh` |
| COM ポートが出ない | XIAO は native USB。ファームが USB を壊すと消える | BOOT を押しながら RESET。§`g0-procedure.md` |
| `Wi-Fi setup available on device AP` | スマホの初回設定待ち | 本体の QR を読み取って設定 |
| `G0 Wi-Fi setup` で待機 | 暗号化領域が使えず RAM 計測用の入力を待機 | モニターで試験用 SSID と WPA2 パスワードを順に入力 |
| 測定値が他 PC と違う | ファームのビルドが違う | 起動ログの `build=...` を記録して照合 |
| `check_g0.py` が落ちる | 括弧か宣言の不整合 | 出力のファイル名を見て直す |
