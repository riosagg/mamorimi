#!/usr/bin/env python3
"""Check the reviewed dashboard linking permission against metadata and GNU ld maps."""

import argparse
import json
from pathlib import Path
import re
from subprocess import CalledProcessError, check_output

ROOT = Path(__file__).resolve().parents[1]
TARGETS = ("esp32c3", "esp32s3")
# Changes here require review of the corresponding permission, never auto-expansion.
LIBRARIES = {
    "wifi": ("esp32-wifi-lib", "esp_wifi/lib", ("core", "espnow", "net80211", "pp")),
    "phy": ("esp-phy-lib", "esp_phy/lib", ("phy",)),
}


def archives(component, target):
    names = LIBRARIES[component][2]
    if component == "wifi" and target == "esp32c3":
        names = (*names, "mesh")
    return sorted(f"{target}/lib{name}.a" for name in names)


def check_metadata(root):
    version = (root / "docs/idf-version.txt").read_text().strip()
    components = json.loads((root / "SBOM.cdx.json").read_bytes())["components"]
    notices = (root / "THIRD_PARTY_NOTICES").read_text(encoding="utf-8")
    permission = (root / "LICENSE-EXCEPTION").read_text(encoding="utf-8")
    pins = {}
    for ref in ("esp-idf", *LIBRARIES):
        item, = (c for c in components if c["bom-ref"] == ref)
        name = "ESP-IDF" if ref == "esp-idf" else LIBRARIES[ref][0]
        url, = (r["url"] for r in item["externalReferences"] if r["type"] == "vcs")
        commit = url.rsplit("/", 1)[-1]
        expected = version.removeprefix("v") if ref == "esp-idf" else commit
        if (item["name"] != name or item["version"] != expected
                or not re.fullmatch("[0-9a-f]{40}", commit)
                or url != f"https://github.com/espressif/{name.lower()}/tree/{commit}"
                or f"| {name} | {expected} |" not in notices):
            raise ValueError(f"Check {name} in SBOM.cdx.json and THIRD_PARTY_NOTICES.")
        pins[ref] = commit

    sdk = f"ESP-IDF {version}"
    if f"{sdk}: {pins['esp-idf']}。" not in notices:
        raise ValueError("Check the ESP-IDF commit in THIRD_PARTY_NOTICES.")
    # Match the complete scope, including chip, archive and repository, without wildcards.
    scope = [
        "The permission is limited to the following unmodified archives distributed",
        f"with {sdk}, commit {pins['esp-idf']}.",
        "Paths are relative to the named Espressif repository at the stated commit.",
    ]
    for ref, (name, _, _) in LIBRARIES.items():
        scope.extend(["", f"  Espressif {name}, commit {pins[ref]}"])
        for target in TARGETS:
            scope.extend(f"    {path}" for path in archives(ref, target))
    start = permission.find(scope[0])
    end = permission.find("\n\nSee SOURCE.md", start)
    if start < 0 or end < 0 or permission[start:end].splitlines() != scope:
        raise ValueError("Review LICENSE-EXCEPTION against the SDK, SBOM and linked archives.")
    return pins


def check_checkout(sdk, pins, target):
    def git(repo, *args):
        return check_output(["git", "-C", str(repo), *args])

    if git(sdk, "rev-parse", "HEAD").decode().strip() != pins["esp-idf"]:
        raise ValueError("ESP-IDF checkout does not match LICENSE-EXCEPTION.")
    for ref, (name, folder, _) in LIBRARIES.items():
        repo = sdk / "components" / folder
        pin = pins[ref]
        if (git(sdk, "rev-parse", f"HEAD:components/{folder}").decode().strip() != pin
                or git(repo, "rev-parse", "HEAD").decode().strip() != pin):
            raise ValueError(f"Unexpected {name} submodule revision.")
        for path in archives(ref, target):
            if (repo / path).read_bytes() != git(repo, "cat-file", "blob", f"{pin}:{path}"):
                raise ValueError(f"Modified archive outside LICENSE-EXCEPTION: {name}/{path}")


def linked_archives(path, sdk=None):
    # LOAD, discarded inputs and cross-references also mention unused archives.
    text = path.read_text(encoding="utf-8").replace("\\", "/")
    memory = text.partition("\nMemory Configuration\n")[2]
    config, _, sections = memory.partition("\nLinker script and memory map\n")
    sections, end, _ = sections.partition("\nCross Reference Table\n")
    spans = []
    for origin, length in re.findall(r"^\w+\s+(0x\w+)\s+(0x\w+)", config, re.M):
        spans.append(range(int(origin, 16), int(origin, 16) + int(length, 16)))
    found = set()
    allocated = False
    for line in sections.splitlines():
        row = re.search(r"\b(0x[0-9a-fA-F]+)\s+(0x[0-9a-fA-F]+)\s+(.+?\.a)\(", line)
        if not row or not int(row[2], 16) or not any(int(row[1], 16) in span for span in spans):
            continue
        allocated = True
        # IDF's own compiled components live in the build tree (esp-idf/...).
        # Review prebuilt inputs under components/, including any new radio library.
        prefix, marker, archive = row[3].rpartition("components/")
        if not marker or archive == "xtensa/esp32s3/libxt_hal.a":
            continue  # The Xtensa HAL has separately documented MIT source.
        if sdk and Path(prefix).resolve() != sdk.resolve():
            raise ValueError(f"Archive outside the checked SDK: {row[3]}")
        found.add(archive)
    if not end or not allocated:
        raise ValueError(f"Incomplete or unrecognized linker map: {path}")
    return found


def check_maps(target, app, probe=None, sdk=None):
    expected = {f"{folder}/{path}" for ref, (_, folder, _) in LIBRARIES.items()
                for path in archives(ref, target)}
    maps = {app / "mamorimi_csi_live.map": expected, app / "bootloader/bootloader.map": set()}
    if probe:
        maps[probe / "mamorimi_storage_check.map"] = set()
    for path, wanted in maps.items():
        actual = linked_archives(path, sdk)
        if actual != wanted:
            raise ValueError(f"{path}: review LICENSE-EXCEPTION. "
                             f"Unexpected {sorted(actual - wanted)}, missing {sorted(wanted - actual)}")
    return sorted(expected)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", required=True, choices=TARGETS)
    parser.add_argument("--app", required=True, type=Path)
    parser.add_argument("--probe", type=Path, help="RAM probe build directory")
    parser.add_argument("--sdk", type=Path, help="verify original archives in a git checkout")
    args = parser.parse_args()
    try:
        pins = check_metadata(ROOT)
        if args.sdk:
            check_checkout(args.sdk, pins, args.target)
        result = check_maps(args.target, args.app, args.probe, args.sdk)
        print(f"{args.target}: {len(result)} archives match LICENSE-EXCEPTION", *result, sep="\n")
    except (CalledProcessError, KeyError, OSError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")
