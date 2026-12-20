"""G0 ファームウェアの CSV 形式。"""

from __future__ import annotations

import csv
import re

G0_CSV_HEADER = (
    "uptime_s,rx_total,rx_valid,rx_invalid,other_ap,q_drop,len_avg,rssi_avg,"
    "max_gap_ms,free_heap,min_free,largest_block,min_largest,boot_presses,boot_max_ms"
)
_COLUMNS = G0_CSV_HEADER.split(",")
_UNSIGNED = re.compile(r"[0-9]{1,10}")
_SIGNED = re.compile(r"-?[0-9]{1,10}")


def parse_measurement_row(line: str) -> list[int] | None:
    """全列がファームウェアと同じ整数型に収まる計測行だけを返す。"""
    try:
        fields = next(csv.reader([line], strict=True))
    except csv.Error:
        return None
    if len(fields) != len(_COLUMNS):
        return None

    values = []
    for column, field in zip(_COLUMNS, fields):
        text = field.strip()
        signed = column == "rssi_avg"
        pattern = _SIGNED if signed else _UNSIGNED
        if pattern.fullmatch(text) is None:
            return None
        value = int(text, 10)
        minimum, upper_bound = (-(2**31), 2**31) if signed else (0, 2**32)
        if not minimum <= value < upper_bound:
            return None
        values.append(value)
    return values
