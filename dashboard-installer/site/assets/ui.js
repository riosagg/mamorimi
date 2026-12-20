import qrcode from './vendor/qrcode.js';
import {bindCertificateCheck, phoneLink, phoneReference} from './certificate.js?v=1';
import { DeviceError, loadManifest, readBoard, writeFirmware } from './device.js?v=5';

const ja = {
  storageChecking: '基板で暗号鍵と設定領域を確認しています。USBをつないだままお待ちください。',
  storageKeyIncompatible: 'この基板の暗号鍵の保存場所は別用途か、必要な保護を設定できない状態です。書き込みを中止しました。',
  storageOccupied: '以前のデータを安全に扱える構成か確認できず、書き込みを中止しました。この表示が出た場合は、基板の型番を添えて配布元にお問い合わせください。',
  factoryImpact: '今のソフトを上書きします。設定などの領域（{size}\u00a0KB）は消去され、元に戻せません。',
  factoryImpactEmpty: '今のソフトを上書きします。設定用の領域は空です。',
  factorySize: '消去する範囲は4\u00a0KB × {count}区画です。以前の設定や起動情報を保存する場所です。',
  factoryErase: '消去してmamorimiを書き込む',
  factoryReplace: 'mamorimiを書き込む',
  factoryPreparing: '同意した範囲を消去し、同じ基板でもう一度書き込み前の確認を行っています…',
  factoryPrepareFailed: '入れ替えの準備を完了できませんでした。以前のデータが一部消去されている可能性があります。USBを確認し、同じ基板で「USBを選んで書き込む」からやり直してください。',
  storageCheckFailed: '基板の保存領域を確認できず、書き込みを中止しました。USB接続を確認してください。',
  s3Hint: 'USB-UART端子を使います。端子が2つある場合は「UART」側です。',
  choosing: 'USBの一覧で基板の行をクリックし、「接続」を押してください。',
  downloading: 'ファームウェアを準備しています…',
  detecting: '本体とフラッシュ容量を確認しています…',
  writing: '書き込み中… USBをつないだままお待ちください。',
  verifying: '書き込んだ内容を確認しています…',
  restarting: '書き込み完了。本体を再起動しています…',
  reading: 'USBから本体情報を読み取っています…',
  ready: '本体専用QRができました。手順2へ進んでください。',
  updated: 'USB更新が完了しました。保存済みの設定を引き継ぎました。いつものダッシュボードを開き直し、計測をご確認ください。',
  storageUpdateOnly: '設定を引き継げる本体か確認できなかったため、書き込みを中止しました。初めて使う基板は「初めて書き込む」から進んでください。',
  setupRequired: '本体の番号を読み取りました。証明書の確認は手順4へ。初期設定のQRが必要な場合だけ、BOOTを8秒ほど押して離し、同じ基板をもう一度読み取ります。',
  cancelled: '操作を取り消しました。',
  unsupported: 'USBを使う操作は、パソコンの Chrome または Edge でこのページを開いてください。',
  insecure: 'USBを使う操作にはHTTPSでこのページを開いてください。',
  wrongDevice: '選んだ機種とUSBの本体が違います。機種とポートを確認してください。',
  protectedDevice: 'この本体ではフラッシュ暗号化またはセキュアブートが有効です。',
  flashCapacity: '4 MB以上のフラッシュ容量を確認できませんでした。',
  firmwareError: 'ファームウェアを取得または確認できません。ページを再読み込みしてください。',
  verificationError: '書き込みの照合に失敗しました。USBケーブルを確認し、もう一度書き込んでください。',
  serialError: 'USBと通信できません。端子を確認し、他のシリアルモニターを閉じてやり直してください。',
  boardTimeout: '本体の応答がありません。USB端子を確認し、EN／RESETを一度押してから読み直してください。',
  boardDisconnected: 'USB接続が切れました。本体をつなぎ直して、もう一度お試しください。',
  flashedReadError: '書き込みは完了しました。EN／RESETを一度押し、「書き込み済みの本体を読む」をお試しください。',
  ipReady: '現在のIPでダッシュボードQRを更新しました。',
  ipUnavailable: '家庭のWi-Fiで使うアドレスをまだ取得できません。本体が登録したWi-Fiにつながってから、もう一度読み取ってください。',
  replaceLayout: '今のソフトをmamorimiに上書きします。以前のソフトで使っていた設定やファイルは、利用できなくなることがあります。',
  storageEnable: '保存設定を保護します。本体のeFuseに暗号化用の鍵を保存する、一度限りの処理です。鍵の書き込みは取り消せません。続けますか？',
  storageReuse: '全消去後の本体に、以前の暗号化用の鍵を使って空の設定領域を作ります。この本体の設定を最初からやり直しますか？',
  storageWorking: '本体で保存設定を保護しています… USBをつないだままお待ちください。',
  storageSaved: '保存済みの設定を引き継ぎました。いつものダッシュボードを開いてください。',
  storageDeferred: '設定の保護を保留しました。「書き込み済みの本体を読む」から再開できます。',
  storageRecovery: '保存設定を読み込めません。EN／RESETで再起動し、必要なら同じファームウェアを全消去なしで書き直してください。',
  storageDowngrade: '本体に暗号化済みの設定があります。このファームウェアでは設定を引き継げません。',
  storageTestBuild: '設定暗号化の検証版',
  draftBuild: '草案ビルド',
};

const en = {
  storageChecking: 'Checking the key and settings area on your board. Keep the USB cable connected.',
  storageKeyIncompatible: 'The encryption key slot is in use or its protection is incompatible. Flashing stopped before writing.',
  storageOccupied: 'Flashing stopped because the existing data could not be handled safely. Contact the distributor with the board model and this message.',
  storageCheckFailed: 'The device storage check could not finish. Flashing stopped before writing. Check the USB connection.',
  title: 'Check in with mamorimi',
  titleLead: 'Check in with',
  titleEnd: 'mamorimi',
  intro: 'Use a computer and a USB data cable to install mamorimi or update your device.',
  begin: 'First installation',
  usbUpdate: 'Update via USB',
  usbUpdateHeading: 'Updating an existing device',
  usbVersion: 'Version to install',
  usbUpdateHow: 'Choose your board and click “Select USB and flash”. Monitoring and alerts pause during the update.',
  usbUpdateKeep: 'Only devices that can keep their settings will be updated. You can skip setup.',
  backToInstall: 'Go to first installation',
  usbFinish: 'Keep the USB cable connected until the update is complete. After the device restarts, check monitoring on your usual dashboard.',
  diagramRemoteUse: 'Alerts and status on the go',
  diagramAtHome: 'Open the dashboard on your home Wi-Fi',
  diagramHome: 'One or more ESP32 boards connect to your home router over 2.4 GHz Wi-Fi. Away from home, get alerts and check status on your phone via Telegram over the internet.',
  diagramHomeZone: 'Home',
  diagramAwayZone: 'Away',
  diagramOneOrMore: 'One or more',
  diagramRouter: 'Router',
  diagramPhone: 'Phone',
  diagramInternet: 'Internet',
  diagramWithoutRouter: 'No router needed · 1–2 ESP32 boards',
  diagramDirect: 'Connect your phone to the Wi-Fi broadcast by one ESP32. An optional second ESP32 can join the same network.',
  diagramOptional: 'Optional',
  diagramHost: 'Hosts Wi-Fi',
  diagramLiveView: 'Live dashboard',
  projectTitle: 'About mamorimi',
  projectAbout: 'mamorimi is free software for checking in on family from afar without a camera or microphone. Changes in home Wi-Fi signals give you an indication of indoor activity on your phone. You can also receive Telegram alerts.',
  projectData: 'Placement and test results',
  projectDistribution: 'GitHub downloads',
  projectPending: 'Coming soon',
  guideLink: 'Back to the Telegram notification guide',
  stepsLabel: 'Setup steps',
  write: 'Flash via USB',
  scan: 'Scan the QR codes',
  connect: 'Choose a connection',
  writeIntro: 'Connect your ESP32 to the computer with a USB data cable.',
  browserInfo: 'Use Chrome or Edge on your computer.',
  chooseBoard: 'Choose your board',
  c3Option: 'USB Serial/JTAG',
  s3Option: 'USB-UART',
  c3Hint: 'Use the board’s USB Serial/JTAG port.',
  s3Hint: 'Use the USB-UART port. On boards with two connectors, look for UART.',
  portGuide: 'When the browser lists USB devices, select your board (for example, “USB JTAG/serial debug unit” or “USB Single Serial”) and click “Connect”. Select the same board when reading its QR codes or IP address.',
  selectPort: 'Select USB and flash',
  alreadyInstalled: 'Read an installed device',
  installGuide: 'Keep USB connected after installation. On first setup, you’ll be asked to save a key to protect Wi-Fi settings. Scan QR ① with your phone in step 2 and keep this page open through step 4.',
  factoryGuide: 'New ESP32 boards may come with software already installed.',
  factoryTitle: 'Replace the current software with mamorimi?',
  factoryImpact: 'This overwrites the current software and erases {size}\u00a0KB used for settings or startup data. This cannot be undone.',
  factoryImpactEmpty: 'This overwrites the current software. The settings area is empty.',
  factorySize: 'The {count} × 4\u00a0KB sectors are used for settings or startup information.',
  factoryReuse: 'You can install other software over USB later.',
  factoryDetails: 'More details',
  factoryKey: 'After installation, you’ll be asked to save a key for Wi-Fi settings. Once saved, it cannot be erased or replaced.',
  factoryCancel: 'Cancel without installing',
  factoryErase: 'Erase and install mamorimi',
  factoryReplace: 'Install mamorimi',
  factoryPreparing: 'Erasing the approved sectors and checking the same board again…',
  factoryPrepareFailed: 'Preparation did not finish. Some previous data may already have been erased. Check the USB connection and choose “Select USB and flash” again with the same board.',
  progress: 'Flash progress',
  usbHelp: 'Trouble selecting USB?',
  usbHelpText: 'If you’re unsure which row is your board, unplug and reconnect it before flashing. Select the row that reappears. If the list stays empty, check the cable and connector, and close any open serial monitor.',
  bootHelpText: 'To enter flash mode manually, hold BOOT, press EN / RESET once, release BOOT, and retry.',
  scanIntro: 'Scan QR ① in your phone’s Wi-Fi settings to join the ESP32 setup Wi-Fi (mamorimi-…). Stay connected even if your phone says “No internet”.',
  setupGuide: 'Open the phone setup guide',
  deviceId: 'Device ID',
  setupWifi: 'QR ① ESP32 setup Wi-Fi',
  setupWifiQr: 'QR to join this device’s setup Wi-Fi',
  afterFlash: 'Appears when the device is ready',
  setupJoin: 'Choose “Join Wi-Fi”. On Android, tap “Sign in to Wi-Fi network” if it appears.',
  setupOpen: 'Backup QR ② — use only if setup doesn’t open',
  setupUrlQr: 'QR for the device setup page',
  setupLocal: 'On Android, select the device network in Wi-Fi settings and tap Sign in. If setup still doesn’t open, stay on that Wi-Fi and scan ②.',
  qrLoading: 'Preparing QR',
  privateQr: 'The setup and direct Wi-Fi QR codes contain this device’s Wi-Fi credentials.',
  toConnect: 'Once setup opens, go to step 3 ↓',
  scanHelp: 'Trouble scanning or opening the page?',
  scanHelpText: 'Frame one QR at a time or type the address from ②. Turn off your hotspot and stay connected to the device Wi-Fi if your phone says “No internet”.',
  setupWifiRetry: 'If ② still won’t open, check your phone’s Wi-Fi settings. If a feature that uses two Wi-Fi networks at once, such as “Dual Wi-Fi” or “Dual band Wi-Fi speed boost”, is on, turn it off temporarily. Rejoin the device Wi-Fi from ①. On Android, tap the “Sign in to Wi-Fi network” notification. If there’s no notification, scan ② again.',
  scanMobileHelp: 'If setup still won’t open, try turning off mobile data temporarily.',
  connectIntro: 'Choose a connection method on your phone’s setup page, then select the same option here.',
  home: 'Home Wi-Fi (standard)',
  direct: 'Direct to phone (experimental)',
  homeGuest: 'We recommend an isolated guest network',
  homeGuestReason: 'Restricting access to your home devices helps protect them if mamorimi has a security issue.',
  homeGuestGuide: 'How to set up guest Wi-Fi',
  homeDuring: 'Keep your phone on the ESP32 setup Wi-Fi until ④ finishes saving.',
  homeStep1: '① Choose a dashboard password of at least 12 characters and tap “Save password”.',
  homeStep2: '② Enter your router’s 2.4 GHz Wi-Fi name and password and tap “Test connection”.',
  homeStep3: '③ Tap “Copy address”. Don’t open it yet.',
  homeStep4: '④ On the same screen, tap “Save Wi-Fi settings”.',
  homeAfterSave: 'After saving, reconnect your phone to the router Wi-Fi you saved for the ESP32. Even if setup closes on your phone, continue to step 4 on this page.',
  findAddress: 'Find the address of a configured device',
  homeQr: 'QR for the home Wi-Fi dashboard',
  homeIp: 'Current dashboard address',
  homeIpHelp: 'If you lose the address or it changes after Wi-Fi setup, connect your board to the computer by USB. Click “Read current IP over USB” and select the same board.',
  homeScan: 'This QR opens the dashboard address. On first use, scan the verification QR in step 4 first.',
  refreshIp: 'Read current IP over USB',
  directSecond: 'Adding a second board?',
  directAdd: 'On the second board, choose “Add to existing direct Wi-Fi”. Join the first board’s direct Wi-Fi and note the second board’s address before saving.',
  directStep1: 'On the first board, save your dashboard password. Note the direct Wi-Fi name and password, then tap “Start Wi-Fi”.',
  directStep2: 'To check on your phone, reconnect to the internet after restart. Join direct Wi-Fi in step 4.',
  directStep3: 'For the first board, scan ① to join direct Wi-Fi. Stay connected without internet. Return to the check page and open the address shown under ②.',
  joinDirect: 'Join direct Wi-Fi',
  directPc: 'For the first board, connect your computer using the Wi-Fi name and password from step 3. Stay connected without internet and open the address under ②.',
  directWifi: '① Join direct Wi-Fi',
  directSaved: 'Choose the saved direct Wi-Fi network or join with the name and password you noted during setup.',
  directWifiQr: 'QR to join this device’s direct Wi-Fi',
  directOpen: '② Open the dashboard',
  directUrlQr: 'QR for the direct Wi-Fi dashboard',
  directNote: 'For a second board, skip ① and ②. Join the first board’s direct Wi-Fi and open the second board’s address. Keep the dashboard open while monitoring.',
  dashboardWifiHelp: 'Connected to Wi-Fi but the dashboard won’t open?',
  dashboardWifiCause: 'When a phone uses two Wi-Fi networks at once, its browser may try to reach the board over the other network and time out.',
  dashboardWifiSetting: 'Search for “dual” in your phone’s settings. If a feature such as “Dual Wi-Fi” is on, turn it off temporarily. The name and location vary by model. On some Xiaomi phones, go to Settings → Wi-Fi → Network acceleration → Dual band Wi-Fi speed boost.',
  dashboardWifiDirect: 'Rejoin the first board’s network starting with “mamorimi-direct-”. Open https://192.168.8.1/ for the first board or the address you saved for the second.',
  dashboardWifiHome: 'For home Wi-Fi, reconnect your phone to the router Wi-Fi you saved for the ESP32. On first use, open the verification page in step 4 before opening the saved address in a new tab.',
  dashboardWifiRestore: 'When you’re done, you can restore your phone’s previous Wi-Fi boost setting.',
  toCheck: 'Step 4 · Prepare to log in ↓',
  tlsHelp: 'Check device and log in',
  tlsIntro: 'Check on the device you will log in from. Do this the first time, when the certificate changes or whenever a warning appears.',
  backToMode: 'Change connection method ↑',
  tlsEmpty: 'Connect your board by USB. In step 1, choose “Read an installed device” and select the same board.',
  readAgain: 'Read the device fingerprint ↑',
  tlsReady: 'Device fingerprint received over USB.',
  checkWhere: 'Where will you log in?',
  checkPhone: 'Phone',
  checkComputer: 'Computer',
  checkLocal: 'The verification QR is unavailable here. Follow the steps below on this computer.',
  phoneQr: 'QR to check this device on your phone',
  scanCheck: 'Scan this QR with your phone camera',
  scanHome: 'After saving in ④, reconnect your phone to the router Wi-Fi and scan this QR. Keep the check page open and open the address from ③ in another tab.',
  scanDirect: 'Open the verification page first. For the first board, expand “Join direct Wi-Fi” and scan ①. For the second, join the first board’s direct Wi-Fi.',
  scanTrust: 'Only use the QR on your own computer. If you can’t open it, select Computer above.',
  tlsOpen: 'Connect this computer to the same Wi-Fi as the board. Open the saved address in a new tab or Firefox. Check the address matches.',
  tlsCopy: 'In Firefox, on the dashboard warning page, open Advanced → View Certificate. Under Fingerprints, copy only the complete SHA-256 value.',
  tlsReturn: 'Return here and press the button below. Never paste a password.',
  tlsPaste: 'Paste and check',
  tlsManual: 'Right-click or press and hold in this box, then choose Paste. The check runs automatically.',
  tlsNext: 'After login, open Device status. Look for Monitoring and Receiving.',
  tlsHint: 'The check runs on this computer. If you can’t verify the device, do not log in.',
  license: 'License',
  licenseException: 'Linking exception',
  correspondingSource: 'Download corresponding source',
  releaseLicenses: 'Licenses and dependencies',
  // local-update
  updateDownloads: 'Update files for phones',
  updateVersion: 'Release',
  updateUse: 'Choose the file for your board. Connect your phone to the same Wi-Fi as the device. Open Settings, then Update device, and select the downloaded file.',
  updateFirstUsb: 'To enable phone updates on a device for the first time, use step 1 to flash this release over USB.',
  // /local-update
  choosing: 'Click your board in the USB device list, then click “Connect”.',
  downloading: 'Preparing firmware…',
  detecting: 'Checking the device and flash capacity…',
  writing: 'Flashing… Keep the USB cable connected.',
  verifying: 'Verifying the data on the device…',
  restarting: 'Flash verified. Restarting the device…',
  reading: 'Reading device details over USB…',
  ready: 'Your device QR codes are ready. Continue with step 2.',
  updated: 'USB update complete. Your settings carried over. Reopen your usual dashboard and check that monitoring has resumed.',
  storageUpdateOnly: 'The installer could not verify that your settings would carry over. Nothing was written. For a new board, choose “First installation”.',
  setupRequired: 'Device fingerprint received. Go to step 4 to check the certificate. Only if you need the setup QR codes, hold BOOT for about 8 seconds, release it and read the same board again.',
  cancelled: 'Cancelled.',
  unsupported: 'Open this page in Chrome or Edge on a computer to use USB.',
  insecure: 'Open this page over HTTPS to use USB.',
  wrongDevice: 'The selected board and the device on USB differ. Check your board and port selection.',
  protectedDevice: 'This device has flash encryption or Secure Boot enabled.',
  flashCapacity: 'The device could not verify at least 4 MB of flash.',
  firmwareError: 'Could not download or verify the firmware. Reload this page and try again.',
  verificationError: 'Flash verification failed. Check your USB cable and try flashing again.',
  serialError: 'Could not communicate over USB. Check the connector and close any other serial monitor.',
  boardTimeout: 'The device did not respond. Check the connector, press EN / RESET once, and try reading again.',
  boardDisconnected: 'USB disconnected. Reconnect the device and try again.',
  flashedReadError: 'Flashing completed. Press EN / RESET once and try “Read an installed device”.',
  ipReady: 'The dashboard QR now uses the current IP.',
  ipUnavailable: 'The home Wi-Fi address is not available yet. Try reading it again after the device joins its saved Wi-Fi.',
  replaceLayout: 'This replaces the current software with mamorimi. Settings and files used by the previous software may become unavailable.',
  storageEnable: 'Protect the saved settings? This will permanently store an encryption key in the device’s eFuse. You only need to do this once.',
  storageReuse: 'Reuse this device’s encryption key after a full erase and start setup with an empty settings store?',
  storageWorking: 'Protecting saved settings on the device… Keep USB connected.',
  storageSaved: 'Your saved settings carried over. Open the dashboard as usual.',
  storageDeferred: 'Settings protection was postponed. Select “Read an installed device” to resume.',
  storageRecovery: 'Saved settings are unavailable. Press EN / RESET. If needed, reinstall the same firmware without erasing flash.',
  storageDowngrade: 'The device has encrypted settings. This firmware cannot carry them forward.',
  storageTestBuild: 'Settings encryption test build',
  draftBuild: 'Draft build',
};

const find = id => document.getElementById(id);
const jpMarkup = Object.fromEntries([...document.querySelectorAll('[data-i18n]')].map(node => [node.dataset.i18n, node.textContent]));
const jpLabels = Object.fromEntries([...document.querySelectorAll('[data-i18n-label]')].map(node => [node.dataset.i18nLabel, node.getAttribute('aria-label')]));
const languages = [...document.querySelectorAll('[data-language]')];
const guideLinks = [...document.querySelectorAll('a[data-guide-en]')].map(link => ({
  link, ja: link.getAttribute('href'), en: link.dataset.guideEn,
}));
const requestedLanguage = new URLSearchParams(window.location?.search).get('lang');
const usbButtons = ['install-button', 'already-button', 'ip-button'].map(find);
const setupUrl = find('setup-url').parentElement.querySelector('a').href;
const directUrl = find('direct-url').parentElement.querySelector('a').href;
const serialAvailable = window.isSecureContext && typeof navigator.serial?.requestPort === 'function';
const manifestRequest = loadManifest().catch(() => null);
let lang = 'ja';
let build = null;
let phase = null;
let ipPhase = null;
let deviceId = '', deviceFingerprint = '';
let reference = '';
let busy = false;
let writing = false;

function translate(key) {
  return (lang === 'en' ? en[key] : ja[key]) ?? jpMarkup[key] ?? jpLabels[key];
}

function setText(id, text, show = Boolean(text)) {
  const item = find(id);
  item.textContent = text;
  item.hidden = !show;
}

function selectedBoard() {
  return document.querySelector('input[name="board"]:checked').value;
}

function renderBoardHint() {
  const key = selectedBoard() === 'esp32c3' ? 'c3Hint' : 's3Hint';
  find('board-hint').dataset.i18n = key;
  setText('board-hint', translate(key));
}

function renderRelease() {
  if (typeof build?.firmwareVersion === 'string' && build.firmwareVersion) {
    setText('release-label', build.firmwareVersion);
    setText('usb-version-value', build.firmwareVersion);
    find('usb-version').hidden = false;
    return;
  }
  const label = translate(build?.localValidation ? 'storageTestBuild' : 'draftBuild');
  setText('release-label', build ? label + ' · ' + build.sourceCommit.slice(0, 7) : label);
}

// local-update
function renderUpdateDownloads() {
  if (build?.localUpdate !== true) return;
  for (const model of ['esp32c3', 'esp32s3']) {
    const link = find(model + '-update');
    link.href = `firmware/${model}/mamorimi.bin`;
    link.download = `mamorimi-${model}-${build.firmwareVersion}.bin`;
  }
  setText('update-version', build.firmwareVersion);
  find('updates').hidden = find('update-downloads-link').hidden = false;
}
// /local-update

function renderLanguage(next) {
  lang = next;
  document.documentElement.lang = lang;
  for (const node of document.querySelectorAll('[data-i18n]')) node.textContent = translate(node.dataset.i18n);
  for (const node of document.querySelectorAll('[data-i18n-label]')) node.setAttribute('aria-label', translate(node.dataset.i18nLabel));
  for (const button of languages) button.setAttribute('aria-pressed', String(button.dataset.language === lang));
  for (const {link, ja, en} of guideLinks) link.setAttribute('href', lang === 'en' ? en : ja);
  if (phase) setText('install-status', translate(phase));
  if (ipPhase) setText('ip-status', translate(ipPhase));
  check.refresh();
  renderCheckPath();
  renderRelease();
}

function drawQr(id, value) {
  const slot = find(id);
  const canvas = slot.querySelector('canvas');
  const placeholder = slot.querySelector('.qr-empty');
  canvas.hidden = !value;
  placeholder.hidden = Boolean(value);
  if (!value) {
    canvas.width = 1;
    canvas.height = 1;
    return;
  }
  const qr = qrcode(0, 'M');
  qr.addData(value);
  qr.make();
  const count = qr.getModuleCount();
  const cell = 10;
  const margin = 4;
  canvas.width = canvas.height = (count + margin * 2) * cell;
  const context = canvas.getContext('2d');
  context.fillStyle = '#fff';
  context.fillRect(0, 0, canvas.width, canvas.height);
  context.fillStyle = '#111';
  for (let row = 0; row < count; row++) {
    for (let column = 0; column < count; column++) {
      if (qr.isDark(row, column)) context.fillRect((column + margin) * cell, (row + margin) * cell, cell, cell);
    }
  }
}

function wifiPayload(ssid, password) {
  const escape = value => value.replace(/[\\;,:\"]/g, '\\$&');
  return 'WIFI:T:WPA;S:' + escape(ssid) + ';P:' + escape(password) + ';;';
}

function showLink(id, url) {
  const link = find(id);
  if (url) link.href = url;
  else link.removeAttribute('href');
  setText(id, url);
}

function homeIp(info) {
  if (!info?.wifiSaved || !info.ipUrl || info.ipUrl === 'https://0.0.0.0/') return '';
  if (typeof info.homeConnected === 'boolean') return info.homeConnected ? info.ipUrl : '';
  // Older firmware does not report the active mode. Exclude its known setup and direct addresses.
  return !info.setupSsid && ![directUrl, 'https://192.168.8.250/', 'https://192.168.4.1/'].includes(info.ipUrl) ? info.ipUrl : '';
}

function showHomeAddress(ip) {
  drawQr('home-url', ip);
  showLink('home-link', ip);
  find('home-result').hidden = !ip;
}

const check = bindCertificateCheck({
  enabled: () => !busy && Boolean(deviceFingerprint) && !find('check-computer').hidden,
  matches: value => value === deviceFingerprint,
  language: () => lang,
});

function renderCheckPath() {
  const direct = document.querySelector('input[name="mode"]:checked').value === 'direct';
  let link = '';
  if (reference) {
    try {
      link = phoneLink(reference, lang, direct);
      drawQr('phone-qr', link);
    } catch { link = ''; } // A long hosting path must not block USB or desktop verification.
  }
  if (!link) drawQr('phone-qr');
  const phone = Boolean(link) && document.querySelector('input[name="check-on"]:checked').value === 'phone';
  find('check-picker').hidden = !link;
  find('check-local').hidden = Boolean(link);
  find('check-phone').hidden = !phone;
  find('check-computer').hidden = phone;
  find('scan-home').hidden = direct;
  find('scan-direct').hidden = !direct;
  find('direct-codes').hidden = !direct;
  find('direct-codes').open = direct && !phone;
  find('direct-join-phone').hidden = !phone;
  find('direct-join-computer').hidden = phone;
}

function updateDevice(info, phoneCode = '') {
  reference = phoneCode;
  if (deviceId !== info?.deviceId || deviceFingerprint !== info?.tlsSha256) {
    drawQr('setup-wifi');
    drawQr('direct-wifi');
    setText('setup-ssid', '');
    setText('direct-ssid', '');
  }
  deviceId = info?.deviceId ?? '';
  deviceFingerprint = info?.tlsSha256 ?? '';
  find('device-id').hidden = !deviceId;
  setText('device-id-value', deviceId);
  if (info?.setupSsid) {
    drawQr('setup-wifi', wifiPayload(info.setupSsid, info.setupPassword));
    drawQr('direct-wifi', wifiPayload(info.directSsid, info.directPassword));
    setText('setup-ssid', info.setupSsid);
    setText('direct-ssid', info.directSsid);
  }

  showHomeAddress(homeIp(info));
  find('tls-empty').hidden = Boolean(deviceFingerprint);
  find('tls-ready').hidden = !deviceFingerprint;
  renderCheckPath();
}

function renderMode() {
  const direct = document.querySelector('input[name="mode"]:checked').value === 'direct';
  find('home-panel').hidden = direct;
  find('direct-panel').hidden = !direct;
  renderCheckPath();
}

function setBusy(on) {
  busy = on;
  if (on) {
    check.reset();
    find('resume-check').hidden = true;
  }
  find('check-picker').disabled = on;
  find('tls-paste').disabled = on;
  find('boards').disabled = on;
  for (const button of usbButtons) button.disabled = on || !serialAvailable;
}

function report(key, percent, tone = '') {
  const meter = find('flash-meter');
  meter.hidden = percent === undefined;
  if (percent !== undefined) meter.value = percent;
  const feedback = find('installation-feedback');
  feedback.hidden = false;
  feedback.dataset.tone = tone;
  if (phase !== key) setText('install-status', translate(key));
  phase = key;
}

function reportIp(key) {
  ipPhase = key;
  setText('ip-status', translate(key));
}

function confirmFactoryReplacement({eraseKiB}) {
  const dialog = find('factory-dialog');
  const impact = translate(eraseKiB ? 'factoryImpact' : 'factoryImpactEmpty');
  setText('factory-impact', impact.replace('{size}', String(eraseKiB)));
  setText('factory-size', eraseKiB ? translate('factorySize').replace('{count}', String(eraseKiB / 4)) : '');
  find('factory-details').open = false;
  setText('factory-accept', translate(eraseKiB ? 'factoryErase' : 'factoryReplace'));
  dialog.returnValue = '';
  dialog.showModal();
  return new Promise(resolve => {
    dialog.addEventListener('close', () => resolve(dialog.returnValue === 'replace'), {once:true});
  });
}

async function usbAction(action) {
  if (busy || !serialAvailable) return;
  const model = selectedBoard();
  const isIp = action === 'ip';
  const updateOnly = action === 'flash' && window.location?.hash === '#usb-update';
  let flashed = false;
  let attached = false;
  let storageAuthorized = false;
  setBusy(true);
  if (isIp) {
    showHomeAddress('');
    reportIp('choosing');
  }
  else report('choosing');
  try {
    const port = await navigator.serial.requestPort();
    attached = true;
    if (isIp) {
      // The same device may return only its public IP. Reveal its existing
      // private cards again only after updateDevice has matched the device ID.
      document.body.classList.add('checking-device');
      phase = null;
      find('installation-feedback').hidden = true;
    } else {
      updateDevice(null);
      ipPhase = null;
      setText('ip-status', '');
    }
    if (action === 'flash') {
      report('downloading');
      const manifest = await manifestRequest;
      if (!manifest) throw new DeviceError('firmwareError');
      writing = true;
      await writeFirmware(port, model, manifest, report, () => window.confirm(translate('replaceLayout')),
        confirmFactoryReplacement, {updateOnly});
      writing = false;
      flashed = true;
    }

    if (isIp) reportIp('reading');
    else report('reading');
    const info = await readBoard(port, !isIp && !updateOnly, flashed, status => {
      if (isIp || updateOnly) return false;
      const prompt = status === 'reuse_required' ? 'storageReuse' : 'storageEnable';
      if (!window.confirm(translate(prompt))) return false;
      storageAuthorized = true;
      writing = true;
      report('storageWorking');
      return true;
    }, {waitForIp:isIp});
    const phoneCode = await phoneReference(info.tlsSha256).catch(() => '');
    updateDevice(info, phoneCode);
    if (isIp) {
      reportIp(homeIp(info) ? 'ipReady' : 'ipUnavailable');
    } else if (info.setupSsid) {
      report('ready');
      find('setup-title').focus();
    } else if (flashed && info.wifiSaved) {
      report('updated');
    } else if (storageAuthorized && info.wifiSaved) {
      report('storageSaved');
    } else {
      report('setupRequired');
      find('resume-check').hidden = updateOnly;
    }
  } catch (error) {
    if (attached) updateDevice(null);
    const cancelled = !attached && (error.name === 'NotFoundError' || error.name === 'AbortError');
    const storageError = error.reason?.startsWith('storage');
    const key = storageError ? error.reason
      : cancelled ? 'cancelled' : flashed ? 'flashedReadError' : error.reason ?? 'serialError';
    if (isIp) reportIp(key);
    else report(key, undefined, key === 'cancelled' || key === 'storageDeferred' ? '' : 'error');
  } finally {
    document.body.classList.remove('checking-device');
    writing = false;
    setBusy(false);
  }
}

window.addEventListener('beforeunload', event => {
  if (writing) {
    event.preventDefault();
    event.returnValue = '';
  }
});
for (const button of languages) button.addEventListener('click', () => {
  const next = button.dataset.language;
  try { localStorage.setItem('mamorimi-installer-language', next); } catch {}
  if (requestedLanguage) {
    const url = new URL(window.location.href);
    url.searchParams.set('lang', next);
    window.history.replaceState(window.history.state, '', url);
  }
  renderLanguage(next);
});
find('boards').addEventListener('change', () => { check.reset(); renderBoardHint(); });
find('connection-picker').addEventListener('change', () => { check.reset(); renderMode(); });
find('check-picker').addEventListener('change', () => { check.reset(); renderCheckPath(); });
find('install-button').addEventListener('click', () => usbAction('flash'));
find('already-button').addEventListener('click', () => {
  // Reading setup QR codes needs the setup steps, even after a USB update.
  if (window.location?.hash === '#usb-update') window.location.hash = '#install';
  return usbAction('read');
});
find('ip-button').addEventListener('click', () => usbAction('ip'));
let savedLanguage;
try { savedLanguage = localStorage.getItem('mamorimi-installer-language'); } catch {}
const preferredLanguage = requestedLanguage === 'ja' || requestedLanguage === 'en'
  ? requestedLanguage : savedLanguage || navigator.language;
renderLanguage(preferredLanguage?.startsWith('en') ? 'en' : 'ja');
renderBoardHint();
renderMode();
setBusy(false);
if (!serialAvailable) report(window.isSecureContext ? 'unsupported' : 'insecure');
drawQr('setup-url', setupUrl);
drawQr('direct-url', directUrl);
manifestRequest.then(manifest => {
  build = manifest;
  renderRelease();
  // local-update
  renderUpdateDownloads();
  // /local-update
});
