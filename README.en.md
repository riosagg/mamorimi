# mamorimi

[日本語](README.md) · **English**

**A Wi-Fi motion sensor for ESP32**

mamorimi is free, open-source software that helps you check in on family members who live elsewhere. An ESP32 connected to their home Wi-Fi measures changes in the radio signal. You can check for recent activity on your phone without using a camera or microphone.

[Setup guide](https://mamorimi.tooluu.co.uk/guide/en) · [USB installer](https://mamorimi.tooluu.co.uk/writer/?lang=en#install) · [Placement and test results](https://mamorimi.tooluu.co.uk/data/en/)

**v0.1.2 pre-release · USB build `usb-20261226-01`** · [Release files](https://github.com/riosagg/mamorimi/releases/tag/v0.1.2) · [Release notes and board tests (Japanese)](docs/releases/v0.1.2.md) · [Licenses and corresponding source](https://mamorimi.tooluu.co.uk/writer/licenses)

Version 0.1.2 fixes an issue that could stall setup on the ESP32-C3 after flashing over USB, before the QR code appeared. Detection and notification rules are unchanged.

## What can I do with mamorimi?

- Get [one alert each morning](https://mamorimi.tooluu.co.uk/guide/en#activity-alert) the first time someone crosses the path between the router and the ESP32.
- Get [an alert after 24 hours without detected activity](https://mamorimi.tooluu.co.uk/guide/en#inactivity-alert).
- Check for activity over the last six hours in [Telegram](https://mamorimi.tooluu.co.uk/guide/en#telegram).
- Use [Quick placement check](https://mamorimi.tooluu.co.uk/guide/en#placement-check) to adjust sensitivity for the room.

For best results, place the ESP32 and router on opposite sides of a path people often use. In [our test setup](https://mamorimi.tooluu.co.uk/data/en/), mamorimi detected movement in the living room even with a closed wooden sliding door about 3 cm thick between the devices.

> **Before you start**
>
> Agree with the person you’re checking on about who should receive alerts and when. mamorimi can miss movement, report activity in an empty room or fail to deliver an alert. Have another way to check on someone or call for help.

## Get started

You’ll need a supported board with at least 4 MiB of flash memory, a USB data cable, a computer running Chrome or Edge, and a phone. For Telegram alerts, the ESP32 needs a 2.4 GHz Wi-Fi network with internet access.

| Board | What we tested in v0.1.2 |
| --- | --- |
| **ESP32-C3 (recommended)** | We updated a configured C3 from v0.1 over USB. It kept its settings, reconnected to Wi-Fi and resumed sensing. We also confirmed that we could sign in on a phone and receive a reply from the Telegram bot. |
| **ESP32-S3 (experimental)** | We built the firmware and ran simulated USB tests. We haven’t tested this release on a physical S3. |

We used `esptool` for the C3 update. We haven’t tested browser-based flashing or first-time setup on a physical board with this release. [Test details (Japanese)](docs/releases/v0.1.2.md#確認した範囲)

If your router supports it, use a [guest network](https://mamorimi.tooluu.co.uk/guide/en#guest-wifi) isolated from your main network. To open the dashboard, your phone must be on the same network as the ESP32, and the router must allow the two devices to communicate.

### Install and verify the device

1. **On your computer**, connect the board by USB, open the [installer](https://mamorimi.tooluu.co.uk/writer/?lang=en#install) and select the board model. Read any prompts about erasing existing data or saving an encryption key. Once saved, the key cannot be erased or replaced. Keep the installer open until you’ve logged in.
2. **On your phone**, scan QR ① to join the ESP32 setup Wi-Fi. Choose **English** at the top of the setup page, select **Home Wi-Fi (standard)** and tap [buttons ① through ④ in order](https://mamorimi.tooluu.co.uk/guide/en#wifi). After you copy the dashboard address, stay on the ESP32 setup Wi-Fi until **④ Save Wi-Fi settings** finishes.
3. Reconnect your phone to the Wi-Fi network you just saved on the ESP32. Start [certificate verification](https://mamorimi.tooluu.co.uk/guide/en#certificate-warning) from **step 4** of the installer on your computer.
4. Once you see **Check OK** and the address matches, return to **the browser where you copied the certificate fingerprint**. Log in on the tab showing the device address. If either check fails, close the tab without entering your password.
5. Under **Device status**, look for **Monitoring** and **Receiving**, then [walk between the board and router to check the readings](https://mamorimi.tooluu.co.uk/guide/en#measure).

### Set up Telegram alerts

On the dashboard, open **Settings → Go to notification settings**. To receive messages in English, choose **English** under **Language for notifications and replies** and tap **Save language**.

Follow the [Telegram setup guide](https://mamorimi.tooluu.co.uk/guide/en#telegram) to register your bot and send a test notification. Once you receive it, tap **Confirm receipt and register** on the dashboard. Automatic alerts are off by default. [Choose and save your notification rules](https://mamorimi.tooluu.co.uk/guide/en#notification-rules). **Schedules use Japan Standard Time (JST, UTC+9).**

The [inactivity timer](https://mamorimi.tooluu.co.uk/guide/en#inactivity-alert) pauses when Wi-Fi drops or readings stop. If the device confirms recovery within five minutes, the timer resumes where it left off. A longer interruption or a restart resets it to zero. [What to do after a measurement interruption](https://mamorimi.tooluu.co.uk/guide/en#measurement-interrupted)

### Update the firmware

[Update via USB](https://mamorimi.tooluu.co.uk/guide/en#firmware-update) using a computer at the installation site. Save any debug logs you need as CSV files first. Restarting clears the logs and resets permission to download them through Telegram.

**Language settings** · [English](docs/languages.md#english) · [日本語](docs/languages.md#日本語) · [简体中文](docs/languages.md#简体中文) · [Español](docs/languages.md#español)

## Disclaimer

mamorimi is provided “as is”. Use it at your own discretion and risk.

The developers and distributors make no warranties, including any guarantee that mamorimi will work as expected, detect activity accurately or deliver alerts. They are not liable for damages arising from the use of mamorimi or the inability to use it. These limitations apply only to the extent permitted by law and are subject to any separate written agreement.

## Build the release

This release supports USB installation and updates only. The C3 and S3 firmware images use the same source and release settings, with a separate build for each board. The release excludes development diagnostics and experimental DNS and UDP settings.

To rebuild the distributed firmware, choose **Download corresponding source** in the [installer](https://mamorimi.tooluu.co.uk/writer/?lang=en), extract the ZIP and follow `SOURCE.md`. The public repository also includes experiments and test tools.

The [packaging guide (Japanese)](docs/publication.md) covers the combined Cloudflare Pages ZIP, the separate installer and bilingual guide ZIPs, and [how to verify the firmware manifest](docs/publication.md#ファームウェアのマニフェスト).

## Development

Use [ESP-IDF v5.5.7](docs/idf-version.txt). Keep local build settings, device-specific QR codes, Wi-Fi and Telegram credentials, and raw measurements private. Most of the development notes below are in Japanese.

| Component | What you’ll find |
| --- | --- |
| [Dashboard firmware](experiments/c3-csi-live/README.md) | Wi-Fi sensing, setup, encrypted storage and Telegram support for C3 and S3 |
| [Detection roadmap](docs/detection-roadmap.md) | Detection improvements, placement calibration, adaptation to changing conditions and hardware test goals |
| [USB installer](dashboard-installer/README.md) | Browser-based installation and device-specific QR codes |
| [User guide](user-guide/README.md) | Phone setup, placement, Telegram and image credits |
| [G0/G2 firmware](firmware/README.md) and [experimental installer](installer/README.md) | Tools for testing Wi-Fi channel state information (CSI) collection and initial setup |
| [Development status](docs/development-status.md) and [collaboration guide](docs/collaboration.md) | Hardware coverage, long-term tests and development workflow |

## Licenses

Copyright © 2026 riosagg.

- Original code is licensed under the [GNU AGPL v3](LICENSE), including the CSS and JavaScript for the installer, dashboard, user guide and technical pages. The C3/S3 dashboard firmware has a [linking exception](LICENSE-EXCEPTION) limited to the listed unmodified libraries in ESP-IDF v5.5.7. The published v0.1 release retains [its original exception](https://github.com/riosagg/mamorimi/blob/v0.1/LICENSE-EXCEPTION).
- Original documentation and images are licensed under the [MIT License](docs/LICENSE), including the READMEs, specifications, guide text and diagrams.
- Third-party libraries and assets retain their own licenses. See [third-party notices](THIRD_PARTY_NOTICES), the [firmware software bill of materials](SBOM.cdx.json), the [installer software bill of materials](dashboard-installer/SBOM.browser.cdx.json) and [licensing notes (Japanese)](docs/licensing.md).
