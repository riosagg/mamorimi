# G0 実行前チェック（Windows / PowerShell）
#
# 目的: ESP-IDF とシリアルポートの状態を確認し、次に何をすればよいかを示す。
# 使い方: powershell -ExecutionPolicy Bypass -File tools\g0-preflight.ps1

$ErrorActionPreference = 'SilentlyContinue'

# 出力を UTF-8 に固定（コンソールの既定コードページによる文字化けを防ぐ）
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

function Write-Item($label, $value, $ok) {
    $mark = if ($ok) { '[OK]  ' } else { '[NG]  ' }
    Write-Host ("{0}{1,-22} {2}" -f $mark, $label, $value)
}

Write-Host ""
Write-Host "=== G0 preflight ==="
Write-Host ""

# 1. ESP-IDF
$idfPath = $env:IDF_PATH
Write-Item "IDF_PATH" $(if ($idfPath) { $idfPath } else { "(未設定)" }) ([bool]$idfPath)

$idfPy = Get-Command idf.py -ErrorAction SilentlyContinue
Write-Item "idf.py" $(if ($idfPy) { $idfPy.Source } else { "(PATH に無い)" }) ([bool]$idfPy)

$idfVersion = if ($idfPath -and (Test-Path "$idfPath\version.txt")) { Get-Content "$idfPath\version.txt" -Raw } else { "" }
if ($idfVersion) {
    Write-Item "IDF version" $idfVersion.Trim() $true
}

# 2. ツールチェーン
$gcc = Get-Command riscv32-esp-elf-gcc -ErrorAction SilentlyContinue
Write-Item "riscv32 gcc" $(if ($gcc) { $gcc.Source } else { "(未導入)" }) ([bool]$gcc)

# 3. Python
$py = Get-Command python -ErrorAction SilentlyContinue
Write-Item "python" $(if ($py) { $py.Source } else { "(未導入)" }) ([bool]$py)

# 4. シリアルポート（Bluetooth の仮想COMは除外する）
$ports = Get-CimInstance Win32_PnPEntity |
    Where-Object { $_.Name -match '\(COM\d+\)' -and $_.Name -notmatch 'Bluetooth' } |
    ForEach-Object { if ($_.Name -match '\((COM\d+)\)') { $matches[1] } }

if ($ports -and $ports.Count -gt 0) {
    Write-Item "serial ports" ($ports -join ", ") $true
} else {
    Write-Item "serial ports" "(見つからない。USB-C ケーブルとドライバを確認)" $false
}

# 5. ソース
$root = Split-Path $PSScriptRoot -Parent
$main = Join-Path $root "firmware\main"
Write-Item "firmware/main" $main (Test-Path $main)

Write-Host ""
if (-not $idfPy) {
    Write-Host "次にすること:"
    Write-Host "  ESP-IDF を導入する（v5.4 以上を推奨）"
    Write-Host "    方法A: Espressif 公式インストーラ"
    Write-Host "           https://dl.espressif.com/dl/esp-idf/"
    Write-Host "    方法B: git で取得し install.ps1 を実行"
    Write-Host "           git clone -b v5.4.1 --recursive https://github.com/espressif/esp-idf.git C:\esp\esp-idf"
    Write-Host "           C:\esp\esp-idf\install.ps1 esp32c3"
    Write-Host "           C:\esp\esp-idf\export.ps1"
    Write-Host ""
    Write-Host "  導入後、新しいシェルでこのスクリプトを再実行する。"
} elseif (-not $ports -or $ports.Count -eq 0) {
    Write-Host "次にすること:"
    Write-Host "  XIAO ESP32C3 を USB-C で接続し、COM ポートが見えることを確認する。"
    Write-Host "  （データ通信可能なケーブルを使う。充電専用ケーブルでは認識しない）"
} else {
    Write-Host "次にすること:"
    Write-Host "  cd firmware"
    Write-Host "  idf.py set-target esp32c3"
    Write-Host "  idf.py -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build"
    Write-Host "  idf.py -p <COM番号> flash monitor"
    Write-Host "  暗号鍵を準備した基板の初回 Wi-Fi 設定は firmware/README.md の QR 手順を参照"
    Write-Host ""
    Write-Host "  詳しい手順: docs/g0-procedure.md"
}
Write-Host ""
