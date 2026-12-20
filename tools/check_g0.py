#!/usr/bin/env python3
"""G0 ファームの静的チェック（コンパイラが無い環境用）。

確認すること:
  1. 括弧 { } ( ) [ ] の対応（文字列・コメント除去後）
  2. ヘッダで宣言された関数に定義があるか
  3. 主要な API 使用の有無

ESP-IDF がある環境ではこれを使わず `idf.py build` を実行すること。
"""

from __future__ import annotations

import glob
import os
import re
import sys

MAIN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "firmware", "main")


def strip_code(src: str) -> str:
    # 文字列・文字リテラルを先に潰す（"https://" の // をコメントと誤認しないため）
    src = re.sub(r'"(\\.|[^"\\\n])*"', '""', src)
    src = re.sub(r"'(\\.|[^'\\\n])*'", "''", src)
    src = re.sub(r"//[^\n]*", "", src)
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    return src


def check_brackets(files: list[str]) -> list[str]:
    problems = []
    for f in files:
        s = strip_code(open(f, encoding="utf-8").read())
        for op, cl in (("{", "}"), ("(", ")"), ("[", "]")):
            n_open, n_close = s.count(op), s.count(cl)
            if n_open != n_close:
                problems.append(f"{os.path.basename(f)}: {op}{cl} の数が不一致 ({n_open} vs {n_close})")
    return problems


DECL_RE = re.compile(
    r"^\s*(?:extern\s+)?(?:const\s+)?[A-Za-z_][\w \t\*]*?\b(\w+)\s*\([^;{)]*\)\s*;",
    re.M,
)


def check_definitions(main_dir: str) -> list[str]:
    decl: set[str] = set()
    for f in glob.glob(os.path.join(main_dir, "*.h")):
        decl.update(DECL_RE.findall(open(f, encoding="utf-8").read()))

    body = "".join(open(f, encoding="utf-8").read() for f in glob.glob(os.path.join(main_dir, "*.c")))

    skip = {"if", "for", "while", "switch", "return", "sizeof", "ESP_ERROR_CHECK"}
    missing = []
    for name in sorted(decl - skip):
        if not re.search(r"\b" + re.escape(name) + r"\s*\([^;]*\)\s*\{", body):
            missing.append(name)
    return missing


def check_required_symbols(main_dir: str) -> list[str]:
    body = "".join(open(f, encoding="utf-8").read() for f in glob.glob(os.path.join(main_dir, "*.c")))
    required = [
        "esp_wifi_set_csi_rx_cb",
        "esp_wifi_set_csi_config",
        "esp_wifi_set_csi(true)",
        "esp_timer_get_time",
        "heap_caps_get_largest_free_block",
        "uxTaskGetSystemState",
    ]
    return [r for r in required if r not in body]


def main() -> int:
    files = sorted(glob.glob(os.path.join(MAIN, "*.c"))) + sorted(glob.glob(os.path.join(MAIN, "*.h")))
    if not files:
        print(f"ソースが見つかりません: {MAIN}")
        return 2

    print("== ファイル ==")
    for f in files:
        n = sum(1 for _ in open(f, encoding="utf-8"))
        print(f"  {os.path.basename(f):20s} {n:4d} 行")
    print()

    problems = check_brackets(files)
    print("== 括弧の不整合 ==")
    print("\n".join("  " + p for p in problems) if problems else "  なし")
    print()

    missing = check_definitions(MAIN)
    print("== 宣言はあるが定義が見当たらない関数 ==")
    print("\n".join("  " + m for m in missing) if missing else "  なし")
    print()

    absent = check_required_symbols(MAIN)
    print("== 必須 API の使用 ==")
    print("\n".join("  未使用: " + a for a in absent) if absent else "  すべて使用")

    return 1 if (problems or missing or absent) else 0


if __name__ == "__main__":
    sys.exit(main())
