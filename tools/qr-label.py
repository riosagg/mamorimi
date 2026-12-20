#!/usr/bin/env python3
"""Create device QR cards locally; only --setup exports the private setup Wi-Fi QR."""
import argparse
import html
import ipaddress
import json
import os
from pathlib import Path
import re
import sys
import time

import qrcode
from qrcode.image.svg import SvgPathFillImage

from qr_output import private_qr_output


CARD_TEXT = {
    "ja": {
        "cardTitle": "mamorimi QRカード",
        "device": "機器",
        "home": "スマホを本体と同じ家庭LANにつなぎ、QRを読み取ってパスワードでログインします。",
        "setup": "初回は①で本体のWi-Fiにつなぎます。設定済みの本体は先にBOOTを5秒以上押して離します。Androidでは「Wi-Fiネットワークにログイン」の通知をタップしてください。通知が出ない場合は②で設定画面を開きます。「インターネットなし」でも接続を維持し、スマホのテザリングはオフにします。",
        "finish": "画面でパスワードと家庭の2.4 GHz Wi-Fiを設定します。",
        "choose": "画面で「🏠 家庭のWi-Fi（通常）」か「📱 スマホと直結（実験用）」を選びます。",
        "fallback": "名前で開かない場合は、BOOTで設定用Wi-Fiを開き、保存済みWi-Fiへの接続を確認して現在のIPから開けます。",
        "certificate": "初回は自己署名証明書の確認が必要です。接続先と下のSHA-256を確認してください。",
        "phone": "IPは変わる場合があります。名前で開けない場合は現在のIPを確認してください。スマホ自身の画面ではQRの再撮影をせず、下記のURLを開いてください。",
        "dashboard": "いつもの画面を開く",
        "dashboard-ip": "名前で開けない場合の現在のIP",
        "setup-wifi": "① 本体のWi-Fiにつなぐ",
        "setup-page": "② 設定画面を開く",
        "direct-wifi": "直結用Wi-Fiにつなぐ",
        "private": "本体の設定用Wi-Fiに接続します。このカードは非公開で保管してください。",
    },
    "en": {
        "cardTitle": "mamorimi QR card",
        "device": "Device",
        "home": "Connect your phone to the same home Wi-Fi as the device. Scan the QR code and log in with your password.",
        "setup": "Scan ① to join the device Wi-Fi. For a previously configured device, first hold BOOT for at least 5 seconds and release it. On Android, tap the “Sign in to Wi-Fi network” notification. If no notification appears, scan ② to open setup. Stay connected even if it says “No internet.” Turn off your phone’s hotspot.",
        "finish": "Set a password and your home 2.4 GHz Wi-Fi.",
        "choose": "Choose “🏠 Home Wi-Fi (standard)” or “📱 Direct to phone (experimental)” on the setup page.",
        "fallback": "If the device name doesn't work, open the setup Wi-Fi using BOOT, test the saved network and use the current IP address.",
        "certificate": "On first use, verify the self-signed certificate. Check the address and SHA-256 fingerprint below.",
        "phone": "The IP address can change. Check the current IP if the device name doesn't work. If you are viewing this card on your phone, open the link below.",
        "dashboard": "Open dashboard",
        "dashboard-ip": "Current IP if the name doesn't work",
        "setup-wifi": "① Join device Wi-Fi",
        "setup-page": "② Open setup",
        "direct-wifi": "Join direct Wi-Fi",
        "private": "Connects to the device setup Wi-Fi. Keep this card private.",
    },
    "zh-Hans": {
        "cardTitle": "mamorimi 二维码卡",
        "device": "设备",
        "home": "让手机与设备连接同一家庭 Wi-Fi，扫描二维码并使用密码登录。",
        "setup": "扫描 ① 连接设备 Wi-Fi。已设置过的设备请先按住 BOOT 至少 5 秒后松开。在 Android 上点按“登录 Wi-Fi 网络”通知。如果没有通知，请扫描 ② 打开设置。即使提示“无互联网”也请保持连接，并关闭手机热点。",
        "finish": "设置密码和家庭 2.4 GHz Wi-Fi。",
        "choose": "在设置页选择“🏠 家庭 Wi-Fi（常规）”或“📱 手机直连（实验用）”。",
        "fallback": "如果设备名称无法访问，请用 BOOT 打开设置 Wi-Fi，测试已保存的网络，再使用当前 IP 地址。",
        "certificate": "首次访问时请验证自签名证书，并核对地址和下方的 SHA-256 指纹。",
        "phone": "IP 地址可能变化。如果设备名称无法访问，请查看当前 IP。在手机上查看此卡时，可直接打开下方链接。",
        "dashboard": "打开仪表板",
        "dashboard-ip": "名称无法访问时使用当前 IP",
        "setup-wifi": "① 连接设备 Wi-Fi",
        "setup-page": "② 打开设置",
        "direct-wifi": "连接直连 Wi-Fi",
        "private": "用于连接设备设置 Wi-Fi。请妥善保管，勿公开。",
    },
    "es": {
        "cardTitle": "Tarjeta QR de mamorimi",
        "device": "Dispositivo",
        "home": "Conecta el teléfono al mismo Wi-Fi de casa que el dispositivo. Escanea el código QR e inicia sesión con tu contraseña.",
        "setup": "Escanea ① para conectarte al Wi-Fi del dispositivo. Si ya lo has configurado, mantén pulsado BOOT al menos 5 segundos y suéltalo. En Android, toca la notificación «Iniciar sesión en la red Wi-Fi». Si no aparece, escanea ② para abrir la configuración. Mantén la conexión aunque indique «Sin Internet» y desactiva el punto de acceso del teléfono.",
        "finish": "Configura una contraseña y el Wi-Fi de casa de 2,4 GHz.",
        "choose": "Elige «🏠 Wi-Fi de casa (normal)» o «📱 Conexión directa (experimental)» en la configuración.",
        "fallback": "Si el nombre del dispositivo no funciona, abre el Wi-Fi de configuración con BOOT, prueba la red guardada y usa la IP actual.",
        "certificate": "En el primer acceso, verifica el certificado autofirmado. Comprueba la dirección y la huella SHA-256 de abajo.",
        "phone": "La IP puede cambiar. Comprueba la IP actual si el nombre del dispositivo no funciona. Si ves esta tarjeta en el teléfono, abre el enlace de abajo.",
        "dashboard": "Abrir el panel",
        "dashboard-ip": "IP actual si el nombre no funciona",
        "setup-wifi": "① Conectar al Wi-Fi del dispositivo",
        "setup-page": "② Abrir la configuración",
        "direct-wifi": "Conectar al Wi-Fi directo",
        "private": "Conecta al Wi-Fi de configuración. Guarda esta tarjeta en privado.",
    },
}


def validate(info, setup=False):
    if info.get("version") != 1 or not re.fullmatch(r"[0-9a-f]{12}", str(info.get("deviceId", ""))):
        raise ValueError("機器情報の形式が違います")
    # Read cards from the current firmware and preserved legacy flash sets.
    brands = {"mamorimi": "mamorimi", "momorimi": "momorimi", "mimamori": "Mimamori"}
    expected = {"https://" + name + "-" + info["deviceId"] + ".local/" for name in brands}
    if info.get("dashboardUrl") not in expected or not re.fullmatch(r"[0-9a-f]{64}", str(info.get("tlsSha256", ""))):
        raise ValueError("URLまたは証明書の情報が違います")
    ip = info.get("ipUrl", "")
    if ip:
        match = re.fullmatch(r"https://([0-9.]+)/", ip)
        if not match or ipaddress.IPv4Address(match[1]).is_unspecified:
            raise ValueError("IPアドレスの形式が違います")
    if setup:
        prefix = next(value for name, value in brands.items() if info["dashboardUrl"].startswith("https://" + name + "-"))
        if not re.fullmatch(prefix + r"-[0-9A-F]{6}", str(info.get("setupSsid", ""))) or not re.fullmatch(r"[0-9a-f]{32}", str(info.get("setupPassword", ""))):
            raise ValueError("本体をBOOTで設定用Wi-Fiへ切り替えてから --setup を使ってください")
        if (info.get("directSsid") or info.get("directPassword")) and (
            info.get("directSsid") != "mamorimi-direct-" + info["deviceId"][-6:]
            or not re.fullmatch(r"[0-9a-f]{16}", str(info.get("directPassword", "")))
        ):
            raise ValueError("直結用Wi-Fiの機器情報の形式が違います")
    elif info.get("setupPassword") or info.get("directPassword"):
        raise ValueError("秘密を含む情報には --setup が必要です")
    return info


def wifi_payload(ssid, password):
    def escape(value):
        return "".join(("\\" if ch in '\\;,:"' else "") + ch for ch in value)
    return "WIFI:T:WPA;S:" + escape(ssid) + ";P:" + escape(password) + ";;"


def read_serial(port, setup, timeout=20):
    import serial
    link = serial.Serial(port=None, baudrate=115200, timeout=.2)
    link.dtr = False
    link.rts = False
    link.port = port
    with link:
        link.reset_input_buffer()
        command = b"\nqr-setup\n" if setup else b"\nqr-info\n"
        deadline = time.monotonic() + timeout
        next_request = 0
        buffer = bytearray()
        latest = None
        setup_needed = False
        while time.monotonic() < deadline:
            # Some USB bridges pulse reset when opened despite inactive DTR/RTS.
            # Retry the read-only request so that a command lost during boot is harmless.
            if time.monotonic() >= next_request:
                link.write(command)
                link.flush()
                next_request = time.monotonic() + 2
            buffer.extend(link.read(1024))
            if len(buffer) > 16384:
                buffer.clear()
            while b"\n" in buffer:
                line, _, rest = buffer.partition(b"\n")
                buffer = bytearray(rest)
                text = line.decode("utf-8", errors="replace").strip()
                if text.startswith("MAMORIMI_STORAGE "):
                    status = json.loads(text.split(" ", 1)[1])
                    state = status.get("state") if isinstance(status, dict) and status.get("version") == 1 else None
                    if state in ("activation_required", "reuse_required"):
                        raise ValueError("USB導入ページで保存設定の保護を確認してから、QRを読み出してください")
                    if state == "recovery_required":
                        raise ValueError("保存設定を読み込めません。EN／RESETを押してもう一度お試しください")
                if text.startswith(("MAMORIMI_QR_ERROR ", "MOMORIMI_QR_ERROR ", "MIMAMORI_QR_ERROR ")):
                    if setup and text in ("MAMORIMI_QR_ERROR setup_required", "MOMORIMI_QR_ERROR setup_required", "MIMAMORI_QR_ERROR setup_required"):
                        setup_needed = True
                        continue
                    raise ValueError("本体から機器情報を取得できませんでした。--setup は設定用Wi-Fiを開いてから実行してください")
                if text.startswith(("MAMORIMI_QR ", "MOMORIMI_QR ", "MIMAMORI_QR ")):
                    latest = json.loads(text.split(" ", 1)[1])
                    # Keep the fixed-name QR available offline, but give DHCP time
                    # to supply the useful fallback address after a bridge reset.
                    if setup or latest.get("ipUrl") or not latest.get("wifiSaved"):
                        return latest
        if latest is not None:
            return latest
        if setup_needed:
            raise ValueError("設定用Wi-Fiが開いていません。--setup の開始後20秒以内にBOOTを5秒以上押して離してください")
        raise ValueError("本体の応答を確認できません。ポートとファームを確認してください")


def repository_guard(path, override=False):
    """Use the private QR path unless the caller explicitly overrides it."""
    if override:
        return Path(path).resolve()
    try:
        return private_qr_output(path)
    except ValueError as error:
        raise ValueError(f"{error}公開の可能性がある場所へ書き出すには "
                         "--allow-public-output を明示してください。") from None


def private_write(path, data):
    if path.is_symlink():
        raise ValueError("出力先がシンボリックリンクです")
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | getattr(os, "O_NOFOLLOW", 0), 0o600)
    os.fchmod(fd, 0o600)
    with os.fdopen(fd, "wb") as stream:
        stream.write(data)


def make_card(info, folder, setup=False, override=False, language="ja"):
    info = validate(info, setup)
    text = CARD_TEXT[language]

    def link(url):
        return url + ("?lang=" + language if language != "ja" else "")

    folder = Path(folder)
    if folder.is_symlink():
        raise ValueError("出力先がシンボリックリンクです")
    folder = repository_guard(folder, override)
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    folder.chmod(0o700)
    codes = [("dashboard", link(info["dashboardUrl"]))]
    if info.get("ipUrl"):
        codes.append(("dashboard-ip", link(info["ipUrl"])))
    if setup:
        codes.extend([("setup-wifi", wifi_payload(info["setupSsid"], info["setupPassword"])),
                      ("setup-page", link("http://192.168.4.1/"))])
        if info.get("directSsid"):
            codes.append(("direct-wifi", wifi_payload(info["directSsid"], info["directPassword"])))
    cards = []
    for name, payload in codes:
        qr = qrcode.QRCode(error_correction=qrcode.constants.ERROR_CORRECT_M, box_size=10, border=4)
        qr.add_data(payload)
        qr.make(fit=True)
        svg = qr.make_image(image_factory=SvgPathFillImage).to_string()
        private_write(folder / (name + ".svg"), svg)
        import io
        png = io.BytesIO()
        qr.make_image(fill_color="black", back_color="white").save(png, format="PNG")
        private_write(folder / (name + ".png"), png.getvalue())
        if name == "direct-wifi":
            cards.append("<details><summary>" + html.escape(text[name]) + "</summary>" + svg.decode() + "</details>")
            continue
        caption = text["private"] if name == "setup-wifi" else payload
        cards.append("<section><h2>" + html.escape(text[name]) + "</h2>" + svg.decode()
                     + "<p>" + html.escape(caption) + "</p></section>")

    def paragraph(key):
        return "<p>" + html.escape(text[key]) + "</p>"

    title = html.escape(text["cardTitle"])
    address = html.escape(link(info["dashboardUrl"]), quote=True)
    setup_text = paragraph("setup") + paragraph("choose" if info.get("directSsid") else "finish") if setup else ""
    page = (f'<!doctype html><html lang="{language}"><meta charset=utf-8>'
            "<meta name=viewport content='width=device-width,initial-scale=1'>"
            '<meta http-equiv=Content-Security-Policy content="default-src \'none\'; style-src \'unsafe-inline\'; img-src \'self\' data:">'
            f"<title>{title}</title><style>body{{font:16px/1.5 system-ui;margin:2rem;color:#182831;background:#fff}}"
            "main{max-width:800px;margin:auto}section{break-inside:avoid;border:1px solid #999;padding:1rem;margin:1rem 0}"
            "svg{width:64mm;height:64mm;display:block}p{overflow-wrap:anywhere}code{font:12px monospace}</style><main>"
            f"<h1>{title}</h1><p>{html.escape(text['device'])} {html.escape(info['deviceId'])}</p>"
            + paragraph("home") + setup_text + paragraph("fallback") + paragraph("certificate")
            + "<p><code>" + info["tlsSha256"] + "</code></p>" + "".join(cards) + paragraph("phone")
            + f'<p><a href="{address}">{address}</a></p></main></html>')
    private_write(folder / "card.html", page.encode())
    # Only public metadata is saved alongside the card. The private QR itself stays in the protected folder.
    public = {key: info[key] for key in ["version", "deviceId", "dashboardUrl", "ipUrl", "tlsSha256"] if key in info}
    private_write(folder / "device.json", (json.dumps(public, ensure_ascii=False, indent=2) + "\n").encode())
    return folder


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--port")
    source.add_argument("--info", type=Path, help="USBで取得した機器情報JSON（オフライン生成用）")
    parser.add_argument("--setup", action="store_true", help="現地の設定用Wi-Fiを開いて非公開の初回カードも生成")
    parser.add_argument("--lang", choices=CARD_TEXT, default="ja", help="QR card language (default: ja)")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--allow-public-output", action="store_true",
                        help="リポジトリ内の secrets/ 以外へ書き出すことを明示的に許可する（通常は使わない）")
    args = parser.parse_args()
    try:
        if args.allow_public_output:
            print("警告: --allow-public-output により secrets/ 以外への出力を許可します。", file=sys.stderr, flush=True)
        if args.out:
            # Refuse before touching the serial port so a mistake costs no BOOT操作.
            repository_guard(args.out, args.allow_public_output)
        if args.setup and args.port:
            print("設定用Wi-Fiを待っています。必要なら今からBOOTを5秒以上押して離してください。", flush=True)
        info = json.loads(args.info.read_text()) if args.info else read_serial(args.port, args.setup)
        validate(info, args.setup)
        folder = args.out or Path(__file__).resolve().parents[1] / "secrets" / "qr" / info["deviceId"]
        folder = make_card(info, folder, args.setup, args.allow_public_output, args.lang)
        print("QRカード: " + str(folder / "card.html"))
        print("ダッシュボード: " + info["dashboardUrl"])
    except (ValueError, OSError, KeyError, json.JSONDecodeError) as error:
        parser.exit(1, str(error) + "\n")


if __name__ == "__main__":
    main()
