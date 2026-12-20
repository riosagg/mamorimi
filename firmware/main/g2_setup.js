"use strict";

const login = document.querySelector("#login");
const network = document.querySelector("#network");
const success = document.querySelector("#success");
const message = document.querySelector("#message");
const code = document.querySelector("#code");
const ssid = document.querySelector("#ssid");
const password = document.querySelector("#password");
const showPassword = document.querySelector("#show-password");
const loginButton = document.querySelector("#login-button");
const connectButton = document.querySelector("#connect-button");
const remaining = document.querySelector("#remaining");
const encoder = new TextEncoder();
const reconnectHelp = "スマホを本体の設定用 Wi-Fi につなぎ直し、このページを再読み込みしてください。";
const expiredHelp = "設定用 Wi-Fi の公開時間が終了しました。本体の BOOT ボタンを 5 秒押して離すと、設定を再開できます。";
let csrf = "";
let expiresAt = 0;

function announce(text = "", error = false) {
  message.textContent = text;
  message.hidden = !text;
  message.classList.toggle("error", error);
}

function showLogin(text = "") {
  login.hidden = false;
  network.hidden = true;
  success.hidden = true;
  csrf = "";
  code.value = "";
  password.value = "";
  announce(text, Boolean(text));
}

function updateRemaining() {
  const seconds = Math.max(0, Math.ceil((expiresAt - Date.now()) / 1000));
  remaining.textContent = seconds === 0 ? "設定用 Wi-Fi の公開時間が終了しました。" :
    `設定できる時間は残り約 ${Math.ceil(seconds / 60)} 分です。`;
}

function showStatus(status) {
  csrf = status.csrf;
  expiresAt = Date.now() + status.remaining_s * 1000;
  login.hidden = true;
  network.hidden = status.state === "saved";
  success.hidden = status.state !== "saved";
  updateRemaining();
  switch (status.state) {
    case "saved":
      announce();
      success.querySelector("h2").focus();
      break;
    case "connect_failed":
      announce("接続できませんでした。Wi-Fi 名とパスワードを確認し、もう一度お試しください。", true);
      break;
    case "save_failed":
      announce("Wi-Fi には接続できましたが、設定を保存できませんでした。もう一度お試しください。", true);
      break;
    default:
      announce();
  }
}

async function request(path, form, token) {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 4500);
  const options = {
    cache: "no-store",
    credentials: "same-origin",
    referrerPolicy: "same-origin",
    redirect: "error",
    signal: controller.signal,
  };
  if (form) {
    options.method = "POST";
    options.body = form;
    options.headers = { "Content-Type": "application/x-www-form-urlencoded" };
    if (token) options.headers["X-CSRF-Token"] = token;
  }
  try {
    const response = await fetch(path, options);
    return { ok: response.ok, status: response.status, data: await response.json() };
  } finally {
    clearTimeout(timeout);
  }
}

async function waitForResult() {
  connectButton.disabled = true;
  announce("接続を確認しています。画面が戻らない場合は、本体の設定用 Wi-Fi を選び直してください。");
  const deadline = Date.now() + 70000;
  try {
    while (Date.now() < deadline) {
      await new Promise((resolve) => setTimeout(resolve, 1200));
      try {
        const reply = await request("/api/wifi/status");
        if (reply.status === 401) {
          showLogin("管理コードをもう一度入力してください。");
          return;
        }
        if (reply.status === 410) {
          showLogin(expiredHelp);
          return;
        }
        if (reply.ok && reply.data.state !== "testing") {
          showStatus(reply.data);
          if (reply.data.state === "ready") {
            announce("接続試験を開始できませんでした。もう一度お試しください。", true);
          }
          return;
        }
      } catch {
        // 接続試験が終わるまで本体の HTTP サーバーは停止する。
      }
    }
    announce(reconnectHelp, true);
  } finally {
    connectButton.disabled = false;
  }
}

login.addEventListener("submit", async (event) => {
  event.preventDefault();
  const form = new URLSearchParams({ code: code.value });
  code.value = "";
  loginButton.disabled = true;
  announce("確認しています。");
  try {
    const reply = await request("/api/session", form);
    if (reply.ok) {
      showStatus(reply.data);
      if (reply.data.state === "testing") await waitForResult();
    } else if (reply.status === 429) {
      announce("入力回数の上限に達しました。1 分待ってからお試しください。", true);
    } else if (reply.status === 410) {
      announce(expiredHelp, true);
    } else {
      announce("管理コードを確認して、もう一度入力してください。", true);
    }
  } catch {
    announce(reconnectHelp, true);
  } finally {
    loginButton.disabled = false;
  }
});

function setPasswordVisible(visible) {
  password.type = visible ? "text" : "password";
  showPassword.textContent = visible ? "隠す" : "表示";
  showPassword.setAttribute("aria-pressed", String(visible));
}

showPassword.addEventListener("click", () => setPasswordVisible(password.type === "password"));

network.addEventListener("submit", async (event) => {
  event.preventDefault();
  const nameBytes = encoder.encode(ssid.value).length;
  const passwordBytes = encoder.encode(password.value).length;
  if (nameBytes < 1 || nameBytes > 32) {
    announce("Wi-Fi 名を 1〜32 バイトで入力してください。", true);
    return;
  }
  if ((passwordBytes < 8 || passwordBytes > 63) && !/^[0-9a-fA-F]{64}$/.test(password.value)) {
    announce("Wi-Fi パスワードは 8〜63 バイト、または 64 桁の 16 進数を入力してください。", true);
    return;
  }
  const form = new URLSearchParams({ ssid: ssid.value, password: password.value });
  password.value = "";
  setPasswordVisible(false);
  connectButton.disabled = true;
  announce("接続を確認しています。");
  let reply;
  try {
    reply = await request("/api/wifi/test", form, csrf);
  } catch {
    // 試験への切り替えで応答が途切れた場合も、結果を問い合わせる。
  } finally {
    form.delete("password");
  }
  if (!reply || reply.ok || reply.status === 409) {
    await waitForResult();
    return;
  }
  connectButton.disabled = false;
  if (reply.status === 401 || reply.status === 403) {
    showLogin("管理コードをもう一度入力してください。");
  } else if (reply.status === 410) {
    announce(expiredHelp, true);
  } else {
    announce("Wi-Fi 名とパスワードの入力を確認してください。", true);
  }
});

async function loadPage() {
  announce("設定画面を開いています。");
  try {
    const reply = await request("/api/wifi/status");
    if (reply.ok) {
      showStatus(reply.data);
      if (reply.data.state === "testing") await waitForResult();
    } else {
      showLogin(reply.status === 410 ? expiredHelp : "");
    }
  } catch {
    showLogin(reconnectHelp);
  }
}

setInterval(updateRemaining, 15000);
loadPage();
