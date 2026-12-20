# 実測データの置き場所（生データはコミットしない）

家庭の SSID・BSSID・配置を含むことがあるため、**生の CSV と診断ログは Git にコミットしない**。
集計結果だけを `docs/g0-report.md` に書いてコミットする。

## ディレクトリ規則

```
measurements/
├── README.md                      ← これだけコミット
├── 2026-11-22_pc-a_50pps/
│   ├── g0-50pps.csv               ← 除外
│   ├── g0-50pps.csv.g0.log        ← 診断ログ、除外
│   └── run.md                     ← 除外（SSID/BSSID を含み得る）
└── 2026-11-23_pc-b_25pps/
    ├── g0-25pps.csv
    └── run.md
```

- ディレクトリ名: `YYYY-MM-DD_担当PC_条件`
- 1 回の測定に 1 ディレクトリ
- `run.md` には次を書く
  - 測定日時、実施者、ファームのビルド（`__DATE__ __TIME__`）
  - ルーター型番、BSSID（**先頭 2 オクテットのみ**）、チャンネル
  - 距離・障害物・設置位置
  - 要求レート

## 集計結果の残し方

```powershell
python tools\g0-analyze.py measurements\2026-11-22_pc-a_50pps\g0-50pps.csv --md
```

この出力を `docs/g0-report.md` の該当表へ貼る。**生 CSV の数値ではなく、集計結果をリポジトリに残す**。

## 共有方法

生 CSV を他 PC で見たい場合は、Git ではなく次のいずれかを使う。

- USB メモリ / 外付け SSD
- OneDrive / Google Drive 等の共有フォルダ（家庭内のみに限定）
- 同一 LAN 内のファイル共有

**公開リポジトリには絶対に置かない。** プライベートリポジトリでも、生データは置かない方針とする（メンバー追加時に漏れるため）。
