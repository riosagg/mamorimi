# SPDX-License-Identifier: AGPL-3.0-only
"""Exercise the PC logger with the host firmware's actual csi-diag replies."""

import csv
import os
from pathlib import Path
import stat
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import csi_capture as capture


class Port:
    def __init__(self, lines):
        self.lines = iter(lines)

    def reset_input_buffer(self):
        pass

    def write(self, data):
        assert data == b"perf\ncsi-health\ncsi-diag\n" and len(data) <= 32

    def read_until(self, end, size):
        assert end == b"\n" and size == capture.MAX_LINE
        return next(self.lines)


def test_output(data, path):
    lines = []
    i = 0
    for line in data:
        if i == 0 or lines[-1].startswith(b"MAMORIMI_CSI_DIAG "):
            i += 1
            lines.extend([
                b"unrelated console output\n", b"x" * capture.MAX_LINE, b"ignored\n",
                b"MAMORIMI_PERF invalid\n",
                b'MAMORIMI_PERF {"uptimeMs":12,"cpuPercent":null,"cpuCorePercent":[1.5,2.0],',
                b'"other":"private text"}\r\n',
                b'MAMORIMI_CSI {"second":%d,"dns":1,"epoch":%d,"sent":%d,"replies":%d,"received":0}\n'
                % (i, 1 if i < 3 else 2, i * 10, i * 10 - 1),
            ])
        lines.append(line)
    assert i == 3
    with patch.object(capture.time, "sleep"), patch.object(capture.time, "monotonic", return_value=0):
        capture.record(Port(lines), path, 3)
    for name in ("perf.csv", "events.csv"):
        target = path / name
        if os.name == "posix":
            assert stat.S_IMODE(target.stat().st_mode) == 0o600
        assert "private text" not in target.read_text()
    with (path / "perf.csv").open() as stream:
        first, second, third = csv.DictReader(stream)
    with (path / "events.csv").open() as stream:
        a, b, c = csv.DictReader(stream)
    assert first["cpuPercent"] == "" and first["cpu1Percent"] == "2.0"
    assert first["received"] == "0" and first["csiReceivedTotal"] == "769"
    assert first["publishedMs"] == first["sampleAgeMs"] == first["dnsLatencyAvgMs"] == ""
    assert first["dnsPending"] == "1" and first["dnsOldestPendingMs"] == "0"
    assert first["eventLostTotal"] == "3" and first["eventsReceived"] == "2"
    assert first["eventSeq"] == "29" and first["eventReadSeq"] == "28"
    assert a["reason"] == "SPARSE" and a["beforeLength"] == "125" and a["afterLength"] == "82"
    assert b["reason"] == "WIFI_CHANGE|MODE_CHANGE" and b["historyReset"] == "1"
    assert c["reason"] == "TIMEOUT" and c["diagnosticSeq"] == second["diagnosticSeq"]
    assert second["sampleAgeMs"] == "3000" and second["dnsLatencyAvgMs"] == "1300"
    assert second["deltaMs"] == second["dnsLatencyMaxMs"] == "1300"
    assert second["csiCallbackTotalDelta"] == "1" and second["dnsReplyTotalDelta"] == "1"
    assert second["dnsRepliesDelta"] == second["dnsSentDelta"] == "10"
    assert third["dnsReplyTotalDelta"] == "0" and third["dnsRepliesDelta"] == ""
    assert third["dnsLatencyAvgMs"] == "" and third["eventsReceived"] == "0"
    try:
        capture.record(Port([]), path, 1)
    except FileExistsError:
        pass
    else:
        raise AssertionError("must refuse an existing directory")


def test_gaps():
    previous = dict.fromkeys(capture.TOTALS, 4)
    previous.update(diagnosticSeq=9, diagnosticMs=1000)
    for changes in ({"diagnosticSeq": 11}, {"diagnosticMs": 1000}, {"csiReceivedTotal": 1},
                    {"dnsSentTotal": None}, {"diagnosticMs": 5, "diagnosticSeq": 1}):
        row = {**previous, "diagnosticSeq": 10, "diagnosticMs": 2000, **changes}
        capture.add_deltas(previous, row)
        assert "deltaMs" not in row and "csiReceivedTotalDelta" not in row
    # Older firmware has no csi-diag. Preserve the other two responses.
    with patch.object(capture.time, "monotonic", side_effect=[0, 0, 0, 1]):
        row, events = capture.read_sample(
            Port([b'MAMORIMI_PERF {"freeHeap":1212}\n', b'MAMORIMI_CSI {"pps":9}\n']), "test")
    assert row == {"timestampJST": "test", "freeHeap": 1212, "pps": 9} and not events
    assert capture.event_data({"reason": "=bad"}) is None


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        test_output(Path(sys.argv[1]).read_bytes().splitlines(keepends=True), Path(temp) / "out")
    test_gaps()
    print("CSI diagnostics passed: continuous frames, profile reset, event overflow, USB/CSV and gaps.")
