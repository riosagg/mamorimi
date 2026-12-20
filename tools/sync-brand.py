#!/usr/bin/env python3
"""Copy the approved artwork into each standalone site and the offline dashboard."""

import argparse
import base64
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "brand/v2"
SITES = ("dashboard-installer/site", "user-guide", "technical")
DASHBOARD = ROOT / "experiments/c3-csi-live/main/index.html"
ASSETS = {
    "mamorimi-logo.svg": "image/svg+xml",
    "mamorimi-favicon.svg": "image/svg+xml",
    "mamorimi-touch.png": "image/png",
}


def outputs():
    page = DASHBOARD.read_text(encoding="utf-8")
    for name, mime in ASSETS.items():
        data = (ART / name).read_bytes()
        for site in SITES:
            yield ROOT / site / "brand" / name, data

        # Avoid another connection to the ESP32 during setup or login.
        uri = f"data:{mime};base64," + base64.b64encode(data).decode("ascii")
        marker = rf'(data-brand="{re.escape(name)}" (?:src|href)=")[^"]*"'
        page, count = re.subn(marker, lambda m: m[1] + uri + '"', page)
        if count != 1:
            raise ValueError(f"Expected one dashboard reference to {name}, found {count}")
    yield DASHBOARD, page.encode("utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="report out-of-date files without writing")
    args = parser.parse_args()
    outdated = False
    for path, content in list(outputs()):
        if path.is_file() and path.read_bytes() == content:
            continue
        print(path.relative_to(ROOT))
        if args.check:
            outdated = True
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
    return int(outdated)


if __name__ == "__main__":
    raise SystemExit(main())
