#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Collect numeric USB metrics and profile events, without retaining console text."""

import argparse
import csv
import datetime as dt
import json
import math
import os
from pathlib import Path
import sys
import time

JST = dt.timezone(dt.timedelta(hours=9))
POLL = b"perf\ncsi-health\ncsi-diag\n"
PERF = "uptimeMs cpuPercent cpuWindowMs chipTempC freeHeap minHeap mainStackFree telegramStackFree reuseAttempts reuseShared reuseDiscarded".split()
HEALTH = "second epoch pps bins isolated processingUs improvedDetection valid ready stable notifyStable received dns sent replies otherRate initialRateBins required".split()
TOTALS = (
    "csiCallbackTotal csiRejectedTotal csiQueueDropTotal csiQueuedTotal csiStaleTotal "
    "csiReceivedTotal csiProfileDropTotal csiInvalidTotal csiAcceptedTotal eventLostTotal "
    "dnsSentTotal dnsReplyTotal dnsExpiredTotal dnsAbandonedTotal dnsBackoffTotal dnsSendErrorTotal"
).split()
DIAG = (
    "diagnosticSeq diagnosticMs diagnosticWindowMs publishedMs sampleAgeMs eventSeq eventReadSeq "
    "dnsPending dnsOldestPendingMs dnsLatencyCount dnsLatencyAvgMs dnsLatencyMaxMs"
).split() + TOTALS
# Keep the existing C3 perf.csv prefix. Legacy DNS deltas use csi-health seconds.
COLUMNS = (["timestampJST"] + PERF + ["cpu0Percent"] + HEALTH +
           ["dnsSentDelta", "dnsRepliesDelta", "cpu1Percent"] + DIAG +
           ["deltaMs", "eventsReceived"] + [key + "Delta" for key in TOTALS])
PROFILE = ["Length", "Channel", "SigMode", "Rate", "Stbc", "Antenna"]
EVENT = "diagnosticSeq eventSeq eventMs historyReset oldMode newMode oldBins newBins".split()
EVENT_COLUMNS = (["timestampJST", "diagnosticMs", "reason"] + EVENT +
                 [side + field for side in ("before", "after") for field in PROFILE])
REASONS = set("INITIAL REACQUIRED SPARSE BETTER_COVERAGE TIMEOUT WIFI_CHANGE MODE_CHANGE STALE_HISTORY".split())
TAGS = {b"MAMORIMI_PERF": PERF, b"MAMORIMI_CSI": HEALTH, b"MAMORIMI_CSI_DIAG": DIAG}
MAX_LINE = 2048


def number(value):
    return (type(value) is int and 0 <= value < 2**64 or
            type(value) is float and math.isfinite(value))


def event_data(data):
    reason = data.get("reason")
    if not isinstance(reason, str) or not set(reason.split("|")) <= REASONS:
        return None
    if not all(type(data.get(k)) is int and number(data[k]) for k in EVENT):
        return None
    result = {k: data[k] for k in EVENT + ["reason"]}
    for side in ("before", "after"):
        values = data.get(side)
        if not isinstance(values, list) or len(values) != len(PROFILE):
            return None
        if not all(type(n) is int and 0 <= n <= 65535 for n in values):
            return None
        result.update({side + field: value for field, value in zip(PROFILE, values)})
    return result


def read_sample(port, timestamp):
    row = {"timestampJST": timestamp}
    events = []
    # A late response from a timed-out poll must not become the next sample.
    port.reset_input_buffer()
    port.write(POLL)
    deadline = time.monotonic() + 0.82
    pending = b""
    discard = False
    while time.monotonic() < deadline:
        piece = port.read_until(b"\n", size=MAX_LINE)
        if discard or len(pending) + len(piece) > MAX_LINE:
            pending = b""
            discard = not piece.endswith(b"\n")
            continue
        pending += piece
        if not pending.endswith(b"\n"):
            continue
        tag, _, payload = pending.strip().partition(b" ")
        pending = b""
        if tag not in TAGS and tag != b"MAMORIMI_CSI_EVENT":
            continue
        try:
            data = json.loads(payload)
        except (ValueError, RecursionError):
            continue
        if not isinstance(data, dict):
            continue
        if tag == b"MAMORIMI_CSI_EVENT":
            event = event_data(data)
            if event and len(events) < 2:
                events.append(event)
            continue
        for key in TAGS[tag]:
            if number(data.get(key)):
                row[key] = data[key]
        if tag == b"MAMORIMI_PERF":
            cores = data.get("cpuCorePercent")
            if isinstance(cores, list):
                for i, value in enumerate(cores[:2]):
                    if number(value):
                        row[f"cpu{i}Percent"] = value
        if tag == b"MAMORIMI_CSI_DIAG" and "diagnosticSeq" in row:
            break
    # The last line closes a batch. Keep valid event lines even if the final
    # line was lost, but never assign them a different batch's sample time.
    if "diagnosticSeq" in row:
        events = [e for e in events if e["diagnosticSeq"] == row["diagnosticSeq"]]
        row["eventsReceived"] = len(events)
    for event in events:
        event.update(timestampJST=timestamp, diagnosticMs=row.get("diagnosticMs"))
    return row, events


def add_deltas(previous, row):
    if not previous:
        return

    def paired(keys):
        return all(type(record.get(key)) is int for key in keys for record in (previous, row))

    if paired(("second", "epoch", "dns", "sent", "replies")) and (
        previous["dns"] == row["dns"] == 1 and previous["epoch"] == row["epoch"]
        and row["second"] == previous["second"] + 1 and row["sent"] >= previous["sent"]
        and row["replies"] >= previous["replies"]
    ):
        row["dnsSentDelta"] = row["sent"] - previous["sent"]
        row["dnsRepliesDelta"] = row["replies"] - previous["replies"]

    # Boot totals survive a link or mode change. A missed USB sample, reboot
    # or partial response breaks the interval. Never assume exactly one second.
    if not paired(["diagnosticSeq", "diagnosticMs"] + TOTALS):
        return
    if (row["diagnosticSeq"] != previous["diagnosticSeq"] + 1
            or row["diagnosticMs"] <= previous["diagnosticMs"]
            or any(row[k] < previous[k] for k in TOTALS)):
        return
    row["deltaMs"] = row["diagnosticMs"] - previous["diagnosticMs"]
    for key in TOTALS:
        row[key + "Delta"] = row[key] - previous[key]


def private_file(path):
    return open(path, "x", encoding="utf-8", newline="", buffering=1,
                opener=lambda name, flags: os.open(name, flags, 0o600))


def record(port, folder, seconds):
    folder.mkdir(mode=0o700, parents=True, exist_ok=False)
    with private_file(folder / "perf.csv") as samples, private_file(folder / "events.csv") as changes:
        log = csv.DictWriter(samples, fieldnames=COLUMNS)
        event_log = csv.DictWriter(changes, fieldnames=EVENT_COLUMNS)
        log.writeheader()
        event_log.writeheader()
        due = time.monotonic()
        end = due + seconds
        previous = None
        while due < end and not (folder / "stop").exists():
            time.sleep(max(0, due - time.monotonic()))
            start = time.monotonic()
            if start >= end or (folder / "stop").exists():
                break
            due = max(due + 1, start + 0.97)
            row, events = read_sample(port, dt.datetime.now(JST).isoformat(timespec="milliseconds"))
            if previous is None and "diagnosticSeq" not in row:
                print("初回の csi-diag 応答なし。取得できない項目は空欄で記録します。", file=sys.stderr)
            add_deltas(previous, row)
            log.writerow(row)
            event_log.writerows(events)
            previous = row


def main():
    parser = argparse.ArgumentParser(description="開発用ビルドのUSB診断を1秒ごとに記録")
    parser.add_argument("--port", required=True)
    parser.add_argument("--out", type=Path, required=True, help="新規の保存先ディレクトリ")
    parser.add_argument("--minutes", type=int, default=720)
    args = parser.parse_args()
    if args.minutes < 1 or args.out.exists():
        parser.error("1分以上の長さと、未使用の保存先を指定してください。")
    try:
        import serial
    except ImportError:
        parser.error("pyserial が必要です。ESP-IDFのPython環境でも実行できます。")
    # Don't toggle the ESP boot/reset lines. Only one reader may own the port.
    port = serial.Serial(port=None, baudrate=115200, timeout=0.05, write_timeout=0.5,
                         exclusive=True if os.name == "posix" else None)
    port.port, port.dtr, port.rts = args.port, True, False
    try:
        with port:
            record(port, args.out, args.minutes * 60)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
