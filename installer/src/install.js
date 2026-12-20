import qrcode from "qrcode-generator";

import { installBoard } from "./device.js";
import { InstallError, SETUP_URL } from "./protocol.js";

const element = (id) => document.getElementById(id);
const intro = element("intro");
const connectButton = element("connect");
const status = element("status");
const progress = element("progress");
const confirmation = element("confirmation");
const confirmButton = element("confirm");
const cancelButton = element("cancel");
const done = element("done");
const installPanel = element("install-panel");
let decide;

function showStatus(text, error = false) {
  status.textContent = text;
  status.hidden = !text;
  status.classList.toggle("error", error);
}

function showProgress(text, ratio) {
  showStatus(text);
  progress.hidden = false;
  if (Number.isFinite(ratio)) {
    progress.value = Math.min(1, Math.max(0, ratio));
  } else {
    progress.removeAttribute("value");
  }
}

function requestConfirmation({ model, initialize }) {
  showStatus("");
  progress.hidden = true;
  confirmation.hidden = false;
  element("board-model").textContent = `${model} を準備します`;
  element("confirm-note").textContent = initialize
    ? "この基板に暗号鍵を一度だけ書き込みます。暗号鍵の書き込みは取り消せません。続けて Mimamori をインストールします。"
    : "基板の保護済みの鍵を使って Mimamori を書き込みます。既存の Wi-Fi 設定は引き継ぎます。";
  confirmButton.textContent = initialize ? "暗号鍵を準備して書き込む" : "この基板に書き込む";
  confirmButton.focus();
  return new Promise((resolve) => { decide = resolve; });
}

function answer(approved) {
  confirmation.hidden = true;
  const resolve = decide;
  decide = undefined;
  resolve?.(approved);
}

function qrImage(payload) {
  const qr = qrcode(0, "M");
  qr.addData(payload);
  qr.make();
  return qr.createDataURL(6, 24);
}

function showDone(result) {
  const wifi = qrImage(result.wifiQr);
  const page = qrImage(SETUP_URL);
  element("wifi-qr").src = wifi;
  element("setup-qr").src = page;
  element("network").textContent = result.network;
  element("admin-code").textContent = result.code;
  element("phone-steps").hidden = result.boot !== "setup";
  element("already-configured").hidden = result.boot === "setup";
  installPanel.hidden = true;
  done.hidden = false;
  element("done-title").focus();
}

async function connect() {
  connectButton.disabled = true;
  showStatus("");
  try {
    const port = await navigator.serial.requestPort();
    intro.hidden = true;
    const result = await installBoard(port, { progress: showProgress, confirm: requestConfirmation });
    if (result) showDone(result);
    else showStatus("書き込みをキャンセルしました。");
  } catch (error) {
    if (error.name === "NotFoundError") {
      showStatus("基板を選び直す場合は「ESP32 を接続」を押してください。");
    } else {
      showStatus(error instanceof InstallError ? error.message :
        "処理を完了できませんでした。USB 接続を確認し、シリアルモニターを閉じてから再試行してください。", true);
    }
  } finally {
    confirmation.hidden = true;
    progress.hidden = true;
    intro.hidden = false;
    connectButton.disabled = false;
  }
}

connectButton.addEventListener("click", connect);
confirmButton.addEventListener("click", () => answer(true));
cancelButton.addEventListener("click", () => answer(false));
element("another").addEventListener("click", () => {
  element("wifi-qr").removeAttribute("src");
  element("setup-qr").removeAttribute("src");
  element("network").textContent = "";
  element("admin-code").textContent = "";
  done.hidden = true;
  installPanel.hidden = false;
  showStatus("");
  connectButton.focus();
});

if (window.top !== window.self) {
  showStatus("書き込みページを単独のタブで開いてください。", true);
} else if (!isSecureContext || !["http:", "https:"].includes(location.protocol) || !navigator.serial) {
  showStatus("この書き込みページを HTTPS で開き、PC の Chrome または Edge を使ってください。", true);
} else {
  connectButton.disabled = false;
}
