"use strict";

// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (c) 2026 riosagg

const otherLanguage = document.querySelector('a[hreflang]');
function syncSection() {
  otherLanguage.hash = location.hash;
  const target = document.getElementById(location.hash.slice(1));
  if (target instanceof HTMLDetailsElement) target.open = true;
}
syncSection();
window.addEventListener("hashchange", syncSection);
// Reopen a manually collapsed section when its link still matches the URL.
document.addEventListener("click", event => {
  if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
  const link = event.target.closest('a[href^="#"]');
  if (link?.hash === location.hash) syncSection();
});

// Each screenshot is also an ordinary image link when dialogs are unavailable.
const viewer = document.getElementById("viewer");
const viewerTitle = document.getElementById("viewer-title");
const defaultViewerTitle = viewerTitle.textContent;
const enlarged = document.getElementById("enlarged");
const closeViewer = document.getElementById("close-viewer");
let opener;

if (typeof viewer.showModal === "function") {
  document.querySelectorAll("a[data-zoom]").forEach(link => {
    link.addEventListener("click", event => {
      if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
      event.preventDefault();
      opener = link;
      const image = link.querySelector("img");
      enlarged.src = link.href;
      enlarged.alt = image.alt;
      const caption = link.closest("figure").querySelector("figcaption");
      viewerTitle.textContent = caption?.textContent || defaultViewerTitle;
      viewer.showModal();
      viewer.querySelector(".viewer-image").scrollTo(0, 0);
      closeViewer.focus();
    });
  });
  closeViewer.addEventListener("click", () => viewer.close());
  viewer.addEventListener("click", event => {
    if (event.target !== viewer) return;
    const box = viewer.getBoundingClientRect();
    if (event.clientX < box.left || event.clientX > box.right ||
        event.clientY < box.top || event.clientY > box.bottom) viewer.close();
  });
  viewer.addEventListener("close", () => {
    enlarged.removeAttribute("src");
    opener?.focus({ preventScroll: true });
  });
}

let openedForPrint = [];
window.addEventListener("beforeprint", () => {
  for (const details of document.querySelectorAll("details:not([open])")) {
    details.open = true;
    openedForPrint.push(details);
  }
});
window.addEventListener("afterprint", () => {
  for (const details of openedForPrint) details.open = false;
  openedForPrint = [];
});
