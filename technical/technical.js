// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (c) 2026 riosagg
'use strict';

const capacity = document.querySelector('#capacity');
const format = new Intl.NumberFormat('ja-JP');
function showEstimate() {
  const mAh = capacity.valueAsNumber;
  const wattHours = mAh / 1000 * 3.7 * 0.8;
  const hours = watts => (wattHours / watts).toFixed(1);
  document.querySelector('#capacity-label').textContent = format.format(mAh);
  capacity.setAttribute('aria-valuetext', format.format(mAh) + ' mAh');
  document.querySelector('#energy').textContent = wattHours.toFixed(2) + ' Wh';
  document.querySelector('#runtime').value = '約' + hours(0.60) + '〜' + hours(0.45) + '時間';
}
capacity.addEventListener('input', showEstimate);
window.addEventListener('pageshow', showEstimate);
showEstimate();

const plan = document.querySelector('#plan-dialog');
const diagram = document.querySelector('#plan-view');
const zoom = document.querySelector('#zoom-toggle');
function setZoom(enlarged) {
  diagram.classList.toggle('zoomed', enlarged);
  zoom.textContent = enlarged ? '全体を表示' : '拡大する';
  diagram.scrollTo(0, 0);
}
zoom.addEventListener('click', () => setZoom(!diagram.classList.contains('zoomed')));
document.querySelector('.enlarge').addEventListener('click', event => {
  if (!plan.showModal || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
  event.preventDefault();
  plan.showModal();
  setZoom(diagram.clientWidth < 640);
});
plan.addEventListener('click', event => {
  if (event.target === plan) plan.close();
});

const nav = document.querySelector('nav');
const links = [...nav.querySelectorAll('a')];
const sections = links.map(link => document.querySelector(link.hash));
const limits = document.querySelector('#limits');
let selected;
function markSection() {
  const cutoff = nav.getBoundingClientRect().bottom + 44;
  let current = 0;
  sections.forEach((section, index) => {
    if (section.getBoundingClientRect().top <= cutoff) current = index;
  });
  if (limits.getBoundingClientRect().top <= cutoff) current = -1;
  if (selected === current) return;
  links.forEach(link => link.removeAttribute('aria-current'));
  if (current >= 0) links[current].setAttribute('aria-current', 'location');
  selected = current;
}
window.addEventListener('scroll', markSection, { passive: true });
window.addEventListener('resize', markSection);
window.addEventListener('pageshow', markSection);
markSection();
