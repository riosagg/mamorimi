"""Regression tests for the C3/S3 dashboard's reviewed linking permission."""

import json
from pathlib import Path
from runpy import run_path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch


TOOLS = Path(__file__).resolve().parents[1]
check = run_path(str(TOOLS / "check_link_exception.py"))
builder = run_path(str(TOOLS / "build-public-release.py"))
ROOT = check["ROOT"]


class PermissionTests(unittest.TestCase):
    def test_current_metadata_and_sources(self):
        pins = check["check_metadata"](ROOT)
        self.assertEqual(pins["esp-idf"], builder["IDF_COMMIT"])
        self.assertEqual(check["TARGETS"], builder["TARGETS"])
        sbom = json.loads((ROOT / "SBOM.cdx.json").read_bytes())
        self.assertIn({"name": "mamorimi:additionalPermissions", "value": "LICENSE-EXCEPTION"},
                      sbom["metadata"]["properties"])
        manifest = json.loads((ROOT / "licenses/manifest.json").read_bytes())
        sources = {entry["file"]: entry["source"] for entry in manifest["files"]}
        for ref, (repo, _, _) in check["LIBRARIES"].items():
            self.assertEqual(sources[f"licenses/esp-{ref}-APACHE-2.0.txt"],
                             f"https://github.com/espressif/{repo}/blob/{pins[ref]}/LICENSE")
        for name in ("dashboard-installer/SOURCE.md", "docs/licensing.md"):
            text = (ROOT / name).read_text(encoding="utf-8")
            for ref, (repo, _, _) in check["LIBRARIES"].items():
                self.assertIn(f"https://github.com/espressif/{repo}/tree/{pins[ref]}", text)
        for name in ("README.md", "README.en.md", "dashboard-installer/site/README.md"):
            text = (ROOT / name).read_text(encoding="utf-8")
            self.assertIn(f"ESP-IDF {builder['IDF_VERSION']}", text)
            self.assertIn("LICENSE-EXCEPTION)", text)
        for path in (ROOT / builder["DASHBOARD"] / "main").rglob("*"):
            if path.suffix in (".c", ".h", ".inc"):
                with self.subTest(source=path.name):
                    self.assertEqual(path.read_bytes().count(builder["DASHBOARD_LICENSE_NOTICE"]), 1)

    def test_reject_stale_or_broader_permission(self):
        pins = check["check_metadata"](ROOT)
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("docs/idf-version.txt", "SBOM.cdx.json", "THIRD_PARTY_NOTICES", "LICENSE-EXCEPTION"):
                (root / name).parent.mkdir(exist_ok=True)
                (root / name).write_bytes((ROOT / name).read_bytes())
            for name, old, new in (
                ("docs/idf-version.txt", builder["IDF_VERSION"], "v0.0.0"),
                ("THIRD_PARTY_NOTICES", pins["phy"], "0" * 40),
                ("SBOM.cdx.json", pins["wifi"], "0" * 40),
                ("LICENSE-EXCEPTION", pins["esp-idf"], "0" * 40),
                ("LICENSE-EXCEPTION", pins["wifi"], "0" * 40),
                ("LICENSE-EXCEPTION", pins["phy"], "0" * 40),
                ("LICENSE-EXCEPTION", "    esp32s3/libespnow.a\n", ""),
                ("LICENSE-EXCEPTION", "esp32c3/libmesh.a", "esp32s3/libmesh.a"),
                ("LICENSE-EXCEPTION", "esp32c3/libphy.a", "esp32c3/*.a"),
            ):
                with self.subTest(name=name, changed=old):
                    original = (ROOT / name).read_text(encoding="utf-8")
                    self.assertIn(old, original)
                    (root / name).write_text(original.replace(old, new), encoding="utf-8")
                    with self.assertRaises(ValueError):
                        check["check_metadata"](root)
                    (root / name).write_text(original, encoding="utf-8")

    def test_reject_modified_archive_even_with_correct_git_revisions(self):
        pins = check["check_metadata"](ROOT)
        verify = check["check_checkout"]
        with TemporaryDirectory() as tmp:
            sdk = Path(tmp)
            revisions = {sdk: pins["esp-idf"]}
            for ref, (_, folder, _) in check["LIBRARIES"].items():
                repo = sdk / "components" / folder
                revisions[repo] = pins[ref]
                (repo / "esp32s3").mkdir(parents=True)
                for name in check["archives"](ref, "esp32s3"):
                    (repo / name).write_bytes(b"original")

            def git_output(command):
                _, _, directory, action, *args = command
                if action == "cat-file":
                    return b"original"
                path = Path(directory)
                if args[0].startswith("HEAD:"):
                    path /= args[0].removeprefix("HEAD:")
                return revisions[path].encode()

            with patch.dict(verify.__globals__, check_output=git_output):
                verify(sdk, pins, "esp32s3")
                (sdk / "components/esp_wifi/lib/esp32s3/libespnow.a").write_bytes(b"changed!")
                with self.assertRaisesRegex(ValueError, "Modified archive.*libespnow"):
                    verify(sdk, pins, "esp32s3")


def map_text(archives):
    ignored = "/sdk/components/esp_coex/lib/esp32c3/libcoexist.a(coex.o)"
    return f"""Discarded input sections
 .text 0x40380000 0x20 {ignored}
Memory Configuration
iram_seg 0x40380000 0x0004e710 xr
*default* 0x00000000 0xffffffff
Linker script and memory map
LOAD {ignored}
 .comment 0x00000086 0x27 {ignored}
 .text 0x40380000 0x0 {ignored}
 .text 0x40380000 0x12 esp-idf/main/libmain.a(main.c.obj)
""" + "".join(f"  0x40380100 0x3 /sdk/components/{a}(unit.o)\n" for a in archives) + f"""
Cross Reference Table
  0x40380100 0x3 {ignored}
"""


class LinkMapTests(unittest.TestCase):
    def test_only_allocated_inputs_for_each_chip(self):
        with TemporaryDirectory() as tmp:
            app = Path(tmp)
            (app / "bootloader").mkdir()
            boot = app / "bootloader/bootloader.map"
            probe = app / "mamorimi_storage_check.map"
            main = app / "mamorimi_csi_live.map"
            for target, count in (("esp32c3", 6), ("esp32s3", 5)):
                inputs = [f"esp_wifi/lib/{target}/lib{lib}.a" for lib in ("core", "espnow", "net80211", "pp")]
                inputs.append(f"esp_phy/lib/{target}/libphy.a")
                inputs.append("esp_wifi/lib/esp32c3/libmesh.a" if target == "esp32c3"
                              else "xtensa/esp32s3/libxt_hal.a")
                for path in (boot, probe):
                    path.write_text(map_text([]))
                main.write_text(map_text(inputs))
                self.assertEqual(len(check["check_maps"](target, app, app)), count)
                for path, replacement in (
                    (main, map_text(inputs[1:])),
                    (main, map_text(inputs + [f"esp_coex/lib/{target}/libcoexist.a"])),
                    (boot, map_text(inputs)),
                    (probe, map_text(inputs)),
                    (probe, "truncated map"),
                ):
                    with self.subTest(target=target, file=path.name):
                        original = path.read_text()
                        path.write_text(replacement)
                        with self.assertRaises(ValueError):
                            check["check_maps"](target, app, app)
                        path.write_text(original)


if __name__ == "__main__":
    unittest.main()
