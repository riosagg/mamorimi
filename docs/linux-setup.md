# Linux / macOS / WSL での開発

Windows と同じ成果物を作る。配布版の導入・更新はPCのChromeまたはEdgeとUSBケーブルを使い、設置先の設定・計測はスマホのブラウザーで行う。[利用者ガイド](../user-guide/index.html)
ここに書くのは**開発環境の手順**だけ。

- 対象: Linux（Arch / CachyOS / Ubuntu など）、macOS、Windows 上の WSL2
- 固定する ESP-IDF: **v5.5.7**（`docs/idf-version.txt`）
- 変わるのは「ポート名」と「ツールの入れ方」だけ

---

## 1. 早見表

| 項目 | Windows | Linux | macOS |
|---|---|---|---|
| ポート | `COM7` | `/dev/ttyACM0` | `/dev/cu.usbmodem1101` |
| ESP-IDF 有効化 | `export.ps1` | `export.sh`（fish は `export.fish`） | `export.sh`（fish は `export.fish`） |
| シリアル権限 | 不要 | `uucp`（Arch系）/ `dialout`（Debian系） | 不要 |
| 環境確認 | `tools/g0-preflight.ps1` | `tools/g0-preflight.sh` | `tools/g0-preflight.sh` |
| CSV 受信 | `tools/g0-capture.py` | 同左 | 同左 |

`idf.py` のコマンドは全 OS で同じ。

> **WSL2 の環境確認だけは Windows 側から**行うと確実
> （`bash tools/wsl-check.sh`）。USB のアタッチ状況は Linux 側からは見えない。

---

## 2. CachyOS / Arch の場合

### 2.1 必要パッケージ

```bash
sudo pacman -S --needed gcc git make flex bison gperf python \
    cmake ninja ccache dfu-util libusb
```

`esptool` などは ESP-IDF 側の Python 環境に入るため、`pacman` の `esptool` は不要
（入っていても害はないが、版がずれる原因になるので使わない）。

### 2.2 シリアル権限（Arch 系は `uucp`）

```bash
sudo usermod -aG uucp "$USER"
# 反映には再ログイン（または再起動）が必要
```

確認:

```bash
id -nG            # uucp が含まれているか
ls -l /dev/ttyACM0
```

Debian/Ubuntu 系は `dialout`。

### 2.3 ESP-IDF v5.5.7

旧版を残す場合は、以下の `$HOME/esp/esp-idf` を別の空きディレクトリに読み替え、v5.5.7用に新しいビルド先を使う。既存の `sdkconfig` とビルドキャッシュは流用しない。

```bash
mkdir -p "$HOME/esp"
git clone -b v5.5.7 --recursive https://github.com/espressif/esp-idf.git "$HOME/esp/esp-idf"
cd "$HOME/esp/esp-idf"
```

CachyOS のシステム Python が 3.14 の場合は、ESP-IDF 用に Python 3.13 を使う。
`idf_tools.py` を Python 3.13 で実行すると、`~/.espressif` にツールと仮想環境が作られる。

```bash
sudo pacman -S --needed python313  # CachyOS
python3.13 tools/idf_tools.py install --targets=esp32c3,esp32s3
python3.13 tools/idf_tools.py install-python-env
```

Python 3.13 で導入した環境を、ESP-IDF を使う端末で開く。

```fish
# fish
set -gx IDF_PYTHON_ENV_PATH "$HOME/.espressif/python_env/idf5.5_py3.13_env"
source "$HOME/esp/esp-idf/export.fish"
idf.py --version
```

```bash
# Bash / Zsh
export IDF_PYTHON_ENV_PATH="$HOME/.espressif/python_env/idf5.5_py3.13_env"
. "$HOME/esp/esp-idf/export.sh"
idf.py --version
```

システム Python を使う場合は `./install.sh esp32c3,esp32s3` で導入し、シェルに合った `export.sh` または `export.fish` を読み込む。
`idf.py --version` で `ESP-IDF v5.5.7` を確認する。有効化は **ESP-IDF を使う端末を開くたびに必要**。

### 2.4 確認

```bash
cd ~/mamorimi
bash tools/g0-preflight.sh
```

書き込み前に基板を USB で接続し、`serial ports` とアクセス権限を確認する。ビルドは基板を接続する前に実行できる。

---

## 3. Ubuntu / Debian の場合

```bash
sudo apt install git wget flex bison gperf python3 python3-pip python3-venv \
    cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0
sudo usermod -aG dialout "$USER"     # 再ログイン
```

以降は CachyOS と同じ（ESP-IDF の clone と `install.sh esp32c3,esp32s3`）。

---

## 4. macOS の場合

```bash
xcode-select --install                # Command Line Tools
brew install cmake ninja dfu-util ccache
```

ESP-IDF の導入は Linux と同じ。ポートは `/dev/cu.usbmodem*` になる。

```bash
ls /dev/cu.*                          # 接続して確認
idf.py -p /dev/cu.usbmodem1101 flash monitor
```

> macOS で `idf.py monitor` を抜けるときは `Ctrl+]`。

---

## 5. WSL2 の場合

**USB を WSL へ渡す作業が必要**。ここが唯一の追加手順。

```powershell
# Windows（管理者 PowerShell）
winget install usbipd
usbipd list                                  # 303A:1001 を探す
usbipd bind --busid 1-4                      # 初回だけ
usbipd attach --wsl --busid 1-4              # 接続のたび
```

```bash
# WSL
ls /dev/ttyACM*                              # 見えるようになる
sudo usermod -aG uucp "$USER"                # ディストリ次第で dialout
```

注意点:

- **`usbipd attach` は接続のたびに必要**（WSL 再起動・USB 抜き差しで切れる）
- WSL の Python が 3.14 の場合は、ディストリビューションに合った方法で Python 3.13 を導入し、上記 2.3 の `idf_tools.py` を使う
- リポジトリは `/mnt/d/...` より **WSL 側のホームに clone した方が速い**
  （`/mnt` はファイル I/O が遅く、ビルドが伸びる）
  [共同開発の取得手順](collaboration.md#1-参加者が最初にやること)で、クローン先を `~/mamorimi` に指定します。

---

## 6. ビルドと書き込み

```bash
cd ~/mamorimi/firmware
idf.py -DIDF_TARGET=esp32c3 -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -p /dev/ttyACM0 flash monitor # ポートは環境に合わせる
```

同じターゲットでの再ビルドは `idf.py build` でよい。
暗号鍵を準備した基板では、初回に [スマホの設定画面](../firmware/README.md#スマホで-wi-fi-を設定する) で Wi-Fi を登録する。次回からは暗号化保存済みの設定で自動接続する。
検証用基板で `G0 Wi-Fi setup` が出たら、モニターで試験用 Wi-Fi を入力してその起動中だけ計測できる。

起動中の基板にモニターだけ再接続するときは `idf.py -p /dev/ttyACM0 monitor --no-reset` を使う。

---

## 7. CSV の取得

`tools/g0-capture.py` を使う（pyserial が必要）。

```bash
# Arch / CachyOS
sudo pacman -S python-pyserial

# その他
python3 -m pip install --user pyserial
```

`monitor` で起動を確認したら `Ctrl+]` で終了し、シリアルポートを空ける。

```bash
cd ~/mamorimi
mkdir -p measurements/2026-11-23_pc-linux_50pps
python3 tools/g0-capture.py \
    --port /dev/ttyACM0 \
    --minutes 35 \
    --out measurements/2026-11-23_pc-linux_50pps/g0-50pps.csv
```

固定ヘッダーと、15 列すべての整数値を検証した計測行を CSV に保存する。`# TLS` などの診断行は、出力パスに `.g0.log` を付けたファイルに保存する。
同名の診断ログがある場合は、別の `--out` を指定する。
`Ctrl-C` で止めても、そこまでの内容は残る。

集計は Windows と同じ。

```bash
python3 tools/g0-analyze.py measurements/2026-11-23_pc-linux_50pps/g0-50pps.csv --md
```

---

## 8. つまずきやすい点

| 症状 | 原因 | 対応 |
|---|---|---|
| `Permission denied: '/dev/ttyACM0'` | グループ未所属 | `sudo usermod -aG uucp $USER` → 再ログイン |
| ポートが消える | ファームが USB を再設定した | BOOT を押しながら RESET。ROM の USB で復帰 |
| `idf.py: command not found` | ESP-IDF が未導入または端末で未有効化 | 2.3 の手順で導入し、シェルに合った有効化スクリプトを読み込む |
| `install.sh` で wheel が見つからない | Python のバージョンに合う wheel がない | 2.3 の手順で Python 3.13 を使う |
| ビルドが異常に遅い（WSL） | `/mnt/d` 上でビルドしている | WSL のホームへ clone |
| `usbipd attach` 後も見えない | 前回の attach が残っている | `usbipd detach --busid <BUSID>` → 再 attach |
| `monitor` が文字化け | 端末のロケール | `export LANG=C.UTF-8` |

---

## 9. 実機の排他

実機を共有する際は、使う前に開発用リポジトリの `docs/g0-log.md` へ 1 行追記する。
詳細は `docs/collaboration.md` §3。

---

## 10. CI との関係

CI（`.github/workflows/build.yml`）は Ubuntu コンテナ上でビルドする。
**手元の OS に関係なく、同じ結果になる**ことを保証する役割。

- ローカルで通って CI が落ちる → 依存の版ずれを疑う
- CI だけ落ちる → `docs/idf-version.txt` と手元の `idf.py --version` を比較
