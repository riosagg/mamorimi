#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
"""Replay one selected CSI stream on the host. No device or network access."""
import argparse
import csv
from dataclasses import dataclass, replace
import math
import os
from pathlib import Path
from statistics import mean, median
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIGNALS = ("walk", "motion", "breath")
FIELDS = ("second pps bins walk motion breath rate10 recent_walk isolated concentration "
          "walk_support motion_support walk_state motion_state breath_state blocked quiet streak").split()
STEADY = bytes([20, 0] * 64)
CASES = ("steady", "spike", "boundary", "single_bin", "short", "walk", "weak", "periodic",
         "irregular", "mixed", "chatter", "loss", "crossings")
UNKNOWN, QUIET, DETECTED = range(3)


@dataclass(frozen=True)
class Mode:
    filter: str = "drop"
    window: int = 4
    concentration: int = 60
    release: int = 80


def modes(sweep):
    final = Mode()
    yield "baseline", Mode("observe", 4, 0, 0)
    yield "filter", Mode("drop", 4, 0, 0)
    yield "periodicity", replace(final, release=0)
    yield "confirmed", final
    if sweep:
        for name in ("median", "clip"):
            yield name, Mode(name, 4, 0, 0)
        for value in (40, 50, 70):
            yield f"power{value}", replace(final, concentration=value)
        for value in (70, 90):
            yield f"exit{value}", replace(final, release=value)
        for value in (2, 3):
            yield f"window{value}", replace(final, window=value)


def change(value):
    frame = bytearray(STEADY)
    for index in (4, 10, 16):
        frame[index] = value
    return bytes(frame)


def synthetic(case, pps):
    seconds = 168 if case == "crossings" else 136 if case in ("spike", "loss", "steady") else 86
    if case == "late_spike":
        seconds = 390 * 60
    spike_time = 37 + 359 * 60 if case == "late_spike" else 40
    for i in range(seconds * pps):
        t = i / pps
        frame = STEADY
        if case in ("spike", "late_spike") and i == spike_time * pps + 2 * (pps // 5):
            frame = change(70)
        elif case == "boundary" and i == 41 * pps - 1:
            frame = change(70)
        elif case == "single_bin" and 40.4 <= t < 40.6:
            frame = change(70)
        elif case == "short" and 40.4 <= t < 40.8:
            frame = change(40)
        elif case == "walk" and 40 <= t < 42:
            frame = change(65 if t < 41 else 35)
        elif case == "crossings" and 40 <= t < 160 and (t - 40) % 6 < 1:
            frame = change(55)
        elif case == "weak":
            value = 100 + round(2 * math.sin(2 * math.pi * t / 4))
            frame = bytes([value, 0] * 9 + [100, 0] * 55)
        elif case == "periodic":
            frame = change(20 + round(2 * math.sin(2 * math.pi * t / 4)))
        elif case == "mixed":
            # A 4 s oscillation and a weaker second frequency.
            value = 100 + round(3 * math.sin(2 * math.pi * t / 4) + 2 * math.sin(2 * math.pi * t * .37))
            frame = bytes([value, 0] * 9 + [100, 0] * 55)
        elif case == "chatter":
            n = i * 5 // pps
            amplitude = (12, 9, 12, 8)[n // 15 % 4] if 40 <= t < 64 else 0
            values = [100, 0] * 64
            for j in (4, 10, 16):
                values[j] += amplitude * (n % 2)
            frame = bytes(values)
        elif case == "irregular":
            # Deterministic broadband changes, common to both packet rates.
            x = (i * 5 // pps) + 1
            frame = change(20 + ((x * x * 7919 + x * 107) % 997) % 7 - 3)
        elif case == "loss" and 40 <= t < 42:
            continue
        yield i * 1000 // pps, frame


def read_capture(path):
    with path.open(newline="") as src:
        reader = csv.DictReader(src)
        if reader.fieldnames != ["ms", "lltf_hex"]:
            raise ValueError("Expected ms,lltf_hex (one link, relative milliseconds)")
        for row in reader:
            yield int(row["ms"]), bytes.fromhex(row["lltf_hex"])


def pack(frames):
    data, bucket = bytearray(), []
    last, index = -1, 0

    def finish():
        data.extend(len(bucket).to_bytes(2, "little"))
        data.extend(b"".join(bucket))
        bucket.clear()

    for ms, frame in frames:
        if len(frame) != 128 or ms < 0 or ms < last or ms >= 86400000:
            raise ValueError("Expected 128-byte LLTF and ordered relative times within one day")
        last = ms
        while ms // 200 > index:
            finish()
            index += 1
        if len(bucket) == 65535:
            raise ValueError("Too many frames in a 200 ms bin")
        bucket.append(frame)
    if last < 0:
        raise ValueError("Empty input")
    for _ in range(5 - index % 5):
        finish()
    return data


def build(directory, target):
    exe = Path(directory) / target
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-O2", "-ffp-contract=off",
                    "-Wall", "-Wextra", "-Werror", f"-DCONFIG_IDF_TARGET_{target}=1",
                    "-I", "main", "tests/host/replay.c", "main/detector.c", "main/detection_decision.c",
                    "main/recovery_state.c", "main/notification_rules.c", "-lm", "-o", exe],
                   cwd=ROOT, check=True)
    return exe


def replay(exe, data, mode, limits=(90, 40, 50), signals=7):
    index = ("observe", "median", "clip", "drop").index(mode.filter)
    params = (index, mode.window, mode.concentration, mode.release, *limits, signals)
    result = subprocess.run([exe, *map(str, params)], input=data, stdout=subprocess.PIPE, check=True)
    return [dict(zip(FIELDS, map(int, line.split(b",")), strict=True))
            for line in result.stdout.splitlines()]


def episodes(rows, signal):
    # Match notification_rules.c. Unknown pauses quiet time but does
    # not turn a continuation into a second event.
    active = False
    for row in rows:
        state = row[signal + "_state"]
        if state == DETECTED and not active:
            yield row["second"]
        if state != UNKNOWN:
            active = state == DETECTED


def event_metrics(rows, signal, starts, events, limit):
    # Each onset can match at most one labeled action, within five seconds.
    available = iter(starts)
    onset = next(available, None)
    delays, tails = [], []
    for start_ms, end_ms in events:
        while onset is not None and onset * 1000 <= start_ms:
            onset = next(available, None)
        if onset is None or onset * 1000 > start_ms + 5000:
            continue
        delays.append(onset - start_ms / 1000)
        for i in range(max(onset, math.ceil(end_ms / 1000)) - 1, len(rows)):
            if rows[i][signal] < 0:
                break  # Missing data cannot establish the return time.
            if rows[i][signal] < limit:
                tails.append(rows[i]["second"] - end_ms / 1000)
                break
        onset = next(available, None)
    return [len(events), len(delays), len(events) - len(delays),
            round(mean(delays), 3) if delays else "", round(median(delays), 3) if delays else "",
            round(max(delays), 3) if delays else "",
            len(tails), round(mean(tails), 3) if tails else ""]


def labels(case, path):
    if path:
        result = {key: [] for key in SIGNALS}
        with path.open(newline="") as src:
            reader = csv.DictReader(src)
            if reader.fieldnames != ["signal", "start_ms", "end_ms"]:
                raise ValueError("Expected signal,start_ms,end_ms")
            for row in reader:
                key = row["signal"]
                start, end = int(row["start_ms"]), int(row["end_ms"])
                if key not in SIGNALS or start < 0 or end <= start or (result[key] and start < result[key][-1][1]):
                    raise ValueError("Expected ordered non-overlapping events per signal")
                result[key].append((start, end))
        return result
    if case == "crossings":
        return {"walk": [(t, t + 1000) for t in range(40000, 160000, 6000)]}
    if case == "walk":
        return {"walk": [(40000, 42000)]}
    if case == "short":
        return {"motion": [(40400, 40800)]}
    return {}


def summary(rows, events, limits, minutes):
    def delay(field):
        for row in rows:
            if row[field] >= minutes * 60:
                return row["second"] - (37 + minutes * 60)
        return ""  # The recording may end before the rule fires.

    for signal, limit in zip(SIGNALS, limits):
        values = [r[signal] for r in rows if r[signal] >= 0]
        scores = [round(mean(values), 3), median(values), max(values)] if values else [""] * 3
        states = [r[signal + "_state"] for r in rows]
        starts = list(episodes(rows, signal))
        yield [signal, *scores, len(starts), states.count(DETECTED), states.count(UNKNOWN),
               round(mean(r["pps"] for r in rows), 2), round(100 - mean(r["bins"] for r in rows) * 20, 3),
               sum(r["isolated"] for r in rows), delay("quiet"), delay("streak"),
               *event_metrics(rows, signal, starts, events.get(signal, []), limit)]


def check(case, rate, name, rows):
    peak = tuple(max(r[k] for r in rows) for k in SIGNALS)
    seconds = tuple(sum(r[k + "_state"] == DETECTED for r in rows) for k in SIGNALS)
    if case == "steady":
        assert peak == seconds == (0, 0, 0)
    if case == "spike" and name == "baseline":
        assert peak == ((82, 176, 63) if rate == 10 else (33, 71, 10))
        assert seconds == ((0, 2, 8) if rate == 10 else (0, 2, 0))
        if rate == 10:
            assert rows[106]["quiet"] == 60 and rows[122]["streak"] == 60
    if name not in ("baseline", "filter", "periodicity", "confirmed"):
        return
    if case in ("boundary", "spike") and name != "baseline":
        assert peak == seconds == (0, 0, 0)
        assert sum(r["isolated"] for r in rows) == 1
        if case == "spike":
            assert rows[96]["quiet"] == rows[96]["streak"] == 60
    if case == "single_bin" and name == "confirmed":
        assert peak[0] >= 90 and peak[1] >= 40 and seconds == (0, 0, 0)
        assert rows[40]["blocked"] and rows[40]["breath_state"] == UNKNOWN
    if case == "short":
        assert seconds == (4, 2, 0)
    if case == "walk":
        assert seconds == (5, 3, 0)
    if case == "crossings":
        assert list(episodes(rows, "walk")) == list(range(41, 161, 6))
    if case == "chatter":
        assert len(list(episodes(rows, "motion"))) == (1 if name == "confirmed" else 4)
    if case == "mixed":
        assert seconds[2] >= 40
    if case in ("weak", "periodic"):
        first = 38 if name in ("baseline", "filter") else 42
        assert list(episodes(rows, "breath")) == [first]
        assert seconds == (0, 0, len(rows) + 1 - first)
        assert all(r["rate10"] == 150 and r["concentration"] >= 85 for r in rows[37:])
    if case == "irregular" and name == "confirmed":
        assert seconds[2] < 5
    if case == "loss":
        assert all(rows[i][k + "_state"] == UNKNOWN for i in (40, 41) for k in SIGNALS)
        assert rows[41]["streak"] == rows[41]["quiet"] == 3
        assert rows[-1]["breath_state"] == QUIET
    if case == "late_spike":
        due = 37 + 360 * 60
        if name == "baseline":
            assert max(r["streak"] for r in rows) < 21600
            assert rows[due + 9]["quiet"] == 21600
        else:
            assert rows[due - 1]["streak"] == rows[due - 1]["quiet"] == 21600


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--csv", type=Path, help="selected CSI in ms,lltf_hex format")
    source.add_argument("--case", choices=(*CASES, "late_spike"))
    parser.add_argument("--labels", type=Path, help="ground truth for --csv (signal,start_ms,end_ms)")
    parser.add_argument("--target", choices=["ESP32C3", "ESP32S3"], default="ESP32S3")
    parser.add_argument("--limits", type=int, nargs=3, metavar=("WALK", "MOTION", "BREATH"), default=(90, 40, 50))
    parser.add_argument("--signals", type=int, choices=range(1, 8), default=7, help="rule mask 1 walk, 2 motion, 4 breath")
    parser.add_argument("--minutes", type=int, default=1, help="inactivity duration for delay estimates")
    parser.add_argument("--sweep", action="store_true", help="also compare filters, power, release and window settings")
    parser.add_argument("--trace", action="store_true", help="emit per-second CSV instead of summary")
    parser.add_argument("--check", action="store_true", help="assert expected synthetic results")
    args = parser.parse_args()
    if args.labels and not args.csv:
        parser.error("--labels requires --csv")
    if not 1 <= args.minutes <= 1440 or any(not 1 <= v <= cap for v, cap in zip(args.limits, (3000, 3000, 1000000))):
        parser.error("Duration or score limit out of range")
    if args.check and (args.csv or tuple(args.limits) != (90, 40, 50) or args.signals != 7 or not __debug__):
        parser.error("--check requires synthetic data, default thresholds and signals, assertions enabled")
    writer = csv.writer(sys.stdout, lineterminator="\n")
    columns = ("signal mean median peak episodes detected_s unknown_s pps missing_bins_pct isolated "
               "cumulative_delay_s streak_delay_s events hits_5s misses_5s mean_delay_s median_delay_s "
               "max_delay_s returns mean_tail_s").split()
    writer.writerow(["case", "rate", "mode", *(FIELDS if args.trace else columns)])
    cases = (args.case,) if args.case else CASES
    scenarios = [(case, rate) for case in cases for rate in (10, 25)]
    if args.case == "late_spike":
        scenarios = [("late_spike", 10)]
    with tempfile.TemporaryDirectory() as directory:
        exe = build(directory, args.target)
        for case, rate in ([("recording", 0)] if args.csv else scenarios):
            data = pack(read_capture(args.csv) if args.csv else synthetic(case, rate))
            events = labels(case, args.labels)
            for name, mode in modes(args.sweep):
                rows = replay(exe, data, mode, args.limits, args.signals)
                if args.check:
                    try:
                        check(case, rate, name, rows)
                    except AssertionError as error:
                        raise AssertionError((case, rate, name)) from error
                output = (r.values() for r in rows) if args.trace else summary(rows, events, args.limits, args.minutes)
                for row in output:
                    writer.writerow([case, rate, name, *row])


if __name__ == "__main__":
    main()
