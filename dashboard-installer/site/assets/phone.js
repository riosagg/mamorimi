import {bindCertificateCheck, parseReference} from './certificate.js?v=1';

const find = id => document.getElementById(id);
const source = find('from-computer');
let reference;
const check = bindCertificateCheck({
  enabled: () => Boolean(reference && source.checked),
  matches: value => reference.matches(value),
  language: () => reference.language,
});

function renderSteps() {
  check.reset();
  find('phone-steps').hidden = !source.checked || !reference;
  find('source-hint').hidden = source.checked;
}

function readQr() {
  reference = null;
  source.checked = false;
  renderSteps();
  const hash = window.location.hash;
  // Treat the link as untrusted. It can never supply a destination or a
  // pasted browser value. Drop its fragment before enabling the comparison.
  try {
    window.history.replaceState(null, '', window.location.pathname);
    if (window.location.protocol === 'https:' && window.top === window.self) {
      reference = parseReference(hash);
    }
  } catch { /* No safe handoff. Keep the computer path available. */ }
  find('phone-error').hidden = Boolean(reference);
  find('phone-check').hidden = !reference;
  if (!reference) return;
  document.documentElement.lang = reference.language;
  for (const el of document.querySelectorAll('[data-en]')) {
    el.dataset.ja ??= el.textContent;
    el.textContent = el.dataset[reference.language];
  }
  find('phone-home').hidden = reference.mode !== 'home';
  find('phone-direct').hidden = reference.mode !== 'direct';
}

source.addEventListener('change', renderSteps);
window.addEventListener('hashchange', readQr);
readQr();
