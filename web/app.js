// Replays web/session.json, recorded by `tillerbook session`. Plain script, no build step.
"use strict";

const FIX_TAGS = {
  1: "Account", 6: "AvgPx", 8: "BeginString", 9: "BodyLength", 10: "CheckSum", 11: "ClOrdID",
  14: "CumQty", 17: "ExecID", 18: "ExecInst", 31: "LastPx", 32: "LastQty", 34: "MsgSeqNum",
  35: "MsgType", 37: "OrderID", 38: "OrderQty", 39: "OrdStatus", 40: "OrdType", 41: "OrigClOrdID",
  44: "Price", 49: "SenderCompID", 52: "SendingTime", 54: "Side", 55: "Symbol", 56: "TargetCompID",
  58: "Text", 59: "TimeInForce", 60: "TransactTime", 99: "StopPx", 102: "CxlRejReason",
  111: "MaxFloor", 150: "ExecType", 151: "LeavesQty", 434: "CxlRejResponseTo",
  8000: "SelfTradePrevention (custom)",
};
const MSG_TYPES = { D: "NewOrderSingle", F: "OrderCancelRequest", G: "OrderCancelReplaceRequest", 8: "ExecutionReport", 9: "OrderCancelReject" };
const EXEC_TYPES = { 0: "New", 4: "Canceled", 5: "Replaced", 8: "Rejected", D: "Restated", F: "Trade", L: "Triggered" };

const $ = (id) => document.getElementById(id);
let data = null;
let frame = 0;
let playing = false;
let timer = null;

function px(t) { return (t / 100).toFixed(2); }

function el(tag, attrs, text) {
  const e = document.createElement(tag);
  if (attrs) for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  if (text !== undefined) e.textContent = text;
  return e;
}

function renderLadder(f) {
  const body = $("ladder").querySelector("tbody");
  body.replaceChildren();
  const maxQ = Math.max(1, ...f.bids.map((l) => l[1]), ...f.asks.map((l) => l[1]));
  const asks = f.asks.slice().reverse();
  for (const [p, q, n] of asks) {
    const tr = el("tr", { class: "ask" });
    tr.append(el("td", null, ""), el("td", null, ""), el("td", { class: "px" }, px(p)));
    const aq = el("td", { class: "aq" }, String(q));
    aq.style.backgroundSize = Math.round((100 * q) / maxQ) + "% 100%";
    tr.append(aq, el("td", null, String(n)));
    body.append(tr);
  }
  const spread = el("tr", { class: "spread" });
  let text = "empty book";
  if (f.bids.length && f.asks.length) {
    const s = f.asks[0][0] - f.bids[0][0];
    text = s > 0 ? "spread " + px(s) : "crossed by " + px(-s) + " (auction)";
  } else if (f.bids.length || f.asks.length) text = "one-sided book";
  const td = el("td", { colspan: "5" }, text);
  spread.append(td);
  body.append(spread);
  for (const [p, q, n] of f.bids) {
    const tr = el("tr", { class: "bid" });
    const bq = el("td", { class: "bq" }, String(q));
    bq.style.backgroundSize = Math.round((100 * q) / maxQ) + "% 100%";
    tr.append(el("td", null, String(n)), bq, el("td", { class: "px" }, px(p)), el("td", null, ""), el("td", null, ""));
    body.append(tr);
  }
}

function renderTape() {
  const body = $("tape").querySelector("tbody");
  body.replaceChildren();
  let rows = 0;
  for (let i = frame; i >= 0 && rows < 14; i--) {
    const tr = data.frames[i].trades;
    for (let k = tr.length - 1; k >= 0 && rows < 14; k--) {
      const [p, q, s] = tr[k];
      const row = el("tr");
      row.append(el("td", null, String(i)), el("td", null, px(p)), el("td", null, String(q)), el("td", { class: s }, s));
      body.append(row);
      rows++;
    }
  }
  if (!rows) {
    const row = el("tr");
    row.append(el("td", { colspan: "4" }, "no trades yet"));
    body.append(row);
  }
}

function lastAuctionFrame() {
  for (let i = frame; i >= 0; i--) {
    const a = data.frames[i].auction;
    if (a && a.curve && a.curve.length) return i;
  }
  return -1;
}

function renderCurves() {
  const canvas = $("curves");
  const w = Math.max(200, canvas.clientWidth);
  const h = canvas.clientHeight || 260;
  const dpr = window.devicePixelRatio || 1;
  canvas.width = Math.round(w * dpr);
  canvas.height = Math.round(h * dpr);
  const g = canvas.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  const idx = lastAuctionFrame();
  const css = getComputedStyle(document.documentElement);
  const bid = css.getPropertyValue("--bid").trim(), ask = css.getPropertyValue("--ask").trim();
  const accent = css.getPropertyValue("--accent").trim(), muted = css.getPropertyValue("--muted").trim();
  g.font = "12px " + getComputedStyle(document.body).fontFamily;
  if (idx < 0) {
    g.fillStyle = muted;
    g.fillText("No auction yet: the session opens with one.", 12, h / 2);
    $("auction-result").textContent = "";
    return;
  }
  const a = data.frames[idx].auction;
  const live = idx === frame;
  const pts = a.curve;
  const lo = pts[0][0], hi = pts[pts.length - 1][0];
  const maxQ = Math.max(1, ...pts.map((p) => Math.max(p[1], p[2])));
  const L = 44, R = 10, T = 12, B = 30;
  const xs = (p) => L + ((p - lo) / Math.max(1, hi - lo)) * (w - L - R);
  const ys = (q) => T + (1 - q / maxQ) * (h - T - B);
  g.strokeStyle = "#dcd9d0";
  g.lineWidth = 1;
  g.fillStyle = muted;
  for (let k = 0; k <= 4; k++) {
    const q = (maxQ * k) / 4, y = ys(q);
    g.beginPath(); g.moveTo(L, y); g.lineTo(w - R, y); g.stroke();
    g.fillText(String(Math.round(q)), 4, y + 4);
  }
  const ticks = Math.min(5, Math.max(2, Math.floor((w - L) / 80)));
  for (let k = 0; k <= ticks; k++) {
    const p = Math.round(lo + ((hi - lo) * k) / ticks);
    const label = px(p);
    const x = Math.min(Math.max(xs(p) - g.measureText(label).width / 2, 0), w - g.measureText(label).width);
    g.fillText(label, x, h - 10);
  }
  const step = (col, key) => {
    g.strokeStyle = col;
    g.lineWidth = 2;
    g.beginPath();
    pts.forEach((p, i) => {
      const x = xs(p[0]), y = ys(p[key]);
      if (i === 0) g.moveTo(x, y);
      else { g.lineTo(x, ys(pts[i - 1][key])); g.lineTo(x, y); }
    });
    g.stroke();
  };
  step(bid, 1);
  step(ask, 2);
  if (a.volume > 0) {
    const x = xs(a.price);
    g.strokeStyle = accent;
    g.setLineDash([4, 3]);
    g.beginPath(); g.moveTo(x, T); g.lineTo(x, h - B); g.stroke();
    g.setLineDash([]);
  }
  g.fillStyle = bid; g.fillText("demand", L + 6, T + 12);
  g.fillStyle = ask; g.fillText("supply", L + 6, T + 26);
  const res = $("auction-result");
  if (a.volume > 0) {
    res.textContent = (live ? "Indicative" : "Last auction (message " + idx + ")") + ": price " + px(a.price) +
      ", executable volume " + a.volume + ", imbalance " + (a.imbalance > 0 ? "+" : "") + a.imbalance + ".";
  } else {
    res.textContent = (live ? "Indicative" : "Last auction") + ": the book does not cross, nothing would trade.";
  }
}

function parseFix(raw) {
  const fields = raw.split("|").filter((s) => s.length).map((s) => {
    const i = s.indexOf("=");
    return [s.slice(0, i), s.slice(i + 1)];
  });
  // re-check body length and checksum the same way the C++ parser does
  const soh = raw.replace(/\|/g, "\x01");
  const bodyStart = soh.indexOf("\x01", soh.indexOf("\x019=") + 1) + 1;
  const csAt = soh.lastIndexOf("10=");
  let sum = 0;
  for (let i = 0; i < csAt; i++) sum += soh.charCodeAt(i);
  const len = fields.find((f) => f[0] === "9");
  const cs = fields.find((f) => f[0] === "10");
  return {
    fields,
    lengthOk: len && Number(len[1]) === csAt - bodyStart,
    checksumOk: cs && Number(cs[1]) === sum % 256,
  };
}

function renderFixPick(f) {
  const pick = $("fixpick");
  const prev = pick.value;
  pick.replaceChildren();
  const list = [];
  if (f.fixIn) list.push(["in", f.fixIn]);
  f.fixOut.forEach((m, i) => list.push(["out" + i, m]));
  for (const [key, m] of list) {
    const t = (m.match(/\|35=([^|]+)/) || [])[1];
    const e = (m.match(/\|150=([^|]+)/) || [])[1];
    let name = (key === "in" ? "Request: " : "Report: ") + (MSG_TYPES[t] || t);
    if (e !== undefined) name += " (" + (EXEC_TYPES[e] || e) + ")";
    pick.append(el("option", { value: key }, name));
  }
  if (!list.length) pick.append(el("option", { value: "" }, "No FIX traffic (phase change)"));
  if ([...pick.options].some((o) => o.value === prev)) pick.value = prev;
  renderFix(f);
}

function renderFix(f) {
  const key = $("fixpick").value;
  const raw = key === "in" ? f.fixIn : key.startsWith("out") ? f.fixOut[Number(key.slice(3))] : "";
  const body = $("fix").querySelector("tbody");
  body.replaceChildren();
  const chk = $("fixcheck");
  chk.replaceChildren();
  if (!raw) { chk.textContent = "Phase changes are engine messages with no FIX equivalent."; return; }
  const p = parseFix(raw);
  chk.append("Body length ", el("span", { class: p.lengthOk ? "ok" : "bad" }, p.lengthOk ? "valid" : "invalid"),
    ", checksum ", el("span", { class: p.checksumOk ? "ok" : "bad" }, p.checksumOk ? "valid" : "invalid"), ".");
  for (const [tag, val] of p.fields) {
    let shown = val;
    if (tag === "35" && MSG_TYPES[val]) shown = val + " (" + MSG_TYPES[val] + ")";
    if (tag === "150" && EXEC_TYPES[val]) shown = val + " (" + EXEC_TYPES[val] + ")";
    if (tag === "54") shown = val + (val === "1" ? " (Buy)" : " (Sell)");
    const tr = el("tr");
    tr.append(el("td", null, tag), el("td", null, FIX_TAGS[tag] || "?"), el("td", null, shown));
    body.append(tr);
  }
}

function render() {
  const f = data.frames[frame];
  $("scrub").value = String(frame);
  $("pos").textContent = "message " + frame + " / " + (data.frames.length - 1);
  $("phase").textContent = f.phase;
  $("last").textContent = f.last ? "last " + px(f.last) : "no trade yet";
  $("label").textContent = f.label;
  renderLadder(f);
  renderTape();
  renderCurves();
  renderFixPick(f);
}

function go(i) {
  frame = Math.max(0, Math.min(data.frames.length - 1, i));
  render();
}

function setPlaying(on) {
  playing = on;
  $("play").textContent = on ? "Pause" : "Play";
  $("play").setAttribute("aria-label", on ? "Pause" : "Play");
  clearInterval(timer);
  if (on) {
    timer = setInterval(() => {
      if (frame >= data.frames.length - 1) { setPlaying(false); return; }
      go(frame + 1);
    }, 1000 / Number($("speed").value));
  }
}

async function main() {
  const res = await fetch("session.json");
  data = await res.json();
  $("instr").textContent = data.instrument;
  $("scrub").max = String(data.frames.length - 1);
  $("scrub").addEventListener("input", (e) => { setPlaying(false); go(Number(e.target.value)); });
  $("play").addEventListener("click", () => setPlaying(!playing));
  $("back").addEventListener("click", () => { setPlaying(false); go(frame - 1); });
  $("fwd").addEventListener("click", () => { setPlaying(false); go(frame + 1); });
  $("speed").addEventListener("change", () => { if (playing) setPlaying(true); });
  $("fixpick").addEventListener("change", () => renderFix(data.frames[frame]));
  window.addEventListener("resize", renderCurves);
  // start just before the opening uncross so every panel has something to show
  const open = data.frames.findIndex((f, i) => i > 0 && f.phase === "Continuous");
  go(Math.max(0, open - 1));
}

main();
