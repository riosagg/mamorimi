#!/usr/bin/env python3
"""Assemble the AGPL dashboard release and its corresponding source."""

import argparse
import hashlib
import html
import io
import json
import os
from pathlib import Path
import re
import stat
from subprocess import CalledProcessError, PIPE, STDOUT, check_output, run
import sys
from tempfile import TemporaryDirectory
from urllib.parse import parse_qsl, urlencode, urlsplit
from zipfile import BadZipFile, ZIP_DEFLATED, ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parents[1]
INSTALLER = ROOT / "dashboard-installer"
LICENSE_PAGE = "licenses.html"
DOCS_LICENSE = "LICENSE-DOCS"
PROJECT_LICENSE_FILES = ("LICENSE", DOCS_LICENSE, "LICENSE-EXCEPTION")
BRAND_FILES = ("brand/mamorimi-logo.svg", "brand/mamorimi-favicon.svg", "brand/mamorimi-touch.png")
INSTALLER_SOURCE = (
    "index.html",
    "check.html",
    LICENSE_PAGE,
    "README.md",
    *BRAND_FILES,
    "assets/certificate.js",
    "assets/phone.js",
    "assets/device.js",
    "assets/site.css",
    "assets/storage-check.js",
    "assets/ui.js",
)
DASHBOARD_GUIDE_IMAGES = (
    "settings-entry", "settings-open", "sensitivity",
    "placement-start", "placement-return", "placement-result",
    "debug-start", "debug-active", "telegram-controls",
    "notice-rules", "notice-activity", "notice-repeat", "notice-inactive", "notice-pause",
)
GUIDE_IMAGES = (
    *DASHBOARD_GUIDE_IMAGES,
    "board-select", "replace-confirmation", "setup-qr", "connection-mode",
    "dashboard-password", "wifi-settings", "copy-address", "save-and-start",
    "certificate-warning", "device-status", "saved-wifi", "register-bot",
    "choose-recipient", "start-bot", "test-message", "confirm-receipt",
    "registered", "telegram-apps-qr",
)
GUIDE_EN_IMAGES = (
    *DASHBOARD_GUIDE_IMAGES,
    "board-select", "replace-confirmation", "setup-qr", "connection-mode",
    "dashboard-password", "wifi-settings", "copy-address", "save-and-start",
    "certificate-warning", "certificate-advanced", "device-status", "saved-wifi",
    "register-bot", "choose-recipient", "test-message", "confirm-receipt", "registered",
)
GUIDE_PAGES = ("index.html", "en.html")
DATA_PAGES = ("data.html", "data-en.html")
GUIDE_SOURCE = (
    *GUIDE_PAGES, *BRAND_FILES, "guide.css", "guide.js", "LICENSE", "IMAGE_NOTICES.txt",
    *DATA_PAGES, "data.css", "day.js", "data.js", "images/placement.svg",
    *(f"images/{name}.png" for name in GUIDE_IMAGES),
    *(f"images/en/{name}.png" for name in GUIDE_EN_IMAGES),
)
WRITER_VENDOR = ("assets/vendor/esptool.js", "assets/vendor/qrcode.js")
LICENSE_MANIFEST = "licenses/manifest.json"
FIRMWARE_LICENSE_ADDITIONS = (
    "licenses/lwip-linked-notices.txt",
    "licenses/net80211-BSD-2-Clause.txt",
    "licenses/wpa-supplicant-linked-notices.txt",
    "licenses/xtensa-hal-MIT.txt",
)
BROWSER_SBOM = "SBOM.browser.cdx.json"
FIRMWARE_MANIFEST = "firmware/manifest.json"
SOURCE_ARCHIVE = "source/mamorimi-source.zip"
DASHBOARD = "experiments/c3-csi-live"
USB_RELEASE_DEFAULTS = "sdkconfig.usb-release"
STORAGE_CHECK = "tools/usb-storage-check"
DASHBOARD_MAIN = f"{DASHBOARD}/main/main.c"
DASHBOARD_LICENSE_NOTICE = (
    b"\n/* SPDX-License-Identifier: AGPL-3.0-only\n"
    b" * Copyright (c) 2026 riosagg\n"
    b" * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.\n"
    b" */\n"
)
TARGETS = ("esp32c3", "esp32s3")
BUILD_SOURCE = (
    f"{DASHBOARD}/CMakeLists.txt",
    f"{DASHBOARD}/main",
    f"{DASHBOARD}/partitions.csv",
    f"{DASHBOARD}/sdkconfig.defaults",
    *(f"{DASHBOARD}/sdkconfig.defaults.{target}" for target in TARGETS),
    *(f"{DASHBOARD}/dependencies.{target}.lock" for target in TARGETS),
    f"{STORAGE_CHECK}/CMakeLists.txt",
    f"{STORAGE_CHECK}/main",
    f"{STORAGE_CHECK}/ram.defaults",
)
FLASH_ADDRESSES = {
    "bootloader.bin": 0,
    "partition-table.bin": 0x8000,
    "mamorimi.bin": 0x10000,
}
# Explicitly include new sources even before their first commit. Never collect
# an entire working directory, which may contain local configuration or keys.
ADDITIONAL_SOURCE = (
    f"{DASHBOARD}/main/breath_math.h",
    f"{DASHBOARD}/main/detection_decision.c", f"{DASHBOARD}/main/detection_decision.h",
    f"{DASHBOARD}/main/calibration.c", f"{DASHBOARD}/main/calibration.h",
    f"{DASHBOARD}/main/debug_log.c", f"{DASHBOARD}/main/debug_log.h",
    f"{DASHBOARD}/main/dev_metrics.c", f"{DASHBOARD}/main/dev_metrics.h",
    f"{DASHBOARD}/main/dev_csi.c", f"{DASHBOARD}/main/dev_csi.h",
    f"{DASHBOARD}/main/telegram_log.c",
    f"{DASHBOARD}/main/measurement.c", f"{DASHBOARD}/main/measurement.h",
    f"{DASHBOARD}/main/csi_selector.c", f"{DASHBOARD}/main/csi_selector.h",
    f"{DASHBOARD}/main/measurement_probe.c", f"{DASHBOARD}/main/measurement_probe.h",
    f"{DASHBOARD}/main/local_update.c", f"{DASHBOARD}/main/local_update.h",
    f"{DASHBOARD}/partitions-local-update.csv", f"{DASHBOARD}/sdkconfig.local-update",
)
USB_TABLE_SHA256 = "86e2fd84a49715c99b23c3a8a65078fac312ea1117755bac39c969b37f00974b"
LOCAL_UPDATE_TABLE_SHA256 = "af9ac4e45130db8d08251ef0ef2a177291c3e9d281821a520f8346e4145ad254"
IDF_COMMIT = "4c2820d377d1375e787bcef612f0c32c1427d183"


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def checksums(files):
    return "".join(f"{sha256(data)}  {name}\n" for name, data in sorted(files.items())).encode()


def reference_files(path, release):
    data = path.read_bytes()
    if sha256(data) != release["archiveSha256"]:
        raise ValueError("Candidate archive SHA-256 does not match the pinned release.")

    with ZipFile(io.BytesIO(data)) as candidate:
        contents = {
            entry.filename: candidate.read(entry)
            for entry in candidate.infolist()
            if not entry.is_dir()
        }
    expected_sums = contents.pop("SHA256SUMS")
    if checksums(contents) != expected_sums:
        raise ValueError("Candidate archive contents do not match its SHA256SUMS.")

    manifest = json.loads(contents[FIRMWARE_MANIFEST])
    for manifest_field, value in (
        ("sourceCommit", release["sourceCommit"]),
        ("releaseCandidate", release["tag"]),
        ("firmwareVersion", release["firmwareVersion"]),
    ):
        if manifest[manifest_field] != value:
            raise ValueError(f"Candidate firmware manifest does not match {manifest_field}.")

    # Validate the reference ZIP but never ship its old firmware or manifest.
    included = {".nojekyll", *WRITER_VENDOR}
    for target in TARGETS:
        build = manifest["targets"][target]
        parts = build["parts"]
        if len(parts) != len(FLASH_ADDRESSES) or {
            part["name"]: part["address"] for part in parts
        } != FLASH_ADDRESSES:
            raise ValueError(f"Unexpected flash layout for {target}.")
        probe = build["storageCheck"]
        if probe["name"] != "storage-check.bin":
            raise ValueError(f"Unexpected RAM probe for {target}.")
        for part in [*parts, probe]:
            name = f"firmware/{target}/{part['name']}"
            binary = contents[name]
            if len(binary) != part["size"] or sha256(binary) != part["sha256"]:
                raise ValueError(f"Firmware size or SHA-256 mismatch for {name}.")

    writing = {name: contents[name] for name in included}
    writing.update(distribution_notices(contents, release["tag"]))
    firmware_sbom = json.loads(contents["SBOM.cdx.json"])
    metadata = firmware_sbom["metadata"]
    metadata["component"]["licenses"] = [{"license": {"id": "AGPL-3.0-only"}}]
    metadata["properties"] = [
        item for item in metadata["properties"]
        if item["name"] not in {"mamorimi:firmwareSourceCommit", "mamorimi:installerBaseArchiveSHA256"}
    ] + [
        {"name": "mamorimi:installerBaseArchiveSHA256", "value": release["archiveSha256"]},
        {"name": "mamorimi:additionalPermissions", "value": "LICENSE-EXCEPTION"},
    ]
    project_sbom = json.loads((ROOT / "SBOM.cdx.json").read_bytes())
    project_components = {item["bom-ref"]: item for item in project_sbom["components"]}
    firmware_sbom["components"] = [
        project_components[item["bom-ref"]] if item["bom-ref"] in {"lwip", "wpa", "xtensa"} else item
        for item in firmware_sbom["components"]
    ]
    writing["SBOM.cdx.json"] = (json.dumps(firmware_sbom, indent=2) + "\n").encode()
    return writing


def distribution_notices(contents, release_tag):
    manifest = json.loads(contents[LICENSE_MANIFEST])
    project_manifest = json.loads((ROOT / LICENSE_MANIFEST).read_bytes())
    project_entries = {row["file"]: row for row in project_manifest["files"]}
    manifest["files"].extend(project_entries[name] for name in FIRMWARE_LICENSE_ADDITIONS)
    browser = json.loads((INSTALLER / "browser-licenses.json").read_bytes())
    manifest["browserReviewed"] = browser["reviewed"]
    manifest["files"].extend(browser["files"])

    files = {}
    for row in manifest["files"]:
        name = row["file"]
        if (
            not re.fullmatch(r"licenses/[A-Za-z0-9._-]+", name)
            or name.endswith(("/.", "/..")) or name in files
        ):
            raise ValueError("Invalid or duplicate license manifest entry.")
        if name in FIRMWARE_LICENSE_ADDITIONS:
            notice = (ROOT / name).read_bytes()
        elif name in contents:
            notice = contents[name]
        else:
            notice = (INSTALLER / name).read_bytes()
        if sha256(notice) != row["sha256"]:
            raise ValueError(f"License SHA-256 mismatch for {name}.")
        files[name] = notice

    firmware, separator, _ = (ROOT / "THIRD_PARTY_NOTICES").read_text(encoding="utf-8").partition(
        "\n## G0/G2の書き込みページ\n"
    )
    if not separator:
        raise ValueError("Could not locate the separate G0/G2 notices.")
    browser_notices = (INSTALLER / "BROWSER_NOTICES.md").read_text(encoding="utf-8")
    files["THIRD_PARTY_NOTICES"] = f"{firmware.rstrip()}\n\n{browser_notices}".encode()
    files[LICENSE_MANIFEST] = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode()

    sbom = (INSTALLER / BROWSER_SBOM).read_bytes()
    if json.loads(sbom)["metadata"]["component"]["version"] != release_tag:
        raise ValueError("The browser SBOM does not match the pinned release.")
    files[BROWSER_SBOM] = sbom
    return files


def load_source(directory, paths):
    return {path: (directory / path).read_bytes() for path in paths}


def distribution_markdown(text):
    """Resolve repository links in the installer docs against the ZIP layout."""
    def target(match):
        name = match.group(1)
        if name == "docs/LICENSE":
            name = DOCS_LICENSE
        elif name == "docs/publication.md#ファームウェアのマニフェスト":
            name = FIRMWARE_MANIFEST
        elif name not in {"LICENSE", "LICENSE-EXCEPTION", "THIRD_PARTY_NOTICES",
                          "SOURCE.md", "SBOM.cdx.json", BROWSER_SBOM} and not name.startswith("licenses/"):
            raise ValueError(f"Missing distribution link mapping for {name}.")
        return f"]({name})"

    return re.sub(r"\]\((?:\.\./){1,2}([^)]+)\)", target, text)


def writer_source(distribution_url=None):
    files = load_source(INSTALLER / "site", INSTALLER_SOURCE)
    files["README.md"] = distribution_markdown(files["README.md"].decode()).encode()
    if distribution_url is not None:
        # The template already links to the public releases, including in local previews.
        page, count = re.subn(
            r'(<a\b[^<>]*\bid="distribution-link"[^<>]*\bhref=")[^"]*"',
            lambda match: match[1] + html.escape(distribution_url, quote=True) + '"',
            files["index.html"].decode("utf-8"),
        )
        if count != 1:
            raise ValueError("Expected exactly one GitHub distribution link.")
        files["index.html"] = page.encode("utf-8")
    return files


def license_link(path):
    return f'<a href="{html.escape(path)}">{html.escape(Path(path).name)}</a>'


def license_rows(notices, columns):
    rows = []
    linked_notices = set()
    for line in notices.splitlines():
        if not line.startswith("|"):
            continue
        cells = [cell.strip() for cell in line.strip("|").split("|")]
        if cells[0] in ("部品", "---"):
            continue
        if len(cells) != columns:
            raise ValueError(f"Unexpected license table row for {cells[0]}.")

        paths = re.findall(r"licenses/[A-Za-z0-9._-]+", cells[-1])
        if not paths:
            raise ValueError(f"No license document for {cells[0]}.")
        linked_notices.update(paths)

        component = re.sub(r"\[([^\]]+)\]\(https://[^)]+\)", r"\1", cells[0])
        row = [f'<th scope="row">{html.escape(component)}</th>']
        row.extend(f"<td>{html.escape(cell.replace('`', ''))}</td>" for cell in cells[1:-1])
        row.append(f'<td>{"<br>".join(license_link(path) for path in paths)}</td>')
        rows.append("          <tr>\n            " + "\n            ".join(row) + "\n          </tr>")
    if not rows:
        raise ValueError("No license table rows found.")
    return "\n".join(rows), linked_notices


def build_license_page(writing, version):
    notices = writing["THIRD_PARTY_NOTICES"].decode("utf-8")
    firmware, _, browser = notices.partition("\n## GitHub Pages installer\n")
    firmware_rows, firmware_notices = license_rows(firmware, 5)
    browser_rows, browser_notices = license_rows(browser, 4)
    listed = firmware_notices | browser_notices
    manifest = json.loads(writing[LICENSE_MANIFEST])
    originals = {row["file"] for row in manifest["files"]}
    missing = listed - originals
    if missing:
        raise ValueError(f"License table lists unpackaged documents: {', '.join(sorted(missing))}.")

    other_notices = "\n".join(f"        <li>{license_link(path)}</li>" for path in sorted(originals - listed))
    page = writing[LICENSE_PAGE].decode("utf-8")
    for marker, value in (
        ("{{ firmware_version }}", html.escape(version)),
        ("<!-- firmware license rows -->", firmware_rows),
        ("<!-- browser license rows -->", browser_rows),
        ("<!-- other license documents -->", other_notices),
    ):
        if page.count(marker) != 1:
            raise ValueError(f"Expected one license page marker {marker}.")
        page = page.replace(marker, value)
    return page.encode()


def usb_only_page(data):
    """Omit opt-in phone controls and upload code from shipped HTML and JS."""
    lines = []
    skipping = False
    for line in data.splitlines(keepends=True):
        marker = line.strip()
        if marker in (b"<!-- local-update -->", b"// local-update"):
            if skipping:
                raise ValueError("Nested local-update block.")
            skipping = True
        elif marker in (b"<!-- /local-update -->", b"// /local-update"):
            if not skipping:
                raise ValueError("Unexpected end of local-update block.")
            skipping = False
        elif not skipping:
            lines.append(line)
    if skipping:
        raise ValueError("Unclosed local-update block.")
    page = b"".join(lines).replace(b" firmwareUpdate ", b" ")
    if any(token in page for token in (b"firmwareUpdate", b"firmwareForm", b"/api/firmware/update",
                                        b"update-downloads-link", b"esp32c3-update", b"esp32s3-update")):
        raise ValueError("Phone update controls found in a USB-only page.")
    return page


def release_source(local_update):
    tracked = check_output(["git", "-C", str(ROOT), "ls-files", "-z", "--", *BUILD_SOURCE])
    paths = {name.decode() for name in tracked.split(b"\0") if name} | set(ADDITIONAL_SOURCE)
    if not local_update:
        paths.add(f"{DASHBOARD}/{USB_RELEASE_DEFAULTS}")
    sources = {}
    for name in sorted(paths):
        path = ROOT / name
        if path.resolve() != path:
            raise ValueError(f"Unexpected source link in {name}.")
        sources[name] = path.read_bytes()
    if not sources[DASHBOARD_MAIN].endswith(DASHBOARD_LICENSE_NOTICE):
        sources[DASHBOARD_MAIN] += DASHBOARD_LICENSE_NOTICE
    if not local_update:
        page = f"{DASHBOARD}/main/index.html"
        sources[page] = usb_only_page(sources[page])
    return sources


def run_build_command(command, *, cwd, description):
    result = run(command, cwd=cwd, stdout=PIPE, stderr=STDOUT, text=True)
    if result.returncode:
        raise ValueError(f"{description} failed.\n" + "\n".join(result.stdout.splitlines()[-28:]))


def idf_build(sdk, project, target, version, defaults):
    output = project / "build" / target
    run_build_command([
        sys.executable, str(sdk / "tools/idf.py"), "-B", str(output),
        f"-DIDF_TARGET={target}", f"-DPROJECT_VER={version}",
        f"-DSDKCONFIG={output / 'sdkconfig'}", f"-DSDKCONFIG_DEFAULTS={defaults}", "build",
    ], cwd=project, description=f"{target} build in {project.name}")
    return output


def build_firmware(writing, sources, version, signing_key):
    if "IDF_PATH" not in os.environ:
        raise ValueError("Activate ESP-IDF v5.4.1 before building the release.")
    sdk = Path(os.environ["IDF_PATH"]).resolve()
    if check_output(["git", "-C", str(sdk), "rev-parse", "HEAD"], text=True).strip() != IDF_COMMIT:
        raise ValueError("The release requires the pinned ESP-IDF v5.4.1 checkout.")
    key = signing_key.resolve(strict=True) if signing_key else None
    local_update = key is not None
    profile = "sdkconfig.local-update" if local_update else USB_RELEASE_DEFAULTS
    defaults = f"sdkconfig.defaults;{profile}"
    tag = f"dashboard-{version}"
    source_digest = sha256(checksums(sources))
    manifest = {
        "version": 1, "releaseCandidate": tag, "firmwareVersion": version,
        "espIdf": "v5.4.1", "espIdfCommit": IDF_COMMIT, "minimumFlashBytes": 4 * 1024 * 1024,
        "localUpdate": local_update, "sourceSha256": source_digest, "targets": {},
    }

    with TemporaryDirectory(prefix="mamorimi-release-build-") as scratch:
        project = Path(scratch)
        for name, data in sources.items():
            path = project / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)

        for target in TARGETS:
            app = idf_build(sdk, project / DASHBOARD, target, version, defaults)
            config = json.loads((app / "config/sdkconfig.json").read_bytes())
            if config["CSI_LIVE_LOCAL_UPDATE"] is not local_update:
                raise ValueError(f"Unexpected dashboard update setting for {target}.")
            if config.get("CSI_LIVE_DEV_METRICS") or config.get("FREERTOS_GENERATE_RUN_TIME_STATS"):
                raise ValueError(f"Development performance counters enabled for release on {target}.")
            if not local_update:
                if config.get("CSI_LIVE_IMPROVED_DETECTION") is not True:
                    raise ValueError(f"Improved detection is required for USB release on {target}.")
                if config.get("CSI_LIVE_USB_DEBUG_LOG") is not False:
                    raise ValueError(f"USB debug log commands must be disabled for release on {target}.")
            probe = idf_build(sdk, project / STORAGE_CHECK, target, version, "ram.defaults")
            partition_table = (app / "partition_table/partition-table.bin").read_bytes()
            if local_update:
                image = sign_image(sdk, app, key, target)
                selector = (app / "ota_data_initial.bin").read_bytes()
                if sha256(partition_table) != LOCAL_UPDATE_TABLE_SHA256 or selector != b"\xff" * 0x2000:
                    raise ValueError(f"Unexpected local update flash layout for {target}.")
            else:
                image = (app / "mamorimi_csi_live.bin").read_bytes()
                if sha256(partition_table) != USB_TABLE_SHA256 or not 0 < len(image) <= 0x200000:
                    raise ValueError(f"Unexpected USB flash layout or image size for {target}.")
                if b"/api/firmware/update" in image or b"firmwareForm" in image:
                    raise ValueError(f"Phone update support found in USB-only {target} firmware.")

            if any(key in image for key in (
                b"chipTempC", b"cpuPercent", b"csi-diag", b"MAMORIMI_CSI_DIAG",
                b"MAMORIMI_CSI_EVENT", b"csiCallbackTotal", b"dnsLatencyAvgMs",
            )):
                raise ValueError(f"Development USB metrics found in release firmware for {target}.")
            parts = []
            files = [
                ("bootloader.bin", 0, (app / "bootloader/bootloader.bin").read_bytes()),
                ("partition-table.bin", 0x8000, partition_table),
                ("mamorimi.bin", 0x10000, image),
            ]
            if local_update:
                files.append(("ota-data-initial.bin", 0x21b000, selector))
            for name, address, data in files:
                writing[f"firmware/{target}/{name}"] = data
                parts.append({"name": name, "address": address, "size": len(data), "sha256": sha256(data)})
            storage_probe = (probe / "mamorimi_storage_check.bin").read_bytes()
            writing[f"firmware/{target}/storage-check.bin"] = storage_probe
            manifest["targets"][target] = {
                "parts": parts,
                "storageCheck": {"name": "storage-check.bin", "size": len(storage_probe), "sha256": sha256(storage_probe)},
            }

    for name, label in ((BROWSER_SBOM, tag), ("SBOM.cdx.json", version)):
        sbom = json.loads(writing[name])
        sbom["metadata"]["component"]["version"] = label
        if name == "SBOM.cdx.json":
            sbom["metadata"]["properties"].append(
                {"name": "mamorimi:firmwareSourceSHA256", "value": source_digest}
            )
        writing[name] = (json.dumps(sbom, indent=2) + "\n").encode()
    writing[FIRMWARE_MANIFEST] = (json.dumps(manifest, indent=2) + "\n").encode()

    source_doc = writing["SOURCE.md"].decode()
    heading = "## 依存のソース / Upstream source"
    source_doc, separator, upstream = source_doc.partition(heading)
    if not separator:
        raise ValueError("Could not locate the upstream source instructions.")
    if local_update:
        source_doc = (INSTALLER / "SOURCE-LOCAL-UPDATE.md").read_text(encoding="utf-8")
    source_doc = source_doc.replace("{{ firmware_version }}", version).replace("{{ source_sha256 }}", source_digest)
    writing["SOURCE.md"] = distribution_markdown(f"{source_doc.rstrip()}\n\n{separator}{upstream}").encode()
    return tag


def sign_image(sdk, app, key, target):
    signed = app / "mamorimi-signed.bin"
    espsecure = [sys.executable, str(sdk / "components/esptool_py/esptool/espsecure.py")]
    run_build_command([
        *espsecure, "sign_data", "--version", "2", "--keyfile", str(key),
        "--output", str(signed), str(app / "mamorimi_csi_live.bin"),
    ], cwd=app, description=f"{target} signing")
    run_build_command([
        *espsecure, "verify_signature", "--version", "2", "--keyfile", str(key), str(signed),
    ], cwd=app, description=f"{target} signature verification")
    image = signed.read_bytes()
    if not 0 < len(image) <= 0x1e0000 or len(image) % 0x1000:
        raise ValueError(f"The signed {target} image does not fit in the update slots.")
    if image[-0x1000:-0x1000 + 2] != b"\xe7\x02":
        raise ValueError(f"The {target} firmware requires an RSA-3072 signature.")
    return image


def corresponding_source(writing, sources):
    sources.update({f"writer/{path}": writing[path] for path in (*INSTALLER_SOURCE, *PROJECT_LICENSE_FILES)})
    sources.update({name: data for name, data in writing.items() if name.startswith("licenses/")})
    root_docs = ("SOURCE.md", "THIRD_PARTY_NOTICES", "SBOM.cdx.json", BROWSER_SBOM, FIRMWARE_MANIFEST)
    sources.update({name: writing[name] for name in (*PROJECT_LICENSE_FILES, *root_docs)})

    # Only the source ZIP places these documents one level above the writer README.
    readme = writing["README.md"].decode("utf-8")
    for name in root_docs:
        readme = readme.replace(f"]({name})", f"](../{name})")
    sources["writer/README.md"] = readme.encode("utf-8")
    return archive(sources)


def https_url(value):
    try:
        parsed = urlsplit(value)
        if (
            parsed.scheme == "https" and parsed.hostname
            and parsed.username is None and parsed.password is None
            and not any(ch.isspace() or ord(ch) < 32 for ch in value)
        ):
            return value
    except ValueError:
        pass
    raise argparse.ArgumentTypeError("Use a fixed HTTPS URL without embedded credentials.")


def add_link(files, link_id, url, *, page_path="index.html", english_url=None):
    if url is None:
        return
    page = files[page_path].decode("utf-8")
    pattern = rf'<a\b[^<>]*\bid="{re.escape(link_id)}"[^<>]*>'
    links = list(re.finditer(pattern, page))
    if len(links) != 1 or re.search(r'\shref\s*=', links[0][0], re.IGNORECASE):
        raise ValueError(f"Expected an unconfigured link with id {link_id} in {page_path}.")
    link = links[0]
    attrs = f' href="{html.escape(url, quote=True)}"'
    if english_url:
        attrs += f' data-guide-en="{html.escape(english_url, quote=True)}"'
    page = f'{page[:link.end() - 1]}{attrs}>{page[link.end():]}'
    files[page_path] = page.encode()


def sibling_page(parsed, filename):
    if parsed.path.lower().endswith((".html", ".htm")):
        directory = parsed.path.rpartition("/")[0]
    else:
        directory = parsed.path.rstrip("/")
    return parsed._replace(path=f"{directory}/{filename}", fragment="")


def link_installer_and_guide(writing, guide, installer_url, guide_url):
    if not installer_url and not guide_url:
        installer_url, guide_url = "../writer/", "../guide/"
    if installer_url:
        installer = urlsplit(installer_url)
        params = [(k, v) for k, v in parse_qsl(installer.query, keep_blank_values=True) if k != "lang"]
        licenses = sibling_page(installer, LICENSE_PAGE)._replace(query="").geturl()
        for lang, page_path, data_path in zip(("ja", "en"), GUIDE_PAGES, DATA_PAGES, strict=True):
            localized = installer._replace(query=urlencode([*params, ("lang", lang)]))
            add_link(guide, "data-installer-link", localized._replace(fragment="install").geturl(),
                     page_path=data_path)
            for link_id, section in (("installer-link", "install"), ("update-installer-link", "usb-update"),
                                     ("address-installer-link", "dashboard-address")):
                add_link(guide, link_id, localized._replace(fragment=section).geturl(), page_path=page_path)
            add_link(guide, "release-licenses-link", licenses, page_path=page_path)
    if guide_url:
        japanese = urlsplit(guide_url)
        english = sibling_page(japanese, "en.html")
        add_link(writing, "data-link", sibling_page(japanese, DATA_PAGES[0]).geturl(),
                 english_url=sibling_page(japanese, DATA_PAGES[1]).geturl())
        for link_id, section in (("setup-guide-link", "wifi"), ("guest-wifi-guide-link", "guest-wifi"),
                                 ("guide-link", "telegram")):
            add_link(writing, link_id, japanese._replace(fragment=section).geturl(),
                     english_url=english._replace(fragment=section).geturl())


def archive(files):
    output = io.BytesIO()
    with ZipFile(output, "w", compression=ZIP_DEFLATED, compresslevel=9) as package:
        for name, data in sorted({**files, "SHA256SUMS": checksums(files)}.items()):
            entry = ZipInfo(name)
            entry.compress_type = ZIP_DEFLATED
            entry.create_system = 3
            entry.external_attr = (stat.S_IFREG | 0o644) << 16
            package.writestr(entry, data, compresslevel=9)
    return output.getvalue()


def release_archives(writing, guide, tag, *, cloudflare_pages=False):
    files = {
        f"mamorimi-usb-writer-{tag}-agpl.zip": archive(writing),
        "mamorimi-user-guide-ja.zip": archive(guide),
    }
    if cloudflare_pages:
        # Keep the two directories identical to the standalone ZIPs, including their checksums.
        site = load_source(INSTALLER / "pages", ("index.html", "404.html", "_redirects", "_headers"))
        for folder, contents in (("writer", writing), ("guide", guide)):
            site.update({f"{folder}/{name}": data for name, data in contents.items()})
            site[f"{folder}/SHA256SUMS"] = checksums(contents)
        files[f"mamorimi-cloudflare-pages-{tag.removeprefix('dashboard-')}.zip"] = archive(site)
    files["SHA256SUMS"] = checksums(files)
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("candidate", type=Path, help="pinned dashboard RC ZIP")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--cloudflare-pages", action="store_true",
                        help="also package the USB installer and guide together at /writer/ and /guide/")
    parser.add_argument("--local-update", metavar="ota-YYYYMMDD-NN", help="opt in to the separate phone-update test build")
    parser.add_argument("--signing-key", type=Path, help="RSA-3072 signing key for --local-update only")
    parser.add_argument("--installer-url", type=https_url, help="public USB writing page")
    parser.add_argument("--guide-url", type=https_url, help="public user guide")
    parser.add_argument("--distribution-url", type=https_url, help="GitHub release or downloads page")
    args = parser.parse_args()
    if bool(args.local_update) != bool(args.signing_key):
        parser.error("Specify --local-update and --signing-key together.")
    if args.local_update and not re.fullmatch(r"ota-[0-9]{8}-[0-9]{2}", args.local_update):
        parser.error("Use a version like ota-20261210-01.")
    if args.cloudflare_pages and (args.local_update or args.installer_url or args.guide_url):
        parser.error("--cloudflare-pages uses the USB build and relative links. Omit update and site URL options.")
    default_dir = "public-release-local-update" if args.local_update else "public-release-usb"
    output = args.output or ROOT / "build" / ("public-release-pages" if args.cloudflare_pages else default_dir)

    try:
        release = json.loads((INSTALLER / "release.json").read_text(encoding="utf-8"))
        writing = reference_files(args.candidate, release)
        writing.update(load_source(ROOT, ("LICENSE", "LICENSE-EXCEPTION")))
        writing["SOURCE.md"] = (INSTALLER / "SOURCE.md").read_bytes()
        if not re.fullmatch(r"usb-[0-9]{8}-[0-9]{2}", release["usbVersion"]):
            raise ValueError("Expected a USB release version like usb-20261211-01.")
        version = args.local_update or release["usbVersion"]
        sources = release_source(bool(args.local_update))
        tag = build_firmware(writing, sources, version, args.signing_key)
        writing.update(writer_source(args.distribution_url))
        if not args.local_update:
            for name in ("index.html", "assets/ui.js"):
                writing[name] = usb_only_page(writing[name])
        writing[LICENSE_PAGE] = build_license_page(writing, version)
        guide = load_source(ROOT / "user-guide", GUIDE_SOURCE)
        writing[DOCS_LICENSE] = guide["LICENSE"]
        guide["LICENSE-CODE"] = writing["LICENSE"]
        link_installer_and_guide(writing, guide, args.installer_url, args.guide_url)
        writing[SOURCE_ARCHIVE] = corresponding_source(writing, sources)

        files = release_archives(writing, guide, tag, cloudflare_pages=args.cloudflare_pages)
        output.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(prefix=".assemble-", dir=output) as staging:
            for name, data in files.items():
                (Path(staging) / name).write_bytes(data)
            for name in files:
                (Path(staging) / name).replace(output / name)
    except (BadZipFile, CalledProcessError, OSError, KeyError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")

    for name in files:
        print(output / name)


if __name__ == "__main__":
    main()
