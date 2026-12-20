#!/usr/bin/env python3
"""基板ごとの Wi-Fi 設定ラベルと管理コードカードをオフラインで作る。"""

import argparse
import base64
import hashlib
import hmac
import os
from pathlib import Path
import subprocess

from qr_output import private_qr_output


SETUP_URL = "http://192.168.4.1/"
BASE32 = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"


def setup_credentials(key: bytes) -> tuple[str, str, str]:
    # firmware/main/g2_wifi_setup.c と同じ導出を行う。
    ap = hmac.digest(key, b"mimamori:g2:ap:v1", hashlib.sha256)
    admin = hmac.digest(key, b"mimamori:g2:admin:v1", hashlib.sha256)
    bits = int.from_bytes(admin[:10], "big")
    code = "".join(BASE32[(bits >> offset) & 31] for offset in range(75, -1, -5))
    return f"Mimamori-{ap[16:22].hex()}", ap[:16].hex(), code


def qr_data_uri(payload: str) -> str:
    # QR の資格情報は引数や標準出力に出さない。
    png = subprocess.run(
        ["qrencode", "-t", "PNG", "-l", "M", "-m", "4", "-s", "6", "-o", "-"],
        input=payload.encode("ascii"),
        capture_output=True,
        check=True,
    ).stdout
    return "data:image/png;base64," + base64.b64encode(png).decode("ascii")


def print_layout(ssid: str, ap_password: str, code: str) -> str:
    wifi_qr = qr_data_uri(f"WIFI:T:WPA;S:{ssid};P:{ap_password};;")
    url_qr = qr_data_uri(SETUP_URL)
    grouped_code = "-".join(code[i:i + 4] for i in range(0, len(code), 4))
    return f"""<!doctype html>
<html lang="ja">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Mimamori セットアップラベル</title>
<style>
  body {{ max-width: 42rem; margin: 1rem auto; padding: 1rem; font: 1rem/1.6 sans-serif; }}
  section {{ margin: 1rem 0; padding: 1rem; border: 1px solid #999; border-radius: .5rem; }}
  .qr {{ display: flex; flex-wrap: wrap; gap: 1.5rem; }}
  .qr div {{ max-width: 15rem; }}
  img {{ display: block; width: 10rem; height: auto; }}
  code {{ overflow-wrap: anywhere; }}
  .admin code {{ font-size: 1.4rem; font-weight: bold; }}
  @media print {{ .admin {{ break-before: page; }} }}
</style>
<section>
  <h1>Mimamori Wi-Fi 設定</h1>
  <p>本体の電源を入れ、スマホで順番に読み取ってください。</p>
  <div class="qr">
    <div>
      <h2>1. 本体の Wi-Fi につなぐ</h2>
      <img src="{wifi_qr}" alt="本体の Wi-Fi につなぐ QR コード">
      <p><code>{ssid}</code></p>
    </div>
    <div>
      <h2>2. 設定画面を開く</h2>
      <img src="{url_qr}" alt="設定画面を開く QR コード">
      <p><code>{SETUP_URL}</code></p>
    </div>
  </div>
  <p>次に、別紙の管理コードを入力してください。</p>
</section>
<section class="admin">
  <h1>Mimamori 管理コード</h1>
  <p><code>{ssid}</code></p>
  <p><code>{grouped_code}</code></p>
  <p>本体の設定画面を開くときに使います。このカードはラベルと離して保管してください。</p>
</section>
</html>
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--key-file", required=True, type=Path, help="基板専用の 32 バイト HMAC_UP 鍵")
    parser.add_argument("--out", required=True, type=Path,
                        help="新規出力する印刷用 HTML（リポジトリ内では secrets/ のみ）")
    args = parser.parse_args()
    try:
        output_path = private_qr_output(args.out.parent) / args.out.name
        with args.key_file.open("rb") as key_file:
            key = key_file.read(33)
        if len(key) != 32:
            parser.error("HMAC_UP 鍵は 32 バイトのバイナリで指定してください")
        page = print_layout(*setup_credentials(key))
        fd = os.open(output_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as output:
            output.write(page)
    except FileNotFoundError as error:
        if error.filename == "qrencode":
            parser.error("qrencode を PATH に追加してください")
        parser.error(str(error))
    except subprocess.CalledProcessError:
        parser.error("QR コードの生成に失敗しました")
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print("セットアップラベルと管理コードカードを生成しました。")


if __name__ == "__main__":
    main()
