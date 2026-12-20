"use strict";

// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (c) 2026 riosagg

const limits = [110, 120];
const series = [...document.querySelectorAll("#series button")];
const periods = [...document.querySelectorAll("#periods button")];
const contexts = document.querySelectorAll(".context");
const overview = document.getElementById("overview");
const plot = document.getElementById("plot");
const pad = value => String(value).padStart(2, "0");
const clock = minute => pad(Math.floor(minute / 60) % 24) + ":" + pad(minute % 60);
const total = (rows, key) => rows.reduce((sum, row) => sum + row[key], 0);

// Keep midnight on the same timeline. Each export ends with an incomplete
// minute. Never interpolate between exports or count the gap as inactivity.
const blocks = readingPeriods.map(({start, last, rows}) =>
  rows.map(([walk, crossings, walkSeconds, motion, motions, motionSeconds], i) => ({
    start: start + i * 60, duration: i === rows.length - 1 ? last : 60,
    minute: Math.floor(start / 60) + i, scores: [walk, motion],
    crossings, motions, walkSeconds, motionSeconds,
  })));
const day = blocks.flat();
const hours = new Map();
for (const row of day) {
  const hour = Math.floor(row.minute / 60);
  if (!hours.has(hour)) hours.set(hour, []);
  hours.get(hour).push(row);
}

function addRow(table, name, values, highlight) {
  const row = table.tBodies[0].insertRow();
  if (highlight) row.className = "origin";
  const label = row.appendChild(document.createElement("th"));
  label.scope = "row";
  label.textContent = name;
  for (const value of values) row.insertCell().textContent = value;
}

const hourly = document.querySelector("#hourly table");
for (const [hour, rows] of hours) {
  const seconds = total(rows, "duration");
  const duration = Math.floor(seconds / 60) + ":" + pad(seconds % 60);
  addRow(hourly, clock(hour * 60), [duration, total(rows, "crossings"), total(rows, "motions")], hour === 24);
}
hourly.hidden = false;

let selected = 0;
let samples;
function draw() {
  drawGraph(overview, true);
  drawGraph(plot, false);
}

function drawGraph(svg, wholeDay) {
  const {width, height} = svg.getBoundingClientRect();
  if (!width || !height) return;
  const left = 32, right = width - (wholeDay ? 10 : 4);
  const y = score => height - 30 - score * (height - 51) / 220;
  const nodes = document.createDocumentFragment();
  function add(tag, attrs, text) {
    const node = document.createElementNS(svg.namespaceURI, tag);
    for (const [key, value] of Object.entries(attrs)) node.setAttribute(key, value);
    if (text !== undefined) node.textContent = text;
    nodes.appendChild(node);
  }
  function line(value, name) {
    add("line", {x1: left, x2: right, y1: y(value), y2: y(value), class: name});
  }
  function label(x, text, highlight = false) {
    add("text", {x, y: height - 8, "text-anchor": "middle", class: highlight ? "value" : ""}, text);
  }
  for (const tick of [0, 50, 100, 150, 200]) {
    line(tick, "grid");
    add("text", {x: left - 7, y: y(tick) + 4, "text-anchor": "end"}, tick);
  }
  if (wholeDay) {
    const start = day[0].start;
    const end = day.at(-1).start + day.at(-1).duration;
    const x = time => left + (time - start) / (end - start) * (right - left);
    let previous = start;
    for (const block of blocks) {
      const from = x(block[0].start);
      if (block[0].start > previous) {
        add("rect", {x: x(previous), y: y(220), width: from - x(previous),
          height: y(0) - y(220), fill: "url(#gap)", class: "gap"});
      }
      previous = block.at(-1).start + block.at(-1).duration;
      const points = block.map(row => x(row.start).toFixed(2) + "," + y(row.scores[selected]).toFixed(2)).join(" ");
      add("polygon", {points: from + "," + y(0) + " " + points + " " + x(previous) + "," + y(0), class: "area"});
      add("polyline", {points, class: "trace"});
    }
    const ticks = width < 450 ? [9, 15, 21, 27, 32] : [9, 12, 15, 18, 21, 24, 27, 30, 32];
    for (const hour of ticks) label(x(hour * 3600), pad(hour % 24));
    const center = samples[5];
    const cx = x(center.start);
    add("line", {x1: cx, x2: cx, y1: y(0), y2: y(220), class: "marker"});
    add("circle", {cx, cy: y(center.scores[selected]), r: 5, class: "point"});
  } else {
    const step = (right - left) / samples.length;
    for (const [i, row] of samples.entries()) {
      const score = row.scores[selected];
      const x = left + step * (i + .5);
      const style = i === 5 ? "first" : score >= limits[selected] ? "high" : "bar";
      add("rect", {x: x - .34 * step, y: y(score), width: step * .68,
        height: y(0) - y(score), rx: 2, class: style});
      if ([0, 5, 10, 14].includes(i)) label(Math.min(x, width - 22), clock(row.minute), i === 5);
      if (i === 5 || (step >= 34 && score >= limits[selected])) {
        add("text", {x, y: y(score) - 8, "text-anchor": "middle", class: "value"}, score);
      }
    }
  }
  line(limits[selected], "limit");
  svg.querySelector("g").replaceChildren(nodes);
}

function selectSeries(index) {
  selected = index;
  series.forEach((button, i) => button.setAttribute("aria-pressed", String(i === index)));
  document.getElementById("reading").textContent = series[index].querySelector("span").textContent;
  document.getElementById("before").textContent = Math.max(...samples.slice(0, 5).map(row => row.scores[index]));
  document.getElementById("peak").textContent = samples[5].scores[index];
  document.getElementById("limit").textContent = limits[index];
  draw();
}

function selectPeriod(index) {
  periods.forEach((button, i) => {
    button.setAttribute("aria-pressed", String(i === index));
    contexts[i].hidden = i !== index;
  });
  const minute = Number(periods[index].dataset.minute);
  samples = day.filter(row => row.minute >= minute - 5 && row.minute < minute + 10);
  document.getElementById("focus-time").textContent = clock(minute);
  const table = document.querySelector("#measurements table");
  table.caption.textContent = clock(samples[0].minute) + " – " + clock(samples.at(-1).minute) + " (JST)";
  table.tBodies[0].replaceChildren();
  for (const row of samples) {
    addRow(table, clock(row.minute), [row.scores[0], row.crossings, row.scores[1], row.motions], row.minute === minute);
  }
  table.hidden = false;
  document.getElementById("walk-valid").textContent = total(samples, "walkSeconds");
  document.getElementById("motion-valid").textContent = total(samples, "motionSeconds");
  selectSeries(selected);
}

series.forEach((button, index) => {
  button.querySelector("strong").textContent = total(day, index === 0 ? "crossings" : "motions");
  button.addEventListener("click", () => selectSeries(index));
});
periods.forEach((button, index) => button.addEventListener("click", () => selectPeriod(index)));
document.querySelector(".chart").hidden = false;
selectPeriod(periods.findIndex(button => button.getAttribute("aria-pressed") === "true"));
const observer = new ResizeObserver(draw);
observer.observe(overview);
observer.observe(plot);

function syncSection() {
  document.querySelector("a[hreflang]").hash = location.hash;
  const target = document.getElementById(location.hash.slice(1));
  if (target instanceof HTMLDetailsElement) target.open = true;
}
syncSection();
window.addEventListener("hashchange", syncSection);
