#!/usr/bin/env bash
# G0 実行前チェック（Linux / macOS / WSL）
#
# 使い方:
#   bash tools/g0-preflight.sh
#
# 目的: ESP-IDF・ツールチェーン・シリアルポートの状態を確認し、
#       次に何をすればよいかを表示する。

set -uo pipefail

ok=0
ng=0

item() {
    # $1: ラベル  $2: 値  $3: 0=OK 1=NG
    if [ "$3" -eq 0 ]; then
        printf '[OK]  %-22s %s\n' "$1" "$2"
        ok=$((ok + 1))
    else
        printf '[NG]  %-22s %s\n' "$1" "$2"
        ng=$((ng + 1))
    fi
}

echo
echo "=== G0 preflight (Linux / macOS) ==="
echo

# 1. OS
os_name="unknown"
case "$(uname -s)" in
    Linux)
        if grep -qi microsoft /proc/version 2>/dev/null; then
            os_name="WSL2 ($(uname -r))"
        else
            os_name="Linux ($(. /etc/os-release 2>/dev/null && echo "${PRETTY_NAME:-unknown}"))"
        fi
        ;;
    Darwin) os_name="macOS ($(sw_vers -productVersion 2>/dev/null))" ;;
esac
item "OS" "$os_name" 0

# 2. ESP-IDF
if [ -n "${IDF_PATH:-}" ] && [ -d "${IDF_PATH}" ]; then
    item "IDF_PATH" "$IDF_PATH" 0
else
    item "IDF_PATH" "(未設定。export.sh を実行していない)" 1
fi

if command -v idf.py >/dev/null 2>&1; then
    item "idf.py" "$(command -v idf.py)" 0
else
    item "idf.py" "(PATH に無い)" 1
fi

if [ -n "${IDF_PATH:-}" ] && [ -f "$IDF_PATH/version.txt" ]; then
    item "IDF version" "$(tr -d '\n' < "$IDF_PATH/version.txt")" 0
fi

# 3. ツールチェーン
if command -v riscv32-esp-elf-gcc >/dev/null 2>&1; then
    item "riscv32 gcc" "$(command -v riscv32-esp-elf-gcc)" 0
else
    item "riscv32 gcc" "(未導入。install.sh esp32c3)" 1
fi

for t in cmake ninja; do
    if command -v "$t" >/dev/null 2>&1; then
        item "$t" "$(command -v "$t")" 0
    else
        item "$t" "(未導入)" 1
    fi
done

# 4. Python
py=""
if command -v python3 >/dev/null 2>&1; then
    py=python3
elif command -v python >/dev/null 2>&1; then
    py=python
fi

if [ -n "$py" ]; then
    pyver="$($py -c 'import sys;print("%d.%d"%sys.version_info[:2])' 2>/dev/null)"
    item "$py" "$(command -v $py) ($pyver)" 0
    case "$pyver" in
        3.8|3.9|3.1[0-9]) ;;
        *) item "python version" "ESP-IDF v5.5 での推奨は 3.10〜3.13。$pyver は避ける" 1 ;;
    esac
else
    item "python3" "(未導入)" 1
fi

if [ -n "$py" ] && $py -c 'import serial' >/dev/null 2>&1; then
    item "pyserial" "$($py -c 'import serial;print(serial.__version__)' 2>/dev/null)" 0
else
    item "pyserial" "(未導入。tools/g0-capture.py に必要)" 1
fi

# 5. シリアルポート
ports=""
for p in /dev/ttyACM* /dev/ttyUSB* /dev/cu.usbmodem* /dev/cu.usbserial*; do
    [ -e "$p" ] && ports="$ports $p"
done

if [ -n "$ports" ]; then
    item "serial ports" "$ports" 0

    if [ "$(uname -s)" = "Linux" ] && [ -e /dev/ttyACM0 ]; then
        grp="$(stat -c '%G' /dev/ttyACM0 2>/dev/null)"
        if [ -n "$grp" ] && ! id -nG | tr ' ' '\n' | grep -qx "$grp"; then
            item "port group" "/dev/ttyACM0 の所有グループ '$grp' に入っていない（sudo usermod -aG $grp \$USER → 再ログイン）" 1
        fi
    fi
else
    item "serial ports" "(見つからない)" 1
fi

# 6. WSL 固有
if grep -qi microsoft /proc/version 2>/dev/null; then
    echo
    echo "WSL2 の注意:"
    echo "  - USB は usbipd-win でアタッチが必要"
    echo "      Windows(管理者): usbipd list"
    echo "                       usbipd attach --wsl --busid <BUSID>"
    echo "  - 毎回の接続で attach をやり直す"
fi

# 7. ソース
root="$(cd "$(dirname "$0")/.." && pwd)"
if [ -d "$root/firmware/main" ]; then
    item "firmware/main" "$root/firmware/main" 0
else
    item "firmware/main" "(無い)" 1
fi

echo
if [ "$ng" -eq 0 ]; then
    echo "すべて OK。次へ:"
else
    echo "不足が $ng 件。次にすること:"
fi
echo "  Arch / CachyOS:"
echo "    sudo pacman -S --needed gcc git make flex bison gperf python cmake ninja ccache dfu-util libusb"
echo "    sudo pacman -S --needed python-pyserial"
echo "    sudo usermod -aG uucp \$USER      # 再ログインが必要"
echo
echo "  ESP-IDF v5.5.7 の導入と有効化は docs/linux-setup.md の 2.3 を参照（fish 対応）"
echo
echo "  その後:"
echo "    cd firmware"
echo "    idf.py -DIDF_TARGET=esp32c3 -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build"
echo "    idf.py -p /dev/ttyACM0 flash monitor"
echo "    暗号鍵を準備した基板の初回 Wi-Fi 設定は firmware/README.md の QR 手順を参照"
echo
echo "  詳しくは docs/linux-setup.md、docs/g0-procedure.md、docs/collaboration.md"
echo

exit 0
