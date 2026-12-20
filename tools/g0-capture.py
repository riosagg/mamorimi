#!/usr/bin/env python3
"""G0 の CSV をシリアルから受けてファイルへ書く（Windows / Linux / macOS 共通）。

シリアルの読み取りには pyserial を使う。

使い方:
    # Linux
    python tools/g0-capture.py --port /dev/ttyACM0 --minutes 35 --out g0-50pps.csv

    # macOS
    python tools/g0-capture.py --port /dev/cu.usbmodem1101 --minutes 35 --out g0-50pps.csv

    # Windows
    python tools/g0-capture.py --port COM7 --minutes 35 --out g0-50pps.csv

    # CSV には固定ヘッダーと、15 列の整数に検証できた行を保存する。
    # ヘッダー以外の '#' で始まる診断行は <出力パス>.g0.log に保存する。

pyserial が無い場合:
    python -m pip install pyserial
    # Arch / CachyOS: sudo pacman -S python-pyserial

注意:
    書き込み中はこのスクリプトを動かさない（ポートを取り合う）。
    同名の診断ログがある場合は、別の --out を指定する。
    Ctrl-C で止めても、そこまでの内容はファイルに残る。

    CSV に計測値を、診断ログに端末のメッセージを記録する。
    POSIX 環境ではどちらも 0600（所有者のみ読み書き可）で作る。
"""

from __future__ import annotations

import argparse
import datetime as dt
import os
import stat
import sys
import time
from contextlib import contextmanager
from typing import TextIO

from g0_csv import G0_CSV_HEADER, parse_measurement_row

CAPTURE_HEADER = f"# {G0_CSV_HEADER}"


def private_opener(path: str, flags: int) -> int:
    flags |= getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0)
    return os.open(path, flags, 0o600)


@contextmanager
def open_capture_outputs(out_path: str):
    with open(f"{out_path}.g0.log", "x", opener=private_opener, encoding="utf-8", newline="\n") as diagnostics, open(
        out_path, "a", opener=private_opener, encoding="utf-8", newline="\n"
    ) as output:
        target = os.fstat(output.fileno())
        if (not stat.S_ISREG(target.st_mode) or target.st_nlink > 1
                or not os.path.samestat(target, os.lstat(out_path))
                or os.path.samestat(target, os.fstat(diagnostics.fileno()))):
            raise FileExistsError("CSV にはリンクを介さない通常ファイルを指定してください。")
        if hasattr(os, "fchmod"):
            os.fchmod(output.fileno(), 0o600)
        output.truncate(0)
        output.write(CAPTURE_HEADER + "\n")
        output.flush()
        yield output, diagnostics


def write_capture_line(line: str, output: TextIO, diagnostics: TextIO) -> bool:
    """検証済みの計測行を出力し、診断行はログに送る。"""
    text = line.rstrip("\r\n")
    if text.lstrip().startswith("#"):
        if text.strip() != CAPTURE_HEADER:
            diagnostics.write(text + "\n")
            diagnostics.flush()
        return False

    values = parse_measurement_row(text)
    if values is None:
        return False
    output.write(",".join(str(value) for value in values) + "\n")
    output.flush()
    return True


def run_on_stdin(out_path: str) -> int:
    kept = 0
    with open_capture_outputs(out_path) as (output, diagnostics):
        for line in sys.stdin:
            if write_capture_line(line, output, diagnostics):
                kept += 1
    print(f"kept {kept} lines -> {out_path}")
    return 0


def run_on_port(port: str, baud: int, out_path: str, minutes: float) -> int:
    try:
        import serial  # pyserial
    except ImportError:
        print("pyserial が見つかりません。", file=sys.stderr)
        print("  python -m pip install pyserial", file=sys.stderr)
        print("  Arch / CachyOS: sudo pacman -S python-pyserial", file=sys.stderr)
        return 2

    try:
        # 収録への切り替えで計測中の基板をリセットしない。
        ser = serial.Serial(baudrate=baud, timeout=1)
        ser.dtr = False
        ser.rts = False
        ser.port = port
        ser.open()
    except serial.SerialException as e:
        print(f"ポートを開けません: {port}", file=sys.stderr)
        print(f"  {e}", file=sys.stderr)
        print("  - ポート名を確認する（Linux: ls /dev/ttyACM*）", file=sys.stderr)
        print("  - 書き込み中は他のツールがポートを使用している", file=sys.stderr)
        print("  - Linux は uucp（Arch系）/ dialout（Debian系）グループに所属しているか", file=sys.stderr)
        return 3

    deadline = time.monotonic() + minutes * 60.0
    started = time.monotonic()
    kept = 0
    total = 0
    next_report = started + 30.0

    print(f"capture: {port} @ {baud} for {minutes:g} min -> {out_path}")
    print("Ctrl-C で終了（それまでの内容は保存されます）")

    try:
        with open_capture_outputs(out_path) as (output, diagnostics):
            while time.monotonic() < deadline:
                raw = ser.readline()
                if not raw:
                    continue
                total += 1
                try:
                    line = raw.decode("utf-8", errors="replace")
                except Exception:
                    continue
                if write_capture_line(line, output, diagnostics):
                    kept += 1

                now = time.monotonic()
                if now >= next_report:
                    elapsed = now - started
                    print(f"  {elapsed/60:5.1f} min  kept={kept}  read={total}")
                    next_report = now + 30.0
    except KeyboardInterrupt:
        print("\ninterrupted")
    finally:
        ser.close()

    elapsed = time.monotonic() - started
    print(f"done: {elapsed/60:.1f} min, kept={kept} of {total} lines -> {out_path}")
    if kept == 0:
        print("警告: 有効な計測行がありません。計測の開始、ボーレート、ポートを確認してください。", file=sys.stderr)
        return 1
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="G0 の CSV をシリアルから保存する",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    ap.add_argument("--port", help="シリアルポート（例: /dev/ttyACM0, COM7）")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--out", required=True, help="保存先の CSV パス")
    ap.add_argument("--minutes", type=float, default=35.0, help="受信時間（分）。既定 35")
    ap.add_argument("--stdin", action="store_true", help="シリアルではなく標準入力から読む（動作確認用）")
    args = ap.parse_args()

    if not args.stdin and not args.port:
        ap.error("--port か --stdin のどちらかが必要です")

    try:
        if args.stdin:
            return run_on_stdin(args.out)
        print(f"start: {dt.datetime.now().isoformat(timespec='seconds')}")
        return run_on_port(args.port, args.baud, args.out, args.minutes)
    except OSError as e:
        print(f"収録先または入力を確認してください。\n{e}", file=sys.stderr)
        return 4


if __name__ == "__main__":
    sys.exit(main())
