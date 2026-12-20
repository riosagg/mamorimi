# 表示言語 / Languages

- [日本語](#日本語)
- [English](#english)
- [简体中文](#简体中文)
- [Español](#español)

## 日本語

初期設定画面とダッシュボードの上部で、日本語・英語・簡体字中国語・スペイン語を選べます。初回はブラウザの優先言語から選びます。画面で変更した言語はそのブラウザに保存され、初期設定からダッシュボードに進むリンクにも引き継がれます。

Telegramの通知と返信には「⚙️ 設定 → Telegram → 通知と返信の言語」で選んだ言語を使います。本体で言語を保存すると、テスト通知・自動通知・状態返信・遠隔設定に適用されます。初期値は日本語です。新しい言語の操作ボタンが必要なら、「Telegramから操作」の「操作ボタンを送る」を使います。

QRカードは `python3 tools/qr-label.py --port PORT --setup --lang ja` で作れます。英語は `en`、簡体字中国語は `zh-Hans`、スペイン語は `es` を指定します。通知時間帯と旅行モードの日時は日本時間（JST）で入力します。

## English

Follow the complete setup and Telegram walkthrough in the [English user guide](https://mamorimi.tooluu.co.uk/guide/en).

Choose **English** at the top of the setup page or dashboard. Your choice is saved in your browser. During first-time setup, set a device password, test and save your home 2.4 GHz Wi-Fi, then reconnect your phone to that network. [Check the certificate](https://mamorimi.tooluu.co.uk/guide/en#certificate-warning) before logging in. When you see “Check OK” and the address matches, return to the browser where you copied the fingerprint and log in on the dashboard tab.

To use English in Telegram, open **⚙️ Settings → Telegram**, select **English** under **Language for notifications and replies**, then choose **Save language**. Use **Send control buttons** under **Control from Telegram** to get a new set of buttons. Enter notification schedules and travel mode dates in Japan Standard Time (JST).

Generate a private setup QR card with `python3 tools/qr-label.py --port PORT --setup --lang en`. Use the Python environment with [the QR dependencies](../tools/requirements-qr.txt) installed. Keep the setup card private.

## 简体中文

在初始设置页面或仪表板顶部选择 **简体中文**。选择会保存在浏览器中。首次使用时，请设置设备密码，测试并保存家庭 2.4 GHz Wi-Fi。然后让手机重新连接家庭 Wi-Fi，再打开仪表板。

要让 Telegram 使用简体中文，打开 **⚙️ 设置 → Telegram**，在 **通知和回复的语言** 中选择 **简体中文**，再点击 **保存语言**。如需更新操作按钮，请进入 **通过 Telegram 操作**，点击 **发送操作按钮**。通知时段和旅行模式的恢复时间使用日本标准时间（JST）。

使用安装了 [二维码依赖](../tools/requirements-qr.txt) 的 Python 环境，运行 `python3 tools/qr-label.py --port PORT --setup --lang zh-Hans`，即可生成设置用二维码卡。请妥善保管此卡。

## Español

Elige **Español** en la parte superior de la página de configuración o del panel. Tu elección se guarda en el navegador. Durante la configuración inicial, elige una contraseña para el dispositivo, prueba y guarda el Wi-Fi de casa de 2,4 GHz. Después, conecta el teléfono a esa red y abre el panel.

Para usar español en Telegram, abre **⚙️ Ajustes → Telegram**, selecciona **Español** en **Idioma de las notificaciones y respuestas** y pulsa **Guardar idioma**. Para recibir los botones en español, pulsa **Enviar botones de control** dentro de **Control desde Telegram**. Introduce los horarios de notificación y las fechas del modo viaje en el horario de Japón (JST).

Genera una tarjeta QR con `python3 tools/qr-label.py --port PORT --setup --lang es` en el entorno de Python que contiene [las dependencias de QR](../tools/requirements-qr.txt). Guarda la tarjeta en privado.

## 翻訳の更新

画面の訳文は `experiments/c3-csi-live/main/locale_*.json` に置きます。画面の固定文言は `data-i18n`、動的な文言は `status` と `phrase` を使います。日本語の原文が辞書のキーです。補間用の `{name}` などは翻訳でも残します。

Telegramの文言は同じディレクトリの `telegram_messages.inc`、QRカードは `tools/qr-label.py` の `CARD_TEXT` で管理します。Telegramの書式文字列は、全言語で同じ `printf` 引数を使います。
