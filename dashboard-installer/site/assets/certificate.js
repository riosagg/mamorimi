// The QR is a reference for a local comparison, never a successful check.
// A fresh salt keeps repeated USB reads from sharing a stable identifier.
const hex = bytes => Array.from(bytes, byte => byte.toString(16).padStart(2, '0')).join('');

async function digest(salt, fingerprint) {
  const input = new TextEncoder().encode(salt + ':' + fingerprint);
  return hex(new Uint8Array(await crypto.subtle.digest('SHA-256', input)));
}

export async function phoneReference(fingerprint) {
  if (!/^[a-f0-9]{64}$/.test(fingerprint) || window.location?.protocol !== 'https:') return '';
  const salt = hex(crypto.getRandomValues(new Uint8Array(16)));
  return salt + '.' + await digest(salt, fingerprint);
}

export function phoneLink(reference, language, direct) {
  if (!reference) return '';
  const url = new URL('check.html', window.location.href);
  if (url.protocol !== 'https:' || url.username || url.password) return '';
  url.hash = ['v1', language, direct ? 'direct' : 'home', reference].join('.');
  return url.href;
}

export function parseReference(hash) {
  const match = /^#v1\.(ja|en)\.(home|direct)\.([a-f0-9]{32})\.([a-f0-9]{64})$/.exec(hash);
  if (!match) return null;
  const [, language, mode, salt, expected] = match;
  return {language, mode, matches: async value => await digest(salt, value) === expected};
}

const messages = {
  ja: {
    tlsReading: '貼り付けを待っています…',
    tlsFallback: '📋 下の欄にブラウザーのSHA-256を貼り付けてください。',
    tlsInvalid: '⚠️ 証明書のSHA-256の値だけを、最初から最後までコピーしてください。',
    tlsMismatch: '⛔ 番号が一致しません。パスワードを入力せず、警告画面を閉じてください。',
    tlsError: '⛔ 確認できません。ログインせず、パソコンの手順4からやり直してください。',
    tlsMatch: '✅ 確認OK。アドレスも一致したら、番号をコピーしたブラウザーに戻ってログインします。',
  },
  en: {
    tlsReading: 'Waiting for paste…',
    tlsFallback: '📋 Paste the SHA-256 value from your browser into the box below.',
    tlsInvalid: '⚠️ Copy just the complete SHA-256 value from the certificate.',
    tlsMismatch: '⛔ No match. Close the warning page without entering your password.',
    tlsError: '⛔ Unable to check. Do not log in. Start again at step 4 on your computer.',
    tlsMatch: '✅ Check OK. If the address also matches, return to the browser you copied from and log in.',
  },
};

// Both paths use the same full-length comparison and clipboard safeguards.
export function bindCertificateCheck({enabled, matches, language}) {
  const find = id => document.getElementById(id);
  const input = find('tls-input'), result = find('tls-result'), manual = find('tls-manual');
  let revision = 0;
  function show(message) {
    result.dataset.state = message;
    result.textContent = message ? messages[language()][message] : '';
    find('tls-next').hidden = message !== 'tlsMatch';
    if (message === 'tlsMatch') manual.hidden = true;
  }
  function reset() {
    ++revision;
    input.value = '';
    manual.hidden = true;
    show('');
  }
  async function compare(text, ticket) {
    if (ticket !== revision || !enabled()) return;
    const value = text.length <= 512 ? text.replace(/[\t\n\r :-]/g, '').toLowerCase() : '';
    if (!/^[0-9a-f]{64}$/.test(value)) return show('tlsInvalid');
    let message;
    try {
      message = await matches(value) ? 'tlsMatch' : 'tlsMismatch';
    } catch {
      message = 'tlsError';
    }
    if (ticket === revision && enabled()) show(message);
  }
  find('tls-paste').addEventListener('click', async () => {
    if (!enabled()) return;
    reset();
    const ticket = revision;
    show('tlsReading');
    let text = '';
    try {
      text = await navigator.clipboard.readText();
    } catch { /* Native paste also works without clipboard read permission. */ }
    if (ticket !== revision || !enabled()) return;
    if (text) return compare(text, ticket);
    show('tlsFallback');
    manual.hidden = false;
    input.focus();
  });
  input.addEventListener('input', event => {
    const text = event.target.value;
    event.target.value = '';
    show('');
    return compare(text, ++revision);
  });
  window.addEventListener('pagehide', reset);
  reset();
  return {reset, refresh: () => show(result.dataset.state)};
}
