#!/usr/bin/env bash
# WSL 側の環境確認（Windows から: bash tools/wsl-check.sh）
echo "=== WSL ==="
uname -a || true
echo
echo "=== シリアルデバイス ==="
ls -l /dev/ttyACM* /dev/ttyUSB* 2>/dev/null || echo "なし（usbipd でアタッチが必要）"
echo
echo "=== ツール ==="
command -v idf.py || echo "idf.py: なし"
command -v python3 && python3 --version
command -v git && git --version
python3 -c "import serial, sys; print('pyserial:', serial.__version__)" 2>&1 | head -3
echo
echo "=== dialout グループ ==="
id -nG
echo
echo "=== ESP-IDF ==="
echo "IDF_PATH=${IDF_PATH:-（未設定）}"
ls -d ~/esp/esp-idf 2>/dev/null || echo "~/esp/esp-idf: なし"
