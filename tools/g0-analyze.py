#!/usr/bin/env python3
"""G0 の CSV を集計して、レポートに貼れる形で出力する。

使い方:
    python tools/g0-analyze.py g0-50pps.csv
    python tools/g0-analyze.py g0-25pps.csv g0-50pps.csv g0-100pps.csv --compare
    python tools/g0-analyze.py *.csv --md > g0-summary.md

出力ラベルは ASCII にしている。Windows のコンソールが Shift_JIS のままでも
文字化けしないようにするため（`chcp 65001` を要求しない）。

測定していない値を推測で埋めないこと。
"""

from __future__ import annotations

import argparse
import csv
import io
import statistics
import sys
from dataclasses import dataclass, field

from g0_csv import G0_CSV_HEADER

# 表示名: (CSV の列名, 表示ラベル, 書式)
FIELDS = [
    ("seconds", "seconds", "n"),
    ("rx_total_mean", "rx_total mean", ".1f"),
    ("rx_valid_mean", "rx_valid mean", ".1f"),
    ("rx_valid_median", "rx_valid median", ".0f"),
    ("rx_valid_min", "rx_valid min", "n"),
    ("rx_valid_max", "rx_valid max", "n"),
    ("other_ap_sum", "other_ap total", "n"),
    ("other_ap_ratio", "other_ap ratio %", ".2f"),
    ("q_drop_sum", "q_drop total", "n"),
    ("max_gap_median", "max_gap median ms", ".0f"),
    ("max_gap_max", "max_gap max ms", "n"),
    ("zero_seconds", "rx_valid=0 count", "n"),
    ("long_gaps", "rx_valid=0 >=5s count", "n"),
    ("min_free_last", "min_free last", "n"),
]


@dataclass
class Series:
    name: str
    rows: list[dict[str, int]] = field(default_factory=list)


def parse(path: str) -> Series:
    """ファームウェアのヘッダを使い、測定中に収録を始めた CSV にも対応する。"""
    with open(path, encoding="utf-8", errors="replace") as f:
        raw = [ln.rstrip("\n") for ln in f if ln.strip()]

    header = None
    body: list[str] = []
    for ln in raw:
        if ln.startswith("#"):
            candidate = ln.lstrip("#").strip()
            if header is None and candidate.partition(",")[0].strip() == "uptime_s":
                header = candidate
            continue
        body.append(ln)

    if header is None:
        expected_columns = G0_CSV_HEADER.count(",") + 1
        body = [line for line in body if len(line.split(",")) == expected_columns]
        header = G0_CSV_HEADER

    if not body:
        raise SystemExit(f"{path}: G0 のデータ行が見つかりません")

    s = Series(name=path)
    reader = csv.DictReader(io.StringIO("\n".join([header, *body])))
    for row in reader:
        values: dict[str, int] = {}
        for k, v in row.items():
            if not k or v is None:
                continue
            v = v.strip()
            try:
                values[k.strip()] = int(v)
            except ValueError:
                continue
        if values:
            s.rows.append(values)
    return s


def _col(rows: list[dict[str, int]], key: str) -> list[int]:
    return [r[key] for r in rows if key in r]


def summarize(s: Series) -> dict[str, str]:
    rows = s.rows
    if not rows:
        return {"file": s.name, "error": "no rows"}

    valid = _col(rows, "rx_valid")
    total = _col(rows, "rx_total")
    gap = _col(rows, "max_gap_ms")
    drop = _col(rows, "q_drop")
    other = _col(rows, "other_ap")
    minfree = _col(rows, "min_free")

    # rx_valid=0 の連続を数える
    zero_runs = 0
    long_runs = 0
    run = 0
    for v in valid:
        if v == 0:
            run += 1
        else:
            if run:
                zero_runs += 1
                long_runs += run >= 5
            run = 0
    if run:
        zero_runs += 1
        long_runs += run >= 5

    other_sum = sum(other)
    total_sum = sum(total) or 1
    return {
        "file": s.name,
        "seconds": str(len(valid)),
        "rx_total_mean": f"{statistics.mean(total):.1f}" if total else "n/a",
        "rx_valid_mean": f"{statistics.mean(valid):.1f}" if valid else "n/a",
        "rx_valid_median": f"{statistics.median(valid):.0f}" if valid else "n/a",
        "rx_valid_min": str(min(valid)) if valid else "n/a",
        "rx_valid_max": str(max(valid)) if valid else "n/a",
        "other_ap_sum": str(other_sum),
        "other_ap_ratio": f"{100.0 * other_sum / total_sum:.2f}",
        "q_drop_sum": str(sum(drop)),
        "max_gap_median": f"{statistics.median(gap):.0f}" if gap else "n/a",
        "max_gap_max": str(max(gap)) if gap else "n/a",
        "zero_seconds": str(zero_runs),
        "long_gaps": str(long_runs),
        "min_free_last": str(minfree[-1]) if minfree else "n/a",
    }


def print_plain(results: list[dict[str, str]]) -> None:
    for r in results:
        print(f"\n[file] {r['file']}")
        for key, label, _ in FIELDS:
            print(f"  {label:22s} {r.get(key, 'n/a')}")
        if r.get("error"):
            print(f"  error: {r['error']}")


def print_compare(results: list[dict[str, str]]) -> None:
    labels = [label for _, label, _ in FIELDS]
    head = ["file"] + labels
    widths = [max(len(h), *(len(r.get(k, "")) for r in results)) for h, (_, _, _) in zip(head, [("", "", "")] + FIELDS)]

    print(" | ".join(h.ljust(w) for h, w in zip(head, widths)))
    print("-+-".join("-" * w for w in widths))
    for r in results:
        cells = [r["file"]] + [r.get(k, "") for k, _, _ in FIELDS]
        print(" | ".join(c.ljust(w) for c, w in zip(cells, widths)))


def print_markdown(results: list[dict[str, str]]) -> None:
    print("| 指標 | " + " | ".join(r["file"] for r in results) + " |")
    print("|---|" + "---|" * len(results))
    for key, label, _ in FIELDS:
        print(f"| {label} | " + " | ".join(r.get(key, "") for r in results) + " |")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+")
    ap.add_argument("--compare", action="store_true", help="複数ファイルを1つの表にまとめる")
    ap.add_argument("--md", action="store_true", help="Markdown の表で出力する")
    args = ap.parse_args()

    series = [parse(f) for f in args.files]
    results = [summarize(s) for s in series]

    print()
    if args.md:
        print_markdown(results)
    elif args.compare or len(results) > 1:
        print_compare(results)
    else:
        print_plain(results)

    print()
    print("note:")
    print("  - Do not judge from the mean alone; record gaps as a distribution.")
    print("  - other_ap = frames from a source other than the connected AP (spec 7.3).")
    print("  - Write 'not measured' instead of guessing. Do not round reported values.")
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
