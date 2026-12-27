"""Check release packaging and navigation across the homepages, installer and guides."""

from datetime import datetime
from hashlib import sha256
from html.parser import HTMLParser
from io import BytesIO
import json
from pathlib import Path
from posixpath import normpath
import re
from runpy import run_path
import unittest
from urllib.parse import urljoin, urlsplit
from zipfile import ZipFile


builder = run_path(str(Path(__file__).resolve().parents[1] / "build-public-release.py"))


class Links(HTMLParser):
    def __init__(self, page):
        super().__init__()
        self.by_id = {}
        self.ids = set()
        self.targets = set()
        self.anchors = set()
        self.feed(page.decode())

    def handle_starttag(self, tag, attrs):
        values = dict(attrs)
        if "id" in values:
            self.ids.add(values["id"])
        for key in ("href", "src"):
            if values.get(key):
                self.targets.add(values[key])
        if tag == "a":
            if "href" in values:
                self.anchors.add(values["href"])
            if "id" in values:
                self.by_id[values["id"]] = values


class ReleaseNavigationTest(unittest.TestCase):
    tag = "dashboard-usb-20261219-01"
    site_name = "mamorimi-cloudflare-pages-usb-20261219-01.zip"

    @classmethod
    def setUpClass(cls):
        cls.writer_pages = builder["load_source"](builder["INSTALLER"] / "site", ("index.html", "check.html"))
        cls.guide_pages = builder["load_source"](builder["ROOT"] / "user-guide",
                                                builder["GUIDE_PAGES"] + builder["DATA_PAGES"])
        writing, guide = cls.linked_pages()
        # Include the real assets shared with the homepages, without loading all guide screenshots.
        guide.update(builder["load_source"](builder["ROOT"] / "user-guide",
                                            (*builder["BRAND_FILES"], "images/placement.svg")))
        writing.update(builder["load_source"](builder["INSTALLER"] / "site", ("licenses.html",)))
        cls.standalone = builder["release_archives"](writing, guide, cls.tag)
        cls.release = builder["release_archives"](writing, guide, cls.tag, cloudflare_pages=True)
        with cls.site() as site:
            cls.writer = Links(site.read("writer/index.html"))
            cls.guides = {name: Links(site.read("guide/" + name)) for name in cls.guide_pages}

    @classmethod
    def linked_pages(cls, installer_url=None, guide_url=None):
        # Link insertion replaces entries. Share only the original immutable bytes.
        writing, guide = cls.writer_pages.copy(), cls.guide_pages.copy()
        builder["link_installer_and_guide"](writing, guide, installer_url, guide_url)
        return writing, guide

    @classmethod
    def site(cls):
        return ZipFile(BytesIO(cls.release[cls.site_name]))

    def test_cloudflare_pages_preserves_standalone_archives(self):
        release = self.release.copy()
        self.assertEqual(set(release) - set(self.standalone), {self.site_name})
        self.assertEqual(release.pop("SHA256SUMS"), builder["checksums"](release))
        with self.site() as site:
            self.assertEqual(site.read("_redirects").splitlines(),
                             [b"/data/ /guide/data 302", b"/data/en/ /guide/data-en 302"])
            self.assertTrue({"/", "/en/", "/guide/", "/guide/en"} <= Links(site.read("404.html")).anchors)
            for folder, name in (("writer", f"mamorimi-usb-writer-{self.tag}-agpl.zip"),
                                 ("guide", "mamorimi-user-guide-ja.zip")):
                self.assertEqual(release[name], self.standalone[name])
                with ZipFile(BytesIO(self.standalone[name])) as part:
                    self.assertNotIn("_headers", part.namelist())
                    for path in part.namelist():
                        self.assertEqual(site.read(f"{folder}/{path}"), part.read(path))

    def test_cloudflare_homepages(self):
        sections = {"activity-alert", "inactivity-alert", "telegram-status", "notification-rules",
                    "telegram-family", "placement-check"}
        with self.site() as site:
            files = {name: site.read(name) for name in site.namelist() if name != "SHA256SUMS"}
            self.assertEqual(site.read("SHA256SUMS"), builder["checksums"](files))
        self.assertEqual({name for name in files if not name.startswith(("writer/", "guide/"))},
                         set(builder["PAGES_SOURCE"]))
        aliases = {"/data/": "guide/data.html", "/data/en/": "guide/data-en.html"}
        for lang, home, other, guide, data in (
            ("ja", "/", "/en/", "/guide/", "/data/"),
            ("en", "/en/", "/", "/guide/en", "/data/en/"),
        ):
            name = home.lstrip("/") + "index.html"
            html = files[name].decode()
            page = Links(files[name])
            with self.subTest(page=name):
                self.assertIn(f'<html lang="{lang}">', html)
                self.assertNotRegex(html.lower(), r'noindex|nofollow|http-equiv="refresh"|<style\b| style=')
                self.assertNotIn("mamorimi.tooluu.co.uk", html)
                self.assertTrue({other, guide, data, "/writer/licenses", f"/writer/?lang={lang}#install"}
                                <= page.anchors)
                self.assertEqual({a for a in page.anchors if a.startswith("/guide/") and "#" in a},
                                 {guide + "#" + section for section in sections})
                self.assertEqual(html.count('class="cover"'), 6)
                self.assertTrue({"/home.js", "/home.css", "/assets/morning-magazine.webp"}
                                <= {urlsplit(u).path for u in page.targets})
            for target in page.targets:
                url = urlsplit(urljoin(home, target))
                with self.subTest(page=name, target=target):
                    if url.netloc or url.scheme:
                        self.assertTrue(target.startswith("https://github.com/riosagg/mamorimi"))
                        continue
                    path = url.path.lstrip("/")
                    if url.path.endswith("/"):
                        path = aliases.get(url.path, path + "index.html")
                    elif "." not in path:
                        path += ".html"
                    self.assertIn(path, files)
                    if url.fragment:
                        self.assertIn(url.fragment, Links(files[path]).ids)
        self.assertIn(b'url("assets/feature-lines.svg")', files["home.css"])
        self.assertNotIn(b"<style", files["assets/feature-lines.svg"])

    def test_cloudflare_pages_security_headers(self):
        with self.site() as site:
            headers = site.read("_headers")
            self.assertIn(builder["checksums"]({"_headers": headers}), site.read("SHA256SUMS"))

        # Pages joins repeated headers unless a narrower rule first removes the old one.
        rules = {}
        for line in headers.decode().splitlines():
            if not line or line.startswith("#"):
                continue
            if not line[0].isspace():
                self.assertNotIn(line, rules)
                rules[line] = entries = []
            else:
                entries.append(line.strip())
        self.assertEqual(next(iter(rules)), "/*")
        common = rules["/*"]
        self.assertIn("! Access-Control-Allow-Origin", common)
        self.assertIn("X-Frame-Options: DENY", common)
        self.assertIn("X-Content-Type-Options: nosniff", common)
        self.assertIn("Referrer-Policy: no-referrer", common)
        self.assertIn("Cross-Origin-Opener-Policy: same-origin", common)
        self.assertIn("Cross-Origin-Resource-Policy: same-origin", common)
        self.assertIn("Strict-Transport-Security: max-age=86400", common)
        csp, = [entry.split(": ", 1)[1] for entry in common if entry.startswith("Content-Security-Policy: ")]
        directives = dict(item.split(" ", 1) for item in csp.split("; "))
        for name in ("script-src", "style-src", "img-src", "connect-src"):
            self.assertEqual(directives[name], "'self'")
        for name in ("default-src", "worker-src", "object-src", "base-uri", "form-action", "frame-ancestors"):
            self.assertEqual(directives[name], "'none'")

        writer = {"/writer/", "/writer/index.html"}
        check = {"/writer/check", "/writer/check.html"}
        self.assertEqual(set(rules), {"/*"} | writer | check)
        for path, entries in rules.items():
            with self.subTest(path=path):
                if path != "/*":
                    self.assertEqual(entries[:-1], ["! Permissions-Policy"])
                policy, = [entry.split(": ", 1)[1] for entry in entries if entry.startswith("Permissions-Policy: ")]
                features = dict(item.split("=") for item in policy.split(", "))
                for name in ("camera", "microphone", "geolocation", "display-capture", "payment", "hid", "usb", "clipboard-write"):
                    self.assertEqual(features[name], "()")
                self.assertEqual(features["serial"], "(self)" if path in writer else "()")
                self.assertEqual(features["clipboard-read"], "(self)" if path in writer | check else "()")

    def test_esp_idf_pins(self):
        root = builder["ROOT"]
        version = builder["IDF_VERSION"]
        self.assertRegex(version, r"^v\d+\.\d+\.\d+$")
        workflow = (root / ".github/workflows/build.yml").read_text(encoding="utf-8")
        images = re.findall(r"image: espressif/idf:(\S+)", workflow)
        self.assertGreaterEqual(len(images), 2)
        self.assertEqual(len(set(images)), 1)
        self.assertRegex(images[0], rf"^{re.escape(version)}@sha256:[0-9a-f]{{64}}$")
        for target in builder["TARGETS"]:
            lock = root / builder["DASHBOARD"] / f"dependencies.{target}.lock"
            self.assertIn(f"type: idf\n    version: {version[1:]}\n", lock.read_text(encoding="utf-8"))
        for name in ("SOURCE.md", "SOURCE-LOCAL-UPDATE.md"):
            text = (builder["INSTALLER"] / name).read_text(encoding="utf-8")
            self.assertIn(version, text)
            self.assertIn(builder["IDF_COMMIT"], text)

    def test_release_uses_current_sbom_and_notices(self):
        release = json.loads((builder["INSTALLER"] / "release.json").read_bytes())
        packaged = builder["distribution_notices"](release)
        sbom = json.loads(packaged["SBOM.cdx.json"])
        current = json.loads((builder["ROOT"] / "SBOM.cdx.json").read_bytes())
        self.assertEqual(sbom["components"], current["components"])
        self.assertIn({"name": "mamorimi:installerBaseArchiveSHA256", "value": release["archiveSha256"]},
                      sbom["metadata"]["properties"])
        files = set()
        for base, manifest in ((builder["ROOT"], "licenses/manifest.json"),
                               (builder["INSTALLER"], "browser-licenses.json")):
            for item in json.loads((base / manifest).read_bytes())["files"]:
                name = item["file"]
                with self.subTest(file=name):
                    self.assertNotIn(name, files)
                    files.add(name)
                    self.assertEqual(sha256(packaged[name]).hexdigest(), item["sha256"])
        self.assertEqual(files, {item["file"] for item in json.loads(packaged["licenses/manifest.json"])["files"]})

    def test_installer_documents_in_repository_and_archives(self):
        installer = builder["INSTALLER"]
        for name in ("SOURCE.md", "SOURCE-LOCAL-UPDATE.md", "site/README.md"):
            path = installer / name
            text = path.read_text(encoding="utf-8")
            packaged = builder["distribution_markdown"](text)
            with self.subTest(document=name):
                for link in re.findall(r"\]\(([^)]+)\)", text):
                    url = urlsplit(link)
                    if url.scheme or not url.path:
                        continue
                    self.assertTrue((path.parent / url.path).is_file(), link)
                for document in (*builder["PROJECT_LICENSE_FILES"], "THIRD_PARTY_NOTICES"):
                    self.assertIn(f"]({document})", packaged)
                self.assertNotIn("](../", packaged)
                if name == "SOURCE.md":
                    for license_file in ("mozilla-ca-source-notice.txt", "xtensa-hal-MIT.txt", "xtensa-MIT.txt"):
                        self.assertIn(f"](licenses/{license_file})", packaged)

    def test_writer_readme_in_corresponding_source(self):
        root = builder["ROOT"]
        release = json.loads((builder["INSTALLER"] / "release.json").read_bytes())
        writing = builder["distribution_notices"](release)
        writing.update(builder["writer_source"]())
        writing["SOURCE.md"] = (builder["INSTALLER"] / "SOURCE.md").read_bytes()
        writing["LICENSE-DOCS"] = (root / "user-guide/LICENSE").read_bytes()
        writing["firmware/manifest.json"] = b"{}"
        writing["licenses.html"] = builder["build_license_page"](writing, release["usbVersion"])
        self.assertIn("LICENSE-EXCEPTION", Links(writing["licenses.html"]).targets)
        root_docs = ("firmware/manifest.json", "SOURCE.md", "THIRD_PARTY_NOTICES",
                     "SBOM.cdx.json", "SBOM.browser.cdx.json")
        documents = (*root_docs, *builder["PROJECT_LICENSE_FILES"])
        original = writing["README.md"]
        source = builder["corresponding_source"](writing, {})
        self.assertEqual(writing["README.md"], original)
        with ZipFile(BytesIO(source)) as package:
            readme = package.read("writer/README.md").decode()
            for name in documents:
                with self.subTest(name=name):
                    link = f"../{name}" if name in root_docs else name
                    self.assertIn(f"]({name})", original.decode())
                    self.assertIn(f"]({link})", readme)
                    self.assertEqual(package.read(normpath(f"writer/{link}")), writing[name])

        writing[builder["SOURCE_ARCHIVE"]] = source
        archives = builder["release_archives"](writing, {}, self.tag, cloudflare_pages=True)
        permission = (root / "LICENSE-EXCEPTION").read_bytes()
        for name, prefix in ((f"mamorimi-usb-writer-{self.tag}-agpl.zip", ""), (self.site_name, "writer/")):
            with self.subTest(archive=name), ZipFile(BytesIO(archives[name])) as outer:
                self.assertEqual(outer.read(prefix + "LICENSE-EXCEPTION"), permission)
                with ZipFile(BytesIO(outer.read(prefix + builder["SOURCE_ARCHIVE"]))) as inner:
                    for path in ("LICENSE-EXCEPTION", "writer/LICENSE-EXCEPTION"):
                        self.assertEqual(inner.read(path), permission)

    def test_guide_local_references(self):
        # Check assets against the release file lists without compressing every PNG.
        files = {"/guide/" + name: builder["ROOT"] / "user-guide" / name for name in builder["GUIDE_SOURCE"]}
        files.update({"/writer/" + name: builder["INSTALLER"] / "site" / name for name in builder["INSTALLER_SOURCE"]})
        pages = {"/guide/" + name: page for name, page in self.guides.items()}
        pages["/writer/index.html"] = self.writer
        for name, guide in self.guides.items():
            for target in sorted(guide.targets):
                url = urlsplit(urljoin("/guide/" + name, target))
                if url.scheme or url.netloc:
                    continue
                with self.subTest(page=name, target=target):
                    path = url.path + ("index.html" if url.path.endswith("/") else "")
                    self.assertIn(path, files)
                    self.assertTrue(files[path].is_file(), path)
                    if url.fragment:
                        self.assertIn(path, pages)
                        self.assertIn(url.fragment, pages[path].ids)

    def test_home_setup_order(self):
        # The portal can close on reboot. Keep the same sequence in the installer
        # and both guides, including the switch back to the router after Save.
        writer = self.writer_pages["index.html"].decode()
        panel = writer.split('id="home-panel"', 1)[1].split('id="direct-panel"', 1)[0]
        self.assertEqual(re.findall(r'data-i18n="(homeDuring|homeStep\d+|homeAfterSave)"', panel),
                         ["homeDuring", "homeStep1", "homeStep2", "homeStep3", "homeStep4", "homeAfterSave"])
        english = (builder["INSTALLER"] / "site/assets/ui.js").read_text(encoding="utf-8")
        for page, labels, instructions in (
            ("index.html", ["パスワードを保存", "接続を確認", "アドレスをコピー", "Wi-Fi設定を保存"], panel),
            ("en.html", ["Save password", "Test connection", "Copy address", "Save Wi-Fi settings"], english),
        ):
            with self.subTest(page=page):
                wifi = self.guide_pages[page].decode().split('id="wifi"', 1)[1].split('id="measure"', 1)[0]
                self.assertEqual(re.findall(r'<(?:h4|figcaption><strong)>([①②③④] [^<]+)</', wifi),
                                 [f"{n} {label}" for n, label in zip("①②③④", labels)])
                for n, label in zip("①②③④", labels):
                    self.assertRegex(instructions, n + r"[^<\n]*" + re.escape(label))

    def test_neighboring_archives(self):
        writer = self.writer.by_id
        for link, section in (("setup-guide-link", "wifi"), ("guest-wifi-guide-link", "guest-wifi"),
                              ("guide-link", "telegram")):
            self.assertEqual(writer[link]["href"], "../guide/#" + section)
            self.assertEqual(writer[link]["data-guide-en"], "../guide/en.html#" + section)
            for name in builder["GUIDE_PAGES"]:
                self.assertIn(section, self.guides[name].ids)
        for page, lang in (("index.html", "ja"), ("en.html", "en")):
            links = self.guides[page].by_id
            for link, section in (("installer-link", "install"), ("address-installer-link", "dashboard-address"),
                                  ("update-installer-link", "usb-update")):
                self.assertEqual(links[link]["href"], f"../writer/?lang={lang}#{section}")
            self.assertEqual(links["release-licenses-link"]["href"], "../writer/licenses.html")

    def test_readers_can_open_the_published_pages(self):
        origin = "https://mamorimi.tooluu.co.uk"
        pages = {"/guide/": self.guides["index.html"], "/guide/en": self.guides["en.html"],
                 "/data/": self.guides["data.html"], "/writer/": self.writer,
                 "/writer/licenses": Links((builder["INSTALLER"] / "site/licenses.html").read_bytes())}
        for path in ("README.md", "docs/releases/v0.1.md", "docs/languages.md"):
            text = (builder["ROOT"] / path).read_text(encoding="utf-8")
            links = re.findall(r"\]\(([^)]+)\)", text)
            with self.subTest(path=path):
                self.assertFalse(any("user-guide/" in link and ".html" in link for link in links))
                if path != "docs/languages.md":
                    for route in pages:
                        self.assertIn(origin + route, links)
                for link in links:
                    if link.startswith(origin + "/"):
                        url = urlsplit(link)
                        self.assertIn(url.path, pages)
                        if url.fragment:
                            self.assertIn(url.fragment, pages[url.path].ids)

    def test_distribution_link(self):
        link = self.writer.by_id["distribution-link"]
        self.assertEqual(link["href"], "https://github.com/riosagg/mamorimi/releases")
        self.assertEqual(link["target"], "_blank")
        self.assertIn("noopener", link["rel"].split())
        override = "https://downloads.example/releases?edition=usb&lang=en"
        page = builder["writer_source"](override)["index.html"]
        self.assertEqual(Links(page).by_id["distribution-link"]["href"], override)

    def test_placement_and_data_navigation(self):
        link = self.writer.by_id["data-link"]
        self.assertEqual(link["href"], "../guide/data.html")
        self.assertEqual(link["data-guide-en"], "../guide/data-en.html")
        for lang, guide, data, other in (("ja", "index.html", "data.html", "data-en.html"),
                                         ("en", "en.html", "data-en.html", "data.html")):
            with self.subTest(lang=lang):
                self.assertIn(data, self.guides[guide].targets)
                page = self.guides[data]
                self.assertIn(other, page.targets)
                self.assertEqual(page.by_id["data-installer-link"]["href"], f"../writer/?lang={lang}#install")
                self.assertTrue({"day.js", "data.js", "data.css", "images/placement.svg"} <= page.targets)
                for section in ("placement-check", "activity-alert", "inactivity-alert", "debug-log"):
                    self.assertIn(f"{guide}#{section}", page.targets)
                self.assertIn("#overnight", page.targets)
                self.assertTrue({"readings", "overview", "plot", "overnight", "overnight-details",
                                 "wifi-recovery", "wifi-recovery-details", "alerts", "hourly",
                                 "measurements", "conditions"} <= page.ids)
                self.assertIn(f"{guide}#measurement-interrupted", page.targets)
        self.assertEqual(self.guides["data.html"].ids, self.guides["data-en.html"].ids)

    def test_overnight_readings(self):
        # The overnight sample is shorter than the exported log and the device uptime.
        for page in builder["DATA_PAGES"]:
            with self.subTest(page=page):
                section = self.guide_pages[page].decode().split('id="overnight"', 1)[1].split("</section>", 1)[0]
                start, end, night, morning = map(datetime.fromisoformat, re.findall(r'datetime="([^"]+)"', section))
                self.assertTrue(start < night < morning < end)
                self.assertEqual((end - start).total_seconds(), 43_156)
                seconds = (morning - night).total_seconds()
                self.assertEqual(seconds, 22_620)
                self.assertEqual(re.findall(r"<dd>([\d.]+%?)", section),
                                 [f"{22_595 / seconds:.2%}", f"{22_578 / seconds:.2%}", f"{223_525 / seconds:.2f}"])
                self.assertIn(f"{69_920 / 1024:.1f} KiB", section)

    def test_wifi_recovery_readings(self):
        # The router block, offline interval and full measurement pause are different.
        for page in builder["DATA_PAGES"]:
            with self.subTest(page=page):
                html = self.guide_pages[page].decode()
                overnight = html.split('id="overnight"', 1)[1].split("</section>", 1)[0]
                recovery = html.split('id="wifi-recovery"', 1)[1].split("</section>", 1)[0]
                self.assertIn("usb-20261219-01", overnight)
                self.assertIn("usb-20261220-01", recovery)
                self.assertIn(f"{69_880 / 1024:.1f} KiB", html.split('id="conditions"', 1)[1])
                durations = re.findall(r'<time datetime="PT(\d+)S">(\d+)\D+(\d+)\D+</time>', recovery)
                self.assertEqual([int(s) for s, _, _ in durations], [212, 249, 438, 475])
                for seconds, minutes, rest in durations:
                    self.assertEqual(divmod(int(seconds), 60), (int(minutes), int(rest)))

    def test_day_readings(self):
        # Validate the public aggregates without a private CSV or a network connection.
        guide = builder["ROOT"] / "user-guide"
        source = (guide / "day.js").read_text(encoding="utf-8")
        periods = json.loads(source.split("const readingPeriods = ")[1].strip().removesuffix(";"))
        rows = {}
        seconds = 0
        for period in periods:
            self.assertEqual(set(period), {"start", "last", "rows"})
            for i, row in enumerate(period["rows"]):
                minute = period["start"] // 60 + i
                self.assertNotIn(minute, rows)
                span = period["last"] if i == len(period["rows"]) - 1 else 60
                self.assertEqual(len(row), 6)
                self.assertTrue(all(type(v) is int and v >= 0 for v in row))
                self.assertTrue(0 < row[2] <= span and 0 < row[5] <= span)
                rows[minute] = row
                seconds += span
        self.assertEqual((len(rows), seconds), (1361, 81574))
        self.assertEqual(set(range(531, 1978)) - rows.keys(), set(range(1172, 1258)))
        self.assertEqual([sum(row[i] for row in rows.values()) for i in (1, 4)], [43, 33])
        for page in builder["DATA_PAGES"]:
            centers = re.findall(rb'data-minute="(\d+)"', self.guide_pages[page])
            self.assertEqual(list(map(int, centers)), [720, 1151, 1617, 1908])
            for center in map(int, centers):
                self.assertTrue(all(minute in rows for minute in range(center - 5, center + 10)))
        self.assertEqual(rows[1151], [197, 1, 60, 176, 5, 60])
        self.assertEqual(rows[1617][1::3], [0, 1])

    def test_separate_sites(self):
        installer = "https://writer.example/mamorimi/index.html?ref=guide&lang=ja#old"
        for path in ("/setup/", "/setup", "/setup/index.html"):
            with self.subTest(path=path):
                writing, guide = self.linked_pages(installer, "https://guide.example" + path + "?v=1#old")
                writer = Links(writing["index.html"]).by_id
                english = Links(guide["en.html"]).by_id
                self.assertEqual(writer["setup-guide-link"]["href"], "https://guide.example" + path + "?v=1#wifi")
                self.assertEqual(writer["guide-link"]["data-guide-en"], "https://guide.example/setup/en.html?v=1#telegram")
                self.assertEqual(writer["data-link"]["href"], "https://guide.example/setup/data.html?v=1")
                self.assertEqual(writer["data-link"]["data-guide-en"], "https://guide.example/setup/data-en.html?v=1")
                self.assertEqual(Links(guide["data-en.html"]).by_id["data-installer-link"]["href"],
                                 "https://writer.example/mamorimi/index.html?ref=guide&lang=en#install")
                self.assertEqual(english["address-installer-link"]["href"],
                                 "https://writer.example/mamorimi/index.html?ref=guide&lang=en#dashboard-address")
                self.assertEqual(english["release-licenses-link"]["href"],
                                 "https://writer.example/mamorimi/licenses.html")

    def test_only_one_site_configured(self):
        writing, _ = self.linked_pages(installer_url="https://writer.example/")
        self.assertNotIn("href", Links(writing["index.html"]).by_id["setup-guide-link"])
        self.assertNotIn("href", Links(writing["index.html"]).by_id["data-link"])
        _, guide = self.linked_pages(guide_url="https://guide.example/")
        self.assertNotIn("href", Links(guide["en.html"]).by_id["installer-link"])
        self.assertNotIn("href", Links(guide["data.html"]).by_id["data-installer-link"])


if __name__ == "__main__":
    unittest.main()
