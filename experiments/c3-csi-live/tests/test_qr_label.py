import importlib.util
import itertools
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

from PIL import Image
import zxingcpp

path=Path(__file__).resolve().parents[3]/"tools"/"qr-label.py"
spec=importlib.util.spec_from_file_location("qr_label",path)
qr=importlib.util.module_from_spec(spec)
with patch.object(sys, "path", [str(path.parent), *sys.path]):
    spec.loader.exec_module(qr)

class LabelTests(unittest.TestCase):
    def info(self):
        return dict(version=1,deviceId="012345abcdef",dashboardUrl="https://mimamori-012345abcdef.local/",ipUrl="https://192.168.1.123/",tlsSha256="ab"*32,wifiSaved=True,setupSsid="",setupPassword="")
    def decode(self,path):
        result=zxingcpp.read_barcode(Image.open(path));self.assertIsNotNone(result);return result.text
    def test_public_label_and_permissions(self):
        data=self.info()
        with tempfile.TemporaryDirectory() as tmp,patch("socket.socket",side_effect=AssertionError("network forbidden")):
            folder=qr.make_card(data,Path(tmp)/"device")
            self.assertEqual(self.decode(folder/"dashboard.png"),data["dashboardUrl"])
            self.assertEqual(self.decode(folder/"dashboard-ip.png"),data["ipUrl"])
            self.assertEqual(os.stat(folder).st_mode&0o777,0o700)
            for f in folder.iterdir():self.assertEqual(os.stat(f).st_mode&0o777,0o600)
            self.assertNotIn("setupPassword",json.loads((folder/"device.json").read_text()))
            self.assertIn(data["tlsSha256"],(folder/"card.html").read_text())
    def test_private_setup_codes(self):
        data=self.info();data.update(setupSsid="Mimamori-ABCDEF",setupPassword="09"*16)
        with self.assertRaises(ValueError):qr.validate(data)
        with tempfile.TemporaryDirectory() as tmp:
            folder=qr.make_card(data,Path(tmp)/"device",True)
            self.assertEqual(self.decode(folder/"setup-wifi.png"),"WIFI:T:WPA;S:Mimamori-ABCDEF;P:"+"09"*16+";;")
            self.assertEqual(self.decode(folder/"setup-page.png"),"http://192.168.4.1/")
            self.assertIn("Wi-Fiネットワークにログイン", (folder/"card.html").read_text())
            self.assertNotIn("setupPassword",(folder/"device.json").read_text())
    def test_localized_setup_card(self):
        data = self.info()
        data.update(setupSsid="Mimamori-ABCDEF", setupPassword="09" * 16)
        for language, caption in (("en", "Open setup"), ("zh-Hans", "打开设置"), ("es", "Abrir la configuración")):
            with tempfile.TemporaryDirectory() as tmp:
                folder = qr.make_card(data, Path(tmp)/"device", setup=True, language=language)
                self.assertEqual(self.decode(folder/"setup-page.png"), "http://192.168.4.1/?lang=" + language)
                self.assertEqual(self.decode(folder/"dashboard.png"), data["dashboardUrl"] + "?lang=" + language)
                self.assertEqual(self.decode(folder/"setup-wifi.png"), qr.wifi_payload(data["setupSsid"], data["setupPassword"]))
                card = (folder/"card.html").read_text()
                self.assertIn(caption, card)
                prompt = {"en": "Sign in to Wi-Fi network", "zh-Hans": "登录 Wi-Fi 网络", "es": "Iniciar sesión en la red Wi-Fi"}
                self.assertIn(prompt[language], card)

    def test_direct_wifi_qr_stays_private(self):
        data = self.info()
        data.update(dashboardUrl="https://mamorimi-012345abcdef.local/",
                    setupSsid="mamorimi-ABCDEF", setupPassword="09"*16,
                    directSsid="mamorimi-direct-abcdef", directPassword="12"*8)
        public = dict(data, setupSsid="", setupPassword="")
        with self.assertRaises(ValueError):
            qr.validate(public)
        with self.assertRaises(ValueError):
            qr.validate(dict(data, directSsid="mamorimi-direct-654321"), setup=True)
        with tempfile.TemporaryDirectory() as tmp:
            folder = qr.make_card(data, Path(tmp)/"device", setup=True)
            self.assertEqual(self.decode(folder/"direct-wifi.png"), qr.wifi_payload(data["directSsid"], data["directPassword"]))
            self.assertEqual(os.stat(folder/"direct-wifi.png").st_mode & 0o777, 0o600)
            self.assertNotIn("directPassword", json.loads((folder/"device.json").read_text()))
            self.assertIn("📱 スマホと直結", (folder/"card.html").read_text())

    def test_reject_foreign_urls_and_invalid_identity(self):
        for key,value in [("deviceId","../../outside"),("dashboardUrl","javascript:alert(1)"),("dashboardUrl","https://attacker.example/"),("tlsSha256","not a fingerprint"),("ipUrl","https://example.com/")]:
            data=self.info();data[key]=value
            with self.assertRaises(ValueError):qr.validate(data)
    def test_special_wifi_characters(self):
        self.assertEqual(qr.wifi_payload('a;b:c','d,e'),r'WIFI:T:WPA;S:a\;b\:c;P:d\,e;;')
    def test_mamorimi_card_and_serial_with_legacy_support(self):
        response=self.info();response.update(dashboardUrl="https://mamorimi-012345abcdef.local/",setupSsid="mamorimi-ABCDEF",setupPassword="09"*16)
        with tempfile.TemporaryDirectory() as tmp:
            folder=qr.make_card(response,Path(tmp)/"device",True)
            self.assertEqual(self.decode(folder/"dashboard.png"),response["dashboardUrl"])
            self.assertEqual(self.decode(folder/"setup-wifi.png"),qr.wifi_payload(response["setupSsid"],response["setupPassword"]))
        mismatched=dict(response,setupSsid="Mimamori-ABCDEF")
        with self.assertRaises(ValueError):qr.validate(mismatched,True)
        class Link:
            def __init__(self):self.requests=0
            def __enter__(self):return self
            def __exit__(self,*args):pass
            def reset_input_buffer(self):pass
            def flush(self):pass
            def write(self,data):self.requests+=1
            def read(self,size):
                return ("MAMORIMI_QR "+json.dumps(response)+"\r\n").encode() if self.requests>=2 else b"MAMORIMI_QR_ERROR setup_required\r\n"
        ticks=itertools.count(0,.25)
        with patch("serial.Serial",return_value=Link()),patch.object(qr.time,"monotonic",side_effect=lambda:next(ticks)):
            self.assertEqual(qr.read_serial("test-port",True),response)
    def test_refuse_output_symlink(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)/"link";folder.symlink_to(tmp,target_is_directory=True)
            with self.assertRaises(ValueError):qr.make_card(self.info(),folder)
    def test_storage_wait_is_read_only(self):
        cases = {"activation_required": "保存設定の保護", "reuse_required": "保存設定の保護",
                 "recovery_required": "EN／RESET"}
        for state, message in cases.items():
            with self.subTest(state=state), patch("serial.Serial") as serial:
                link = serial.return_value
                line = {"version": 1, "state": state}
                link.read.return_value = ("MAMORIMI_STORAGE " + json.dumps(line) + "\r\n").encode()
                with self.assertRaisesRegex(ValueError, message):
                    qr.read_serial("test-port", False)
                link.write.assert_called_once_with(b"\nqr-info\n")
    def test_serial_request_lost_during_boot(self):
        response = self.info()
        class BootingLink:
            def __init__(self):self.requests = 0
            def __enter__(self):return self
            def __exit__(self,*args):pass
            def reset_input_buffer(self):pass
            def flush(self):pass
            def write(self,data):self.requests += 1
            def read(self,size):
                return ("MIMAMORI_QR "+json.dumps(response)+"\r\n").encode() if self.requests >= 2 else b"booting\r\n"
        link = BootingLink()
        ticks = itertools.count(0, .25)
        with patch("serial.Serial",return_value=link),patch.object(qr.time,"monotonic",side_effect=lambda:next(ticks)):
            self.assertEqual(qr.read_serial("test-port",False),response)
        self.assertGreaterEqual(link.requests,2)
    def test_setup_waits_for_physical_button(self):
        response=self.info();response.update(setupSsid="Mimamori-ABCDEF",setupPassword="09"*16)
        class Link:
            def __init__(self):self.requests=0
            def __enter__(self):return self
            def __exit__(self,*args):pass
            def reset_input_buffer(self):pass
            def flush(self):pass
            def write(self,data):self.requests+=1
            def read(self,size):
                return ("MIMAMORI_QR "+json.dumps(response)+"\r\n").encode() if self.requests>=2 else b"MIMAMORI_QR_ERROR setup_required\r\n"
        link=Link();ticks=itertools.count(0,.25)
        with patch("serial.Serial",return_value=link),patch.object(qr.time,"monotonic",side_effect=lambda:next(ticks)):
            self.assertEqual(qr.read_serial("test-port",True),response)

class RepositoryGuardTests(unittest.TestCase):
    def info(self):
        return dict(version=1,deviceId="012345abcdef",dashboardUrl="https://mimamori-012345abcdef.local/",ipUrl="https://192.168.1.123/",tlsSha256="ab"*32,wifiSaved=True,setupSsid="",setupPassword="")
    def make_repo(self,tmp,git_file=False):
        repo=Path(tmp)/"repo";repo.mkdir()
        if git_file:(repo/".git").write_text("gitdir: /nowhere\n")
        else:
            (repo/".git").mkdir()
            (repo/".git"/"HEAD").write_text("ref: refs/heads/main\n")
        return repo
    def test_refuse_path_inside_repository_outside_secrets(self):
        for git_file in (False,True):
            with tempfile.TemporaryDirectory() as tmp:
                repo=self.make_repo(tmp,git_file)
                with self.assertRaises(ValueError) as raised:qr.repository_guard(repo/"docs"/"qr")
                self.assertIn("--allow-public-output",str(raised.exception))
    def test_refused_output_writes_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo=self.make_repo(tmp)
            target=repo/"docs"/"qr"
            with self.assertRaises(ValueError):qr.make_card(self.info(),target)
            self.assertFalse(target.exists())
            self.assertFalse((repo/"docs").exists())
    def test_allow_path_under_repository_secrets(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo=self.make_repo(tmp)
            target=repo/"secrets"/"qr"/"012345abcdef"
            self.assertEqual(qr.repository_guard(target),target.resolve())
            folder=qr.make_card(self.info(),target)
            self.assertEqual(folder,target.resolve())
            self.assertEqual(os.stat(folder).st_mode&0o777,0o700)
            self.assertTrue((folder/"card.html").is_file())
    def test_secrets_sibling_directory_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo=self.make_repo(tmp)
            with self.assertRaises(ValueError):qr.repository_guard(repo/"secrets-copy"/"qr")
            with self.assertRaises(ValueError):qr.repository_guard(repo/"secrets_backup"/"qr")
    def test_override_flag_allows_inside_repository(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo=self.make_repo(tmp)
            target=repo/"public"/"qr"
            with self.assertRaises(ValueError):qr.repository_guard(target)
            self.assertEqual(qr.repository_guard(target,True),target.resolve())
            folder=qr.make_card(self.info(),target,False,True)
            self.assertEqual(folder,target.resolve())
            self.assertTrue((folder/"card.html").is_file())
    def test_path_outside_any_repository_is_allowed(self):
        with tempfile.TemporaryDirectory() as tmp:
            target=Path(tmp)/"cards"/"012345abcdef"
            self.assertEqual(qr.repository_guard(target),target.resolve())
            self.assertEqual(qr.make_card(self.info(),target),target.resolve())

if __name__=="__main__":unittest.main()
