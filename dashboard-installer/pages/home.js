// SPDX-License-Identifier: AGPL-3.0-only
document.documentElement.classList.add('js');
const nav = document.getElementById('navigation');
const menu = document.getElementById('menu');
const labels = document.documentElement.lang === 'en'
  ? { openMenu: 'Open menu', closeMenu: 'Close menu', closeDialog: 'Close' }
  : { openMenu: 'メニューを開く', closeMenu: 'メニューを閉じる', closeDialog: '閉じる' };
menu.hidden = false;
function expand(open) {
  nav.classList.toggle('open', open);
  menu.setAttribute('aria-expanded', String(open));
  menu.setAttribute('aria-label', open ? labels.closeMenu : labels.openMenu);
}
menu.addEventListener('click', () => {
  const open = !nav.classList.contains('open');
  expand(open);
  if (open) nav.querySelector('a').focus({preventScroll: true});
});
document.addEventListener('click', e => {
  if (!menu.contains(e.target)) expand(false);
});
document.addEventListener('focusin', e => {
  if (!e.target.closest('.mast')) expand(false);
});
document.addEventListener('keydown', e => {
  if (e.key === 'Escape' && nav.classList.contains('open')) {
    expand(false);
    menu.focus();
  }
});
matchMedia('(max-width:890px)').addEventListener('change', () => expand(false));

// Use ordinary disclosures when modal dialogs or JavaScript are unavailable.
if (typeof HTMLDialogElement !== 'undefined' && HTMLDialogElement.prototype.showModal) {
  for (const item of document.querySelectorAll('.features li[id]')) {
    const details = item.querySelector('details');
    const cover = details.querySelector('summary');
    const story = details.querySelector('.story');
    const trigger = document.createElement('button');
    trigger.type = 'button';
    trigger.className = 'cover';
    trigger.setAttribute('aria-labelledby', item.id + '-title');
    trigger.setAttribute('aria-describedby', item.id + '-intro');
    trigger.setAttribute('aria-haspopup', 'dialog');
    trigger.append(...cover.childNodes);

    const dialog = document.createElement('dialog');
    dialog.id = item.id + '-example';
    dialog.setAttribute('aria-labelledby', item.id + '-detail');
    trigger.setAttribute('aria-controls', dialog.id);
    const close = document.createElement('button');
    close.className = 'close';
    close.type = 'button';
    close.setAttribute('aria-label', labels.closeDialog);
    close.autofocus = true;
    const heading = document.createElement('div');
    heading.className = 'story-heading';
    const title = document.createElement('h3');
    title.id = item.id + '-detail';
    title.textContent = trigger.querySelector('strong').textContent;
    heading.append(trigger.querySelector('.spot').cloneNode(), title, close);
    dialog.append(heading, story);
    details.replaceWith(trigger, dialog);

    trigger.addEventListener('click', () => {
      dialog.showModal();
      dialog.scrollTop = 0;
    });
    close.addEventListener('click', () => dialog.close());
    dialog.addEventListener('click', event => {
      if (event.target !== dialog) return;
      const rect = dialog.getBoundingClientRect();
      if (event.clientX < rect.left || event.clientX > rect.right ||
          event.clientY < rect.top || event.clientY > rect.bottom) dialog.close();
    });
    dialog.addEventListener('close', () => trigger.focus({preventScroll: true}));
  }
}
