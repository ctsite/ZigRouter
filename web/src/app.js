// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
// ZigRouter web UI: setup over the hotspot, then status, Zigbee, settings and logs.

const app = document.getElementById('app'), dlg = document.getElementById('dlg');
let L = DEFLANG, S = null, offline = false, lostAt = 0, tab = 'status', view = null, langMenu = false;
let W = { nets: null, sel: null, pass: '', show: false, err: '', busy: false };
let U = null;            // firmware upload or restart: {phase, pct, err, plain}
let otaErr = '', notice = null, early = null;  // why an update didn't start; how the last one ended
let again = null;         // the module's restart: {phase: 'run' | 'ok' | 'bad', at, took}
let named = '';           // how changing the hostname went: 'ok' | 'bad' | 'invalid'
let sent = null;          // a report sent by hand: {phase, at, ok, failed}
let pinged = null;        // a ping sent by hand: {phase: 'run' | 'done' | 'bad', at, was}
let N = { rev: -1, by: {}, list: [] };  // the device names it keeps: [address, name, model]
let F = null;            // the names screen: {ip, pass, show, q, edit, open, back}
let asked = null;        // names asked for by hand: {node: null for all, wait, err}
let M = null, mapPick = -1, mapErr = false, mapTimer = null;
let Q = null;            // the open sheet: {draw, act, from, busy, err, timer}
let oops = '';           // the control whose change didn't reach the device
let logText = null, logPaused = false, pressing = 0, erased = false, pollTimer = null, turn = 0, joinAt = 0, joinTo = '';

function t(k, p) {
  let s = (STR[L] && STR[L][k]) || STR[DEFLANG][k] || k;
  if (p) s = s.replace(/\{(\w+)\}/g, (m, n) => (n in p ? p[n] : m));
  return s;
}
function esc(s) {
  return String(s == null ? '' : s).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
}
function T(k, p) { return esc(t(k, p)); }
// Two values side by side, the way each language joins them.
function pair(a, b) { return a && b ? t('fmt.pair', { a: a, b: b }) : a || b || ''; }
function pickLang(stored) {
  if (stored && STR[stored]) return stored;
  const tag = ((navigator.languages && navigator.languages[0]) || navigator.language || '').toLowerCase();
  for (const l of LANGS) for (const m of l.match) if (tag === m || tag.startsWith(m + '-')) return l.code;
  return DEFLANG;
}
function applyLang() {
  const l = LANGS.find(x => x.code === L) || LANGS[0];
  document.documentElement.lang = l.html;
  document.body.style.fontFamily = l.font;
}

const I = {
  router: '<rect x="4" y="14" width="16" height="6" rx="2"/><path d="M8 17h.01M11 17h.01M12 14V9"/><path class="wv" d="M9.2 6.6a4 4 0 0 1 5.6 0"/><path class="wv" d="M6.6 4.1a7.6 7.6 0 0 1 10.8 0"/>',
  mesh: '<circle cx="12" cy="5" r="2"/><circle cx="5" cy="18" r="2"/><circle cx="19" cy="18" r="2"/><circle cx="12" cy="13" r="1.6"/><path d="M12 7v4.4M10.7 13.9 6.6 16.9M13.3 13.9l4.1 3M7 18h10"/>',
  hub: '<circle cx="12" cy="12" r="3"/><path d="M12 9V4M12 20v-5M9.4 13.5 5 16M14.6 13.5 19 16M9.4 10.5 5 8M14.6 10.5 19 8"/>',
  sensor: '<rect x="5" y="5" width="14" height="14" rx="4"/><circle cx="12" cy="12" r="2.4"/>',
  wifi: '<path d="M2.5 9a14 14 0 0 1 19 0"/><path d="M5.5 12.5a9.5 9.5 0 0 1 13 0"/><path d="M8.6 15.9a5 5 0 0 1 6.8 0"/><path d="M12 19.5h.01"/>',
  tune: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2.2"/><circle cx="9" cy="17" r="2.2"/>',
  list: '<path d="M8 6h12M8 12h12M8 18h12M4 6h.01M4 12h.01M4 18h.01"/>',
  status: '<path d="M3 12h4l3-8 4 16 3-8h4"/>',
  globe: '<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3a14 14 0 0 1 0 18M12 3a14 14 0 0 0 0 18"/>',
  lock: '<rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V8a4 4 0 0 1 8 0v3"/>',
  eye: '<path d="M2 12s3.6-7 10-7 10 7 10 7-3.6 7-10 7S2 12 2 12z"/><circle cx="12" cy="12" r="3"/>',
  eyeoff: '<path d="M3 3l18 18M10.6 5.1A10.8 10.8 0 0 1 12 5c6.4 0 10 7 10 7a17.6 17.6 0 0 1-3.2 4.1M6.6 6.6A17 17 0 0 0 2 12s3.6 7 10 7a10 10 0 0 0 5.4-1.6M9.9 9.9a3 3 0 0 0 4.2 4.2"/>',
  check: '<path d="M20 6 9 17l-5-5"/>',
  warn: '<circle cx="12" cy="12" r="9"/><path d="M12 7.5v5.5M12 16.5h.01"/>',
  chev: '<path d="m9 6 6 6-6 6"/>',
  back: '<path d="m15 6-6 6 6 6"/>',
  plus: '<path d="M12 5v14M5 12h14"/>',
  minus: '<path d="M5 12h14"/>',
  download: '<path d="M12 4v12M7 11l5 5 5-5M4 20h16"/>',
  tag: '<path d="M3.5 11.6V4.5a1 1 0 0 1 1-1h7.1a2 2 0 0 1 1.4.6l7 7a1.6 1.6 0 0 1 0 2.3l-6.6 6.6a1.6 1.6 0 0 1-2.3 0l-7-7a2 2 0 0 1-.6-1.4z"/><path d="M8 8h.01"/>',
  search: '<circle cx="11" cy="11" r="6.5"/><path d="m20 20-4.4-4.4"/>',
  copy: '<rect x="8.5" y="8.5" width="12" height="12" rx="2.5"/><path d="M15.5 5V4a1.5 1.5 0 0 0-1.5-1.5H5A1.5 1.5 0 0 0 3.5 4v9A1.5 1.5 0 0 0 5 14.5"/>',
  ext: '<path d="M14 4h6v6M20 4l-9 9M18 14v5a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1h5"/>',
  chip: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9 2v4M15 2v4M9 18v4M15 18v4M2 9h4M2 15h4M18 9h4M18 15h4"/>'
};
function ic(n, s, c) {
  return '<svg width="' + (s || 24) + '" height="' + (s || 24) + '" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"' + (c ? ' class="' + c + '"' : '') + '>' + I[n] + '</svg>';
}

// A device that lost its power says nothing, and the browser alone would wait
// for minutes: give up after ms.
async function call(path, opt, ms) {
  const c = window.AbortController ? new AbortController() : null, timer = setTimeout(() => { if (c) c.abort(); }, ms);
  try {
    const r = await fetch(path, Object.assign({ cache: 'no-store' }, opt, c ? { signal: c.signal } : {}));
    return { ok: r.ok, status: r.status, text: await r.text() };
  } catch (e) {
    throw new Error('unreached');  // without a code: an abort's own is a number, and no reason to show
  } finally { clearTimeout(timer); }
}
// The device answers nobody while it connects to the update server, which takes
// up to 20 s. What was asked for meanwhile it does afterwards.
function connecting() { const u = S ? S.update : early || {}; return ['checking', 'downloading'].includes(u.state) && !u.done; }
async function api(path, body, ms) {
  const post = body !== undefined;
  // A status asked for before this change would show the page as it was.
  if (post) { turn++; clearTimeout(pollTimer); }
  try {
    const r = await call(path, post ? { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) } : {}, ms || (post ? 30000 : connecting() ? 25000 : 10000));
    let j = {};
    try { j = JSON.parse(r.text); } catch (e) { /* not JSON */ }
    if (!r.ok) { const e = new Error(j.error || 'http_' + r.status); e.code = j.error; throw e; }
    return j;
  } finally { if (post) { clearTimeout(pollTimer); pollTimer = setTimeout(poll, 300); } }
}

// While it updates, the device has no memory for more than the progress.
function take(j) {
  if (j.version) S = j;
  else if (S) S = Object.assign({}, S, { update: Object.assign({}, S.update, j.update) });
  else early = j.update;
}
async function poll() {
  clearTimeout(pollTimer);
  // An upload needs the device's memory, and says itself when it fails.
  if (U && U.phase === 'upload') { pollTimer = setTimeout(poll, 1000); return; }
  const mine = ++turn, at = Date.now();
  try {
    const j = await api('/api/status', undefined, offline ? 4000 : 0);
    if (mine !== turn) return;
    // Other firmware since this page was loaded: its own page is the right one.
    if (S && j.build && j.build !== S.build && !(U && U.phase === 'restart')) return location.reload();
    take(j);
    if (S && S.update.state !== 'idle') otaErr = '';  // it did take it
    offline = false; lostAt = 0;
    if (S) askBridge();
    if (S && !pickLang.done) { L = pickLang(S.lang); pickLang.done = true; applyLang(); }
    if (S) updated();
    if (S && S.names && S.names.rev !== N.rev && S.wifi.via !== 'hotspot') await loadNames();
  } catch (e) {
    if (mine !== turn) return;
    offline = true; lostAt = lostAt || at;
  }
  if (tab === 'logs' && !logPaused && !view && S && !offline && S.wifi.via !== 'hotspot') await loadLog();
  if (mine !== turn) return;
  follow();
  if (!busyInput()) render();
  if (!erased && !resting()) pollTimer = setTimeout(poll, S && S.update.state !== 'idle' ? 1000 : hurry() ? 700 : view === 'joining' ? 2000 : 3000);
}
// Nobody sees the page and nothing is under way: leave the device alone. Setup
// goes on, since the phone is off to its Wi-Fi settings then.
function resting() { return document.hidden && !hurry() && !U && !!S && S.wifi.via !== 'hotspot' && view !== 'joining'; }
document.addEventListener('visibilitychange', () => { if (!document.hidden && !erased) poll(); });
const MOVING = ['off', 'starting', 'resuming', 'scanning', 'joining', 'leaving'];
function hurry() {
  return !S || (S && !offline && S.update.state !== 'idle') || (again && again.phase === 'run') || (sent && sent.phase === 'run') || (pinged && pinged.phase === 'run') || (S && S.names && S.names.state === 'reading') || (S && !offline && !S.efr32.bridge.on && S.efr32.mode === 'running' && MOVING.includes(S.zigbee.state));
}
// Watches what a tap started until the device shows how it ended.
function follow() {
  if (again && again.phase === 'run' && !offline) {
    const up = !['off', 'starting', 'resuming', 'no_answer'].includes(S.zigbee.state), t0 = Date.now() - again.at;
    if (up && t0 > 900) { again = { phase: 'ok', at: Date.now(), took: t0 }; setTimeout(render, 15100); }
    else if (t0 > 20000 || (S.zigbee.state === 'no_answer' && t0 > 9000)) again = { phase: 'bad', at: Date.now() };
  }
  if (again && again.phase === 'ok' && Date.now() - again.at > 15000) again = null;
  if (asked && asked.wait && !offline && S.names && S.names.state === 'idle') {
    asked.wait = false;
    if (!S.names.error && F && asked.node == null) { F.edit = false; F.pass = ''; F.show = false; }
    toField(S.names.error === 'password' ? 'tp' : '');
  }
  if (pinged && pinged.phase === 'run' && !offline) {
    const p = S.zigbee.ping;
    if (p && p.id !== pinged.was && !p.running) pinged = { phase: 'done' };
    else if (S.zigbee.state !== 'online' || Date.now() - pinged.at > 30000) pinged = { phase: 'bad' };
  }
  if (sent && sent.phase === 'run') {
    const r = S.zigbee.reports;
    if (r && r.ok > sent.ok) sent = { phase: 'ok', at: Date.now() };
    else if (!r || r.failed > sent.failed || Date.now() - sent.at > 15000) sent = { phase: 'bad', at: Date.now() };
    if (sent.phase !== 'run') setTimeout(() => { sent = null; render(); }, 8000);
  }
  // Moving to another Wi-Fi network from the home network ends when it answers from there.
  if (view === 'joining' && S && !offline && S.wifi.via !== 'hotspot' && joinAt && Date.now() - joinAt > 4000 && S.wifi.connected && S.wifi.ssid === joinTo) {
    view = null; joinAt = 0; notice = { cls: 'g', text: t('j.moved', { ssid: joinTo }) }; tab = 'status';
  }
}
// An online update ends in a restart and a fresh page: what was under way is
// kept across it, to say how it went.
function updated() {
  const u = S.update;
  if (u.state === 'restarting' && !(U && U.phase === 'restart')) {
    U = { phase: 'restart' }; tab = 'settings'; waitBack(Date.now());
    try { sessionStorage.zrup = JSON.stringify({ from: S.version, build: S.build, to: u.version }); } catch (e) { /* no storage: no message */ }
  }
  if (u.state !== 'idle' || (U && U.phase === 'restart')) return;
  let was = null;
  try { was = JSON.parse(sessionStorage.zrup || 'null'); sessionStorage.removeItem('zrup'); } catch (e) { /* same */ }
  // Back to the official version the number may stay the same.
  if (was) notice = S.version === was.from && (!was.build || S.build === was.build) ? { cls: '', text: t('ota.not_done', { v: was.from }) } : { cls: 'g', text: t('ota.done', { v: S.version }) };
}
function busyInput() {
  const a = document.activeElement;
  return a && app.contains(a) && (a.tagName === 'INPUT' || a.tagName === 'SELECT');
}
async function loadNames() {
  try {
    const j = await api('/api/names');
    N = { rev: j.rev, by: {}, list: j.names };
    for (const d of N.list) N.by[d[0]] = d;
  } catch (e) { /* the next poll tries again */ }
}
async function loadLog() {
  try { const r = await call('/api/log', {}, 10000); if (r.ok) logText = r.text; } catch (e) { /* keep the last copy */ }
}

/* ---------- formatting ---------- */
function dur(s) {
  const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
  if (d) return t('fmt.dh', { d: d, h: h });
  if (h) return t('fmt.hm', { h: h, m: m });
  return t('fmt.m', { m: Math.max(m, 0) });
}
function ago(s) { return s < 60 ? t('fmt.s', { s: Math.max(0, Math.round(s)) }) : dur(s); }
function hex4(n) { return '0x' + ('000' + n.toString(16).toUpperCase()).slice(-4); }
function kb(b) { return (b / 1024).toFixed(1) + ' KB'; }
// Signal: 0 unknown, then weak, fair, good, strong. Only a weak one gets a colour.
const LEVELS = ['m.nolqi', 'm.weak', 'm.fair', 'm.good', 'm.strong'];
function wifiLevel(rssi) { return rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1; }
function bars(n) {
  let h = '<svg class="bars' + (n === 1 ? ' weak' : '') + '" width="16" height="12" viewBox="0 0 16 12" fill="currentColor" aria-hidden="true">';
  for (let i = 0; i < 4; i++) h += '<rect x="' + i * 4 + '" y="' + (9 - i * 3) + '" width="3" height="' + (3 + i * 3) + '" rx="1"' + (i < n ? '' : ' class="off"') + '/>';
  return h + '</svg>';
}
function lqiWord(q) { return q ? pair(t(LEVELS[map3d.tier(q)]), Math.round(q / 2.55) + '%') : t(LEVELS[0]); }
function row(k, v, cls, side) { return '<div class="r"><span class="k">' + k + '</span><span class="v' + (cls ? ' ' + cls : '') + '">' + v + '</span>' + (side || '') + '</div>'; }
// Where the line is too short it breaks after the third colon, not inside a pair.
function macRow(mac) { return row(T('k.mac'), esc(mac).replace(/^(..:..:..:)/, '$1<wbr>'), '', '<button class="ib cp" data-a="copymac" aria-label="' + T('i.copy_mac') + '">' + ic('copy', 22) + '</button>'); }
const JOINERRS = { wrong_password: ['jf.password', 'jf.password_lead'], not_found: ['jf.missing', 'jf.missing_lead'], no_ip: ['jf.no_ip', 'jf.no_ip_lead'], failed: ['jf.failed', 'jf.failed_lead'] };
const UPERRS = { not_firmware: 'up.not_firmware', wrong_flash_size: 'up.wrong_flash_size', no_space: 'up.no_space', verify_failed: 'up.verify_failed', aborted: 'up.aborted', busy: 'up.busy', unsigned: 'up.unsigned', bad_signature: 'up.bad_signature', no_memory: 'ota.e_memory' };
const INTERVALS = [[60, 'int.1m'], [300, 'int.5m'], [600, 'int.10m'], [1800, 'int.30m'], [3600, 'int.1h']];

/* ---------- parts ---------- */
// step: which of the four setup steps this is.
function topBar(back, step) {
  const l = LANGS.find(x => x.code === L) || LANGS[0], names = ['st.wifi', 'st.password', 'st.join', 'st.zigbee'];
  return '<header class="top">' + (back ? '<button class="ib" data-a="back" aria-label="' + T('a.back') + '">' + ic('back') + '</button>' : '<span class="sp"></span>') +
    (step ? '<div class="stp"><div class="bar" aria-hidden="true">' + names.map((x, i) => '<i' + (i < step ? ' class="on"' : '') + '></i>').join('') + '</div><span>' + T('st.of', { n: step, name: t(names[step - 1]) }) + '</span></div>' : '') +
    (LANGS.length > 1 ? '<button class="ib" id="lang" data-a="lang" aria-haspopup="menu" aria-expanded="' + langMenu + '" aria-label="' + esc(t('a.language') + ': ' + l.name) + '">' + ic('globe', 20) + esc(l.label) + '</button>' : '<span class="sp"></span>') + '</header>';
}
function langMenuHtml() {
  if (!langMenu) return '';
  return '<div class="menu-bg" data-a="langclose"><div class="menu-in"><div class="menu" role="menu" aria-label="' + T('a.language') + '">' + LANGS.map(l =>
    '<button class="r" role="menuitemradio" aria-checked="' + (l.code === L) + '" data-a="setlang" data-v="' + l.code + '" lang="' + l.html + '"><span class="tx">' + esc(l.name) + '</span>' + (l.code === L ? ic('check', 20) : '') + '</button>').join('') + '</div></div></div>';
}
function h1(text, big, side) {
  const h = '<h1 tabindex="-1"' + (big ? ' class="big"' : '') + '>' + text + '</h1>';
  return side ? '<div class="hdr">' + h + side + '</div>' : h;
}
function hd(text) { return '<h2 class="hd">' + text + '</h2>'; }
function pill(a, text, off) { return '<button class="pill" data-a="' + a + '"' + (off ? ' disabled' : '') + '>' + text + '</button>'; }
// cls: nothing for something broken, w for something to know, g for good news.
function alertBox(cls, text, side) {
  return '<div class="alert' + (cls ? ' ' + cls : '') + '" role="' + (cls ? 'status' : 'alert') + '">' + ic(cls === 'g' ? 'check' : 'warn', 22) + '<span class="tx">' + esc(text) + '</span>' + (side || '') + '</div>';
}
function fieldErr(id, text) { return '<p class="fe" id="' + id + '" role="alert">' + esc(text) + '</p>'; }
function working(text, left) { return '<div class="r" role="status"><span class="spin"></span><span class="tx">' + esc(text) + '</span>' + (left ? '<span class="left" aria-hidden="true">' + esc(left) + '</span>' : '') + '</div>'; }
function skeleton(n, lead) { return '<div class="card sk" aria-hidden="true">' + Array(n).fill('<div class="r">' + (lead || '') + '<span class="tx"><i></i><i></i></span></div>').join('') + '</div>'; }
function action(a, text, cls, off) { return '<button class="r lnk' + (cls ? ' ' + cls : '') + '" data-a="' + a + '"' + (off ? ' disabled' : '') + '>' + text + '</button>'; }
function failed(where) { return oops === where ? alertBox('', t('a.failed')) : ''; }
function lost() { return offline && !(U && U.phase === 'restart') ? alertBox('w', t('s.offline')) : ''; }
function steps(list) { return '<ol class="steps">' + list.map((x, i) => '<li><span class="num" aria-hidden="true">' + (i + 1) + '</span><span>' + esc(x) + '</span></li>').join('') + '</ol>'; }
function tips(list) { return '<div class="tips">' + list.map(x => '<div>' + esc(x) + '</div>').join('') + '</div>'; }
let toastTimer = null;
function toast(text) {
  const e = document.getElementById('toast');
  e.textContent = text; clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { e.textContent = ''; }, 4000);
}

/* ---------- the sheet ---------- */
// It stands outside #app: the status poll repaints the page and must not
// touch an open sheet, its focus or what is being typed in it.
function openSheet(q) {
  Q = q; q.from = document.activeElement; q.a = q.from && q.from.dataset ? q.from.dataset.a : '';
  drawSheet();
  if (dlg.showModal) dlg.showModal(); else dlg.setAttribute('open', '');
  const h = document.getElementById('dlg-t');
  if (h) h.focus();
}
function drawSheet() { if (Q) dlg.innerHTML = '<h2 id="dlg-t" tabindex="-1">' + esc(Q.title) + '</h2>' + Q.draw(); }
function closeSheet() { if (dlg.close) dlg.close(); else { dlg.removeAttribute('open'); sheetClosed(); } }
function sheetClosed() {
  if (!Q) return;
  const q = Q;
  clearInterval(q.timer); Q = null; dlg.innerHTML = '';
  render();
  // Back to what opened it, or to the page's title when that is gone.
  const e = q.from && q.from.isConnected && q.from !== document.body && q.from.dataset.a === q.a ? q.from : app.querySelector('h1');
  if (e) e.focus({ preventScroll: true });
}
function sheetButtons(go, red, off) {
  return (Q.err ? '<p class="fe" role="alert">' + esc(Q.err) + '</p>' : '') + '<div class="row2"><button class="b b2" data-d="close">' + T('a.cancel') + '</button><button class="b' + (red ? ' bred' : '') + '" id="dlg-go" data-d="go"' + (off || Q.busy ? ' disabled' : '') + '>' + esc(go) + '</button></div>';
}
// One question. act does it and throws when the device didn't take it.
function ask(o) {
  openSheet({ title: o.title, act: o.act, draw: () => '<p class="lead">' + esc(o.lead) + '</p>' + sheetButtons(Q.busy ? o.doing : o.go, o.red) });
}
async function sheetGo() {
  const q = Q;
  if (!q || q.busy) return;
  q.busy = true; q.err = ''; drawSheet();
  try { await q.act(); if (Q === q) closeSheet(); }
  catch (e) { q.busy = false; q.err = t('a.failed'); if (Q === q) drawSheet(); }
  render();
}
// Everything goes: what that is, the device's ID typed, then five seconds to change one's mind.
function askErase() {
  const q = { title: t('er.title'), id: '', left: 0 };
  q.draw = () => q.left || q.busy ? '<div class="hero badc">' + (q.busy ? '<span class="spin lg"></span>' : '<b aria-hidden="true">' + q.left + '</b>') + '</div><p class="lead" role="status">' + T('er.count') + '</p>' +
      (q.busy ? '' : '<button class="b b2" data-d="close">' + T('a.cancel') + '</button>') :
    '<p class="lead">' + T('er.lead', { ssid: ownSsid() }) + '</p>' + tips([t('er.l1'), t('er.l2'), t('er.l3')]) + '<p class="lead">' + T('er.keeps') + '</p>' +
      '<label class="lbl" for="er-id">' + T('er.type', { id: S.id }) + '</label><input class="in" id="er-id" maxlength="8" autocomplete="off" autocapitalize="characters" spellcheck="false" enterkeyhint="go" value="' + esc(q.id) + '">' + sheetButtons(t('er.go'), true, !idFits());
  q.act = async () => { await api('/api/factory-reset', {}); erased = true; clearTimeout(pollTimer); };
  openSheet(q);
}
function idFits() { return Q && (Q.id || '').trim().toUpperCase() === S.id.toUpperCase(); }
function eraseCount() {
  const q = Q;
  if (!idFits() || q.left) return;
  q.left = 5; q.err = ''; drawSheet();
  const b = dlg.querySelector('[data-d=close]');
  if (b) b.focus();
  q.timer = setInterval(async () => {
    if (Q !== q) return;
    const n = dlg.querySelector('.hero b');
    if (--q.left > 0) { if (n) n.textContent = q.left; return; }
    clearInterval(q.timer);
    await sheetGo();
  }, 1000);
}
// The page is plain http, where navigator.clipboard doesn't exist: copy through
// a selected field, or show the text, selected, to copy by hand. The button is
// passed in, since Safari doesn't focus one that is clicked.
function copyText(text, title, from) {
  const a = document.createElement('textarea');
  a.value = text; a.readOnly = true; a.className = 'vh';
  document.body.appendChild(a); a.select();
  try { a.setSelectionRange(0, text.length); } catch (e) { /* not everywhere */ }
  let ok = false;
  try { ok = document.execCommand('copy'); } catch (e) { /* same */ }
  a.remove();
  from.focus({ preventScroll: true });
  if (ok) return toast(t('i.copied'));
  const field = ' class="in" readonly aria-label="' + esc(title) + '"';
  openSheet({ title, draw: () => '<p class="lead">' + T('i.by_hand') + '</p>' + (text.includes('\n') ? '<textarea' + field + '>' + esc(text) + '</textarea>' : '<input' + field + ' value="' + esc(text) + '">') + '<button class="b b2" data-d="close">' + T('a.close') + '</button>' });
  const f = dlg.querySelector('.in');
  f.focus(); f.setSelectionRange(0, text.length);
}

/* ---------- painting ---------- */
// A new screen is written whole, so it fades in once and its title takes the
// focus. The 3-second status poll only patches what changed: rewriting the
// page each time replayed the fade, restarted every animation and reset
// scroll positions.
let shown = '';
function paint(key, html) {
  if (key !== shown) {
    const first = !shown;
    shown = key; app.innerHTML = html;
    const h = app.querySelector('h1');
    if (h && !first && !Q) h.focus({ preventScroll: true });
    return;
  }
  const tpl = document.createElement('div');
  tpl.innerHTML = html;
  morph(app, tpl);
}
function morph(a, b) {
  const an = a.childNodes, bn = b.childNodes;
  for (let i = 0; i < bn.length; i++) {
    const x = an[i], y = bn[i];
    if (!x) { a.appendChild(y.cloneNode(true)); continue; }
    if (x.nodeType !== y.nodeType || x.nodeName !== y.nodeName) { a.replaceChild(y.cloneNode(true), x); continue; }
    if (x.nodeName === 'CANVAS') continue;  // its size and picture belong to the map
    if (x.nodeType !== 1) { if (x.nodeValue !== y.nodeValue) x.nodeValue = y.nodeValue; continue; }
    // Form fields keep live state that attributes don't reach: replace them when they differ.
    if (/^(INPUT|SELECT|TEXTAREA)$/.test(x.nodeName)) { if (x.outerHTML !== y.outerHTML) a.replaceChild(y.cloneNode(true), x); continue; }
    for (const at of Array.from(x.attributes)) if (!y.hasAttribute(at.name)) x.removeAttribute(at.name);
    for (const at of Array.from(y.attributes)) if (x.getAttribute(at.name) !== at.value) x.setAttribute(at.name, at.value);
    morph(x, y);
  }
  while (an.length > bn.length) a.removeChild(a.lastChild);
}
// Puts the cursor in the field that has to be corrected, or typed in next.
function toField(id) {
  setTimeout(() => {
    const e = id ? document.getElementById(id) : app.querySelector('[aria-invalid=true]');
    if (!e) return;
    e.focus();
    try { e.setSelectionRange(e.value.length, e.value.length); } catch (x) { /* not a text field */ }
  }, 0);
}

/* ---------- screens ---------- */
function render() {
  if (!S && early && early.state !== 'checking') {
    paint('early', topBar() + '<div class="main"><div class="hero app">' + ic('router', 52) + '</div><h1 tabindex="-1">' + T('up.title') + '</h1><p class="lead">' + T('ota.note') + '</p><div class="card">' +
      (early.state === 'downloading' ? progress(t('ota.downloading', { v: early.version }), early.size ? early.done / early.size * 100 : 0) : working(t('up.restarting'))) + '</div></div>');
    return;
  }
  if (!S) {
    if (offline) paint('lost', offlineScreen());
    else paint('load', topBar() + '<div class="main">' + h1(T('t.status'), true) + skeleton(1, '<span class="ct"></span>') + skeleton(3) + '</div>');
    return;
  }
  document.title = tabTitle();
  const hotspot = S.wifi.via === 'hotspot';
  let h, key;
  if (erased) { h = erasedScreen(); key = 'erased'; }
  else if (view === 'wifi') { h = wifiScreen(); key = 'wifi'; }
  else if (view === 'wifipw') { h = passwordScreen(); key = 'wifipw'; }
  else if (view === 'map') { h = mapScreen(); key = 'map'; }
  else if (view === 'names') { h = namesScreen(); key = !S.names.host || F.edit ? 'names:ask' : 'names'; }
  else if (view === 'info') { h = infoScreen(); key = 'info'; }
  else if (view === 'joining' || (hotspot && S.wifi.connected && view !== 'welcome')) { const j = joiningScreen(); h = j.html; key = 'joining:' + j.how; }
  else if (hotspot) { h = welcomeScreen(); key = 'welcome'; }
  else if (offline && lostAt && Date.now() - lostAt > 15000 && !(U && U.phase !== 'error')) { h = offlineScreen(); key = 'lost'; }
  else { h = mainScreen(); key = 'main:' + tab; }
  paint(key, h + langMenuHtml());
  const cv = document.getElementById('map');
  if (cv) { map3d.mount(cv, { pick: tapNode, name: i => cut(nodeName(i), 16) }); map3d.wifi(wifiPath()); }
}

function offlineScreen() {
  return topBar() + '<div class="main"><div class="hero badc">' + ic('wifi', 38) + '</div><h1 tabindex="-1">' + T('off.title') + '</h1><p class="lead">' + T('off.lead') + '</p>' +
    '<div class="card">' + tips([t('off.power'), t('off.net')].concat(S ? t('off.addr', { host: S.wifi.hostname }) : [])) + '</div></div>';
}
function erasedScreen() {
  return topBar() + '<div class="main"><div class="hero okc">' + ic('check', 40) + '</div><h1 tabindex="-1">' + T('e.title') + '</h1><p class="lead">' + T('e.lead', { ssid: ownSsid() }) + '</p></div>';
}

function welcomeScreen() {
  return topBar() + '<div class="main"><div class="hero app">' + ic('router', 52) + '</div><h1 tabindex="-1" class="big">' + T('w.title') + '</h1><p class="lead">' + T('w.lead') + '</p>' +
    (S.wifi.ssid && S.wifi.error ? alertBox('w', t('w.failed', { ssid: S.wifi.ssid })) : '') +
    steps([t('w.s1'), t('w.s2'), t('w.s3'), t('w.s4')]) +
    '<div class="grow"></div><button class="b" data-a="towifi">' + T('w.start') + '</button></div>';
}

function setupStep(n) { return S.wifi.via === 'hotspot' ? n : 0; }
function wifiScreen() {
  let list;
  if (!W.nets) list = skeleton(4);
  else if (!W.nets.length) list = '<div class="card empty">' + ic('wifi', 38) + '<span>' + T('wf.none') + '</span>' + pill('rescan', T('a.rescan')) + '</div>';
  else list = '<div class="card">' + W.nets.map((n, i) => '<button class="r go" data-a="pick" data-v="' + i + '"><span class="tx"><span class="t1">' + esc(n.ssid) + '</span></span>' +
    (n.secure ? ic('lock', 16, 'chev') : '') + bars(wifiLevel(n.rssi)) + '<span class="vh">' + T(LEVELS[wifiLevel(n.rssi)]) + '</span>' + ic('chev', 18, 'chev') + '</button>').join('') + '</div>';
  return topBar(true, setupStep(1)) + '<div class="main">' + h1(T('wf.title'), false, W.nets && W.nets.length ? pill('rescan', T('a.rescan')) : '') + '<p class="lead">' + T('wf.lead') + '</p>' + list + '</div>';
}
function passwordScreen() {
  const n = W.sel;
  return topBar(true, setupStep(2)) + '<div class="main">' + h1(T(n.secure ? 'wf.enter' : 'wf.join_open')) + '<p class="lead">' + T(n.secure ? 'wf.password_for' : 'wf.open', { ssid: n.ssid }) + '</p>' +
    (n.secure ? '<div class="pw' + (W.err ? ' bad' : '') + '"><label for="pw">' + T('wf.password') + '</label><input id="pw" type="' + (W.show ? 'text' : 'password') + '" autocomplete="current-password" autocapitalize="none" autocorrect="off" spellcheck="false" enterkeyhint="go" placeholder="' + T('wf.short') + '"' + (W.err ? ' aria-invalid="true" aria-describedby="pw-e"' : '') + (W.busy ? ' disabled' : '') + ' value="' + esc(W.pass) + '">' + eye('eye', W.show) + '</div>' : '') +
    (W.err ? fieldErr('pw-e', W.err) : '') +
    '<button class="b" id="join" data-a="join"' + (W.busy || !passFits() ? ' disabled' : '') + '>' + T(W.busy ? 'wf.joining' : 'wf.join') + '</button>' +
    (S.wifi.via === 'hotspot' ? '' : '<div class="box">' + T('wf.home_note', { ssid: S.wifi.hotspot_ssid }) + '</div>') + '</div>';
}
function passFits() { return !W.sel.secure || W.pass.length >= 8; }
function eye(a, on) { return '<button class="ib" data-a="' + a + '" aria-pressed="' + !!on + '" aria-label="' + T('a.show') + '">' + ic(on ? 'eyeoff' : 'eye', 22) + '</button>'; }

function joiningScreen() {
  const w = S.wifi, hotspot = w.via === 'hotspot', since = joinAt ? Date.now() - joinAt : Infinity;
  if (hotspot && w.connected && w.ip) {
    const url = 'http://' + w.ip + '/';
    return { how: 'done', html: topBar(false, 4) + '<div class="main"><div class="hero okc">' + ic('check', 40) + '</div><h1 tabindex="-1" class="big">' + T('j.done') + '</h1>' +
      '<p class="lead">' + T('j.done_lead', { ssid: w.ssid }) + '</p><a class="addr" href="' + url + '">' + esc(w.ip) + '</a>' +
      steps([t('j.s1', { ssid: w.ssid }), t('j.s2'), t('j.s3')]) + '<p class="note">' + T('j.hint') + '</p><div class="grow"></div><a class="b" href="' + url + '">' + T('j.open') + '</a></div>' };
  }
  const ssid = w.ssid || joinTo || '';
  // Leaving the old network counts as a failure for a moment; no answer within
  // a minute is one, so the screen never spins forever.
  const why = !offline && JOINERRS[w.error] && !(w.error === 'failed' && since < 20000) ? w.error : hotspot && since > 60000 ? 'failed' : '';
  if (why) {
    return { how: 'bad', html: topBar(false, setupStep(3)) + '<div class="main"><div class="hero badc">' + ic(why === 'wrong_password' ? 'lock' : 'wifi', 38) + '</div><h1 tabindex="-1">' + T(JOINERRS[why][0], { ssid: ssid }) + '</h1><p class="lead">' + T(JOINERRS[why][1], { ssid: ssid }) + '</p>' +
      (why === 'wrong_password' ? '<div class="card">' + tips([t('jf.t1'), t('jf.t2'), t('jf.t3')]) + '</div>' : '') + '<div class="grow"></div>' +
      (why === 'not_found' ? '<button class="b" data-a="towifi">' + T('a.rescan') + '</button>' :
        '<button class="b" data-a="retype">' + T(why === 'wrong_password' ? 'jf.again' : 'jf.retry') + '</button><button class="b b3" data-a="towifi">' + T('jf.other') + '</button>') + '</div>' };
  }
  return { how: 'run', html: topBar(!hotspot, setupStep(3)) + '<div class="main"><div class="hero"><span class="spin lg"></span></div><h1 tabindex="-1">' + T('j.title', { ssid: ssid }) + '</h1>' +
    '<p class="lead" role="status">' + T(hotspot ? 'j.lead' : 'j.lead_home') + '</p>' +
    (hotspot ? '' : '<div class="card">' + tips([t('j.move1', { host: w.hostname }), t('j.move2', { ssid: w.hotspot_ssid })]) + '</div>') + '</div>' };
}

function mainScreen() {
  const body = tab === 'zigbee' ? zigbeeTab() : tab === 'settings' ? settingsTab() : tab === 'logs' ? logsTab() : statusTab();
  return topBar() + '<div class="main tabbed">' + body + '</div>' + tabBar();
}
// The version this router is offered, if that is news: somebody's own build
// may always go back to the official one, which is not.
function news() { const u = S.update; return u.version && !u.back && /^(idle|checking)$/.test(u.state) ? u.version : ''; }
// Every page has the tabs but those one finishes or leaves, so a dot on
// Settings, where the firmware is, shows a new version on all of them.
function tabBar() {
  const tabs = [['status', 'status', 't.status'], ['zigbee', 'mesh', 't.zigbee'], ['logs', 'list', 't.logs'], ['settings', 'tune', 't.settings']];
  return '<nav class="tabs">' + tabs.map(x => {
    const dot = x[0] === 'settings' && news();
    return '<button data-a="tab" data-v="' + x[0] + '"' + (tab === x[0] ? ' aria-current="page"' : '') + (dot ? ' aria-label="' + T('t.new', { tab: t(x[2]) }) + '"' : '') + '>' +
      '<span class="ni">' + ic(x[1], 24) + (dot ? '<i class="nd"></i>' : '') + '</span>' + T(x[2]) + '</button>';
  }).join('') + '</nav>';
}

function devName() { return S.wifi.hostname; }
// What a reset goes back to.
function ownHost() { return 'zigrouter-' + S.id.toLowerCase(); }
function ownSsid() { return 'ZigRouter-' + S.id; }
// Tells several units apart in the browser's tabs: the product, then the name
// it was given, or its ID without one. Named like the product, it says so once.
function tabTitle() {
  const name = devName().toLowerCase();
  return 'ZigRouter' + (name === 'zigrouter' ? '' : ' - ' + (name === ownHost() ? S.id : devName()));
}

// What the Zigbee side is doing: [text, line below, look, waiting].
function zbNow() {
  const e = S.efr32, z = S.zigbee;
  if (again && again.phase === 'run') return [t('zb.st_restart'), t('zb.restart_wait'), '', true];
  if (e.mode === 'bootloader') return [t('zb.mode_bootloader'), t('zb.not_routing'), 'warn'];
  if (e.mode === 'held') return [t('zb.mode_held'), t('zb.not_routing'), 'warn'];
  if (e.bridge.on) return [t('zb.st_bridge'), t('zb.not_routing'), 'warn'];
  if (alone()) return [t('zb.st_alone'), t('zb.net', { n: z.channel }), 'warn'];
  if (z.state === 'online') return [t('zb.running'), t('zb.net', { n: z.channel }), ''];
  if (z.state === 'no_network') return [t('zb.st_none'), t('zb.not_routing'), 'warn'];
  if (z.state === 'no_answer') return [t('zb.st_silent'), t('zb.module_silent'), 'bad'];
  if (z.state === 'scanning') return [t('zb.st_scan'), t('zb.scan_note'), '', true];
  if (z.state === 'choosing') return [t('zb.st_choose'), t('zb.choose_note'), 'warn'];
  if (z.state === 'joining') return [t('zb.st_join'), t('zb.join_note'), '', true];
  if (z.state === 'leaving') return [t('zb.st_leave'), t('zb.not_routing'), '', true];
  return [t('zb.st_start'), t('zb.restart_wait'), '', true];
}
// On a network by its own account, but nobody of it can be heard.
function alone() { const z = S.zigbee; return z.state === 'online' && !z.neighbors && !z.children && !!z.reports && z.reports.failed > 0; }
// The coordinator confirms every report: how long it hasn't, once two in a row went missing.
function unheard() {
  const r = S.zigbee.reports;
  if (S.zigbee.state !== 'online' || !r || !r.failed) return '';
  if (alone()) return t('zb.alone');
  if (r.last_ago == null) return t('zb.unheard_yet');
  return r.last_ago > Math.max(180, S.report_interval * 2.2) ? t('zb.unheard', { t: ago(r.last_ago) }) : '';
}
const ZERRS = { not_open: 'zerr.not_open', no_network_found: 'zerr.no_network_found', scan_failed: 'zerr.scan_failed', join_failed: 'zerr.join_failed', start_failed: 'zerr.start_failed', removed: 'zerr.removed', was_coordinator: 'zerr.was_coordinator' };
// The module still has the network it ran as a coordinator, and loses it by joining another.
function oldNet() { return S.zigbee.state === 'no_network' && S.zigbee.error === 'was_coordinator'; }
function stackName() { return S.zigbee.stack ? 'EmberZNet ' + S.zigbee.stack : '—'; }
// The name given in Tasmota, else the model, else the address.
function deviceName(n) { const d = N.by[n]; return d && (d[1] || d[2]) || hex4(n); }
function nodeLabel(n) { return n === 0 ? B.name || t('m.coordinator') : deviceName(n); }
// The coordinator's own web page, once its address is known.
function coordHost() { return S.wifi.via === 'hotspot' ? '' : (S.names && S.names.host) || (S.relay && S.relay.bridge) || ''; }
function coordUrl() { const h = coordHost(); return h && (h === S.names.host || B.name) ? 'http://' + h + '/' : ''; }
// What it is called, asked of the coordinator itself: a bridge of this family
// lets any page read that. Others don't, and stay "Coordinator".
let B = { host: '', name: '', product: '' };
async function askBridge() {
  const host = coordHost();
  if (host === B.host) return;
  B = { host: host, name: '', product: '' };
  if (!host) return;
  try {
    const r = await call('http://' + host + '/api/reach', { referrerPolicy: 'no-referrer' }, 8000), j = JSON.parse(r.text);
    if (!r.ok || host !== B.host || typeof j.name !== 'string') return;
    B.name = cut(j.name, 40); B.product = typeof j.product === 'string' ? cut(j.product, 40) : '';
    if (!busyInput()) render();
  } catch (e) { /* it isn't one, or it is away */ }
}
// It opens beside this page and isn't told where the visitor came from, like a typed address.
function newTab(url) { return ' href="' + esc(url) + '" target="_blank" rel="noreferrer" title="' + T('co.open') + '"'; }
function cut(s, n) { const a = Array.from(s); return a.length > n ? a.slice(0, n - 1).join('') + '…' : s; }
function parentRow() {
  const h = S.zigbee.next_hop, url = h && h.node === 0 ? coordUrl() : '';
  return url ? '<a class="r"' + newTab(url) + '><span class="k">' + T('k.parent') + '</span><span class="v">' + esc(nodeLabel(0)) + '</span>' + ic('ext', 18, 'chev') + '</a>' :
    row(T('k.parent'), h ? esc(nodeLabel(h.node)) : T('zb.finding'));
}

function statusTab() {
  const w = S.wifi, z = S.zigbee, h = z.next_hop, on = z.state === 'online', now = zbNow(), quiet = unheard(), relays = on && !alone() && !S.efr32.bridge.on && S.efr32.mode === 'running' && !now[3];
  return h1(T('t.status'), true) + lost() + (notice ? alertBox(notice.cls, notice.text) : '') +
    (news() ? '<div class="card"><button class="r go" data-a="offer"><span class="tile">' + ic('download', 22) + '</span><span class="tx"><span class="t1">' + T('ota.new', { v: news() }) + '</span></span>' + ic('chev', 18, 'chev') + '</button></div>' : '') +
    (quiet ? alertBox('w', quiet, alone() ? pill('gozigbee', 'Zigbee') : pill('testlink', T('zb.test'))) : '') +
    '<div class="card"><div class="r"><span class="ct' + (relays ? ' on' : '') + '">' + ic('router', 30) + '</span><span class="tx"><span class="t1">' + esc(devName()) + '</span><span class="t2' + (now[2] ? ' ' + now[2] : '') + '" role="status">' + (now[3] ? '<i class="dot"></i>' : '') + esc(now[0]) + '</span></span></div>' +
    (relays ? parentRow() + (h && h.lqi ? row(T('k.parent_signal'), bars(map3d.tier(h.lqi)) + esc(lqiWord(h.lqi)), map3d.tier(h.lqi) === 1 ? 'warn' : '') : '') + row(T('k.through'), esc(z.children)) : '') + '</div>' +
    (z.state === 'no_network' ? '<button class="b" data-a="tab" data-v="zigbee">' + T('zb.join') + '</button>' : '') +
    '<div class="card">' + (w.connected ? row('Wi-Fi', bars(wifiLevel(w.rssi)) + T(LEVELS[wifiLevel(w.rssi)]), wifiLevel(w.rssi) === 1 ? 'warn' : '') : row('Wi-Fi', T('s.hotspot'), 'warn')) +
    row(T('k.uptime'), esc(dur(S.uptime))) + row(T('k.firmware'), esc(S.version)) +
    '<button class="r go" data-a="info"><span class="tx">' + T('i.title') + '</span>' + ic('chev', 18, 'chev') + '</button></div>';
}

/* ---------- more information ---------- */
function infoScreen() {
  const w = S.wifi, z = S.zigbee, h = z.next_hop, on = z.state === 'online';
  return topBar(true) + '<div class="main tabbed">' + h1(T('i.title')) + lost() + hd('ZigRouter') + '<div class="card">' +
    row(T('k.firmware'), esc(S.version)) + row(T('k.build'), esc(S.build)) + row(T('k.reset'), esc(S.reset_reason)) + row(T('k.memory'), T('s.free', { n: kb(S.heap) })) +
    row(T('k.chip'), esc(pair(S.chip, S.cpu_mhz + ' MHz'))) + row(T('k.flash'), esc(S.flash / 1048576 + ' MB')) + (S.migrated ? row(T('k.migrated'), T('s.from_tasmota')) : '') + '</div>' +
    hd('Wi-Fi') + '<div class="card">' + row(T('k.network'), esc(w.ssid || '—')) + (w.connected ? row(T('k.signal'), esc(w.rssi + ' dBm')) + row(T('k.channel'), esc(w.channel)) : '') +
    row(T('k.address'), esc(w.ip || '—')) + row(T('k.host'), esc(w.hostname + '.local')) + macRow(w.mac) + '</div>' +
    hd('Zigbee') + '<div class="card">' + row(T('k.firmware'), esc(stackName())) + row(T('k.tx_power'), T('zb.tx_max')) +
    (on ? row(T('k.channel'), esc(z.channel)) + (h ? row(T('k.parent_signal'), esc(rawSignal(h))) : '') + row(T('k.node'), esc(hex4(z.node))) + row('PAN', esc(hex4(z.pan))) : '') + (z.eui64 ? row(T('k.eui'), '0x' + esc(z.eui64)) : '') + '</div>' +
    '<button class="b b2" data-a="copyinfo">' + T('i.copy') + '</button><p class="note">' + T('i.copy_note') + '</p></div>' + tabBar();
}
function rawSignal(h) { return pair('LQI ' + (h.lqi || '—'), h.rssi != null ? h.rssi + ' dBm' : ''); }
// For a report of a problem: nothing that names the network, its addresses or its devices.
function infoText() {
  const w = S.wifi, z = S.zigbee, h = z.next_hop, r = z.reports;
  return ['ZigRouter ' + S.version + ' (' + S.build + ')', 'core ' + S.core + ', sdk ' + S.sdk, S.chip + ', ' + S.cpu_mhz + ' MHz, ' + S.flash / 1048576 + ' MB flash',
    'up ' + S.uptime + ' s, last reset: ' + S.reset_reason, 'heap ' + S.heap + ' free, largest ' + S.heap_max_block,
    'wifi: ' + (w.connected ? w.rssi + ' dBm, channel ' + w.channel : 'not connected ' + w.error), 'module: ' + S.efr32.mode + ', bridge ' + (S.efr32.bridge.on ? 'on' : 'off'),
    'zigbee: ' + z.state + (z.error ? ' (' + z.error + ')' : '') + ', ' + stackName(),
    z.state === 'online' ? 'channel ' + z.channel + ', neighbors ' + z.neighbors + ', children ' + z.children + (h ? ', next hop ' + (h.node ? 'router' : 'coordinator') + ' LQI ' + h.lqi + ' ' + h.rssi + ' dBm' : '') : '',
    r ? 'reports: ' + r.ok + ' confirmed, ' + r.failed + ' failed' + (r.last_ago != null ? ', last ' + r.last_ago + ' s ago' : '') + ', every ' + S.report_interval + ' s' : '',
    S.relay && S.relay.key ? 'wifi path: ' + (S.relay.on ? S.relay.linked ? 'linked' : 'not linked' : 'off') + (S.relay.used_ago != null ? ', ' + S.relay.sent + ' delivered, ' + S.relay.failed + ' failed, ' + S.relay.heard + ' from devices, last ' + S.relay.used_ago + ' s ago' : '') : ''].filter(Boolean).join('\n');
}

/* ---------- Zigbee ---------- */
function pairing() {
  const z = S.zigbee, e = S.efr32;
  if ((again && again.phase === 'run') || e.mode !== 'running') return '';
  if (e.bridge.on) return alertBox('w', t('zb.bridge_note'), pill('bridge', T('zb.bridge_stop')));
  const err = ZERRS[z.error] ? alertBox(z.error === 'not_open' || oldNet() ? 'w' : '', t(ZERRS[z.error])) : '';
  if (z.state === 'no_answer') {
    const held = Date.now() < pressing;
    return alertBox('', t('zb.silent_note')) + '<div class="card">' + (held ? working(t('zb.pressing')) : action('zbpress', T('zb.press'))) + '</div><p class="note">' + T('zb.press_note') + '</p>';
  }
  if (z.state === 'no_network') return err + failed('zigbee') + '<button class="b" data-a="zbjoin">' + (oldNet() ? T('zb.join') + '…' : T(err ? 'zb.join_again' : 'zb.join')) + '</button><p class="note">' + T('zb.pairing_note', { s: z.search_left }) + '</p>';
  if (z.state === 'scanning') return '<p class="note">' + T('zb.scan_hint') + '</p>';
  if (z.state === 'choosing') {
    return hd(T('zb.found')) + '<div class="card">' + (z.networks || []).map((n, i) =>
      '<button class="r go" data-a="zbpick" data-v="' + i + '"><span class="tx"><span class="t1">' + T('zb.net', { n: n.channel }) + '</span><span class="t2">PAN ' + esc(hex4(n.pan)) + '</span></span>' + bars(map3d.tier(n.lqi)) + '<span class="vh">' + esc(lqiWord(n.lqi)) + '</span>' + ic('chev', 18, 'chev') + '</button>').join('') +
      '</div><button class="b b2" data-a="zbjoin">' + T('zb.join_again') + '</button>';
  }
  return '';
}
function pingRow() {
  const p = S.zigbee.ping;
  if (!(pinged && pinged.phase === 'run')) return action('zbping', T('zb.ping'));
  const now = p && p.id !== pinged.was ? p : null;
  return working(t('zb.pinging'), now ? Math.max(now.sent, 1) + '/' + now.of : '');
}
function pingResult() {
  const p = S.zigbee.ping;
  if (!pinged || pinged.phase === 'run') return '';
  if (pinged.phase === 'bad' || !p) return alertBox('', t('zb.ping_failed'));
  const o = { node: nodeLabel(p.node), ok: p.ok, of: p.of, avg: p.avg, min: p.min, max: p.max, lqi: p.lqi, rssi: p.rssi };
  if (!p.ok) return alertBox('', t('zb.ping_none', o));
  return alertBox(p.ok === p.of ? 'g' : 'w', t(p.ok === p.of ? 'zb.ping_ok' : 'zb.ping_some', o) + ' ' + t('zb.ping_time', o));
}

// The Wi-Fi path to the bridge. '': none was set up, or it is switched off.
function wifiPath() {
  const r = S.relay;
  return !r || !r.on || !r.key ? '' : !r.linked ? 'lost' : r.used_ago != null && r.used_ago < 60 ? 'used' : 'ready';
}
// Only for whom it concerns: a bridge has set it up, or it was switched off here.
function wifiCard() {
  const r = S.relay, now = wifiPath();
  if (!r || (r.on && !r.key)) return '';
  const how = !r.on ? t('rl.off') : now === 'lost' ? t('rl.wait') : r.used_ago != null ? t('rl.used', { t: ago(r.used_ago) }) : t('rl.none');
  return hd(T('h.wifipath')) + '<div class="card"><div class="r"><span class="tx"><span class="t1" id="rl-l">' + T('rl.title') + '</span><span class="t2">' + esc(how) + '</span></span>' +
    '<button class="sw" role="switch" aria-checked="' + r.on + '" aria-labelledby="rl-l" data-a="relay"><i></i></button></div></div>' + failed('relay') + '<p class="note">' + T('rl.note') + '</p>';
}

function zigbeeTab() {
  const z = S.zigbee, br = S.efr32.bridge, r = z.reports, run = again && again.phase === 'run', on = z.state === 'online' && !br.on && !run, now = zbNow(), h = z.next_hop;
  const opts = INTERVALS.map(x => '<option value="' + x[0] + '"' + (x[0] === S.report_interval ? ' selected' : '') + '>' + T(x[1]) + '</option>').join('') +
    (INTERVALS.some(x => x[0] === S.report_interval) ? '' : '<option selected value="' + S.report_interval + '">' + T('fmt.s', { s: S.report_interval }) + '</option>');
  return h1(T('t.zigbee'), true) + lost() +
    '<div class="card"><div class="r"><span class="tile">' + (now[3] ? '<span class="spin"></span>' : ic('mesh', 24)) + '</span><span class="tx" role="status"><span class="t1' + (now[2] === 'bad' ? ' bad' : '') + '">' + esc(now[0]) + '</span><span class="t2">' + esc(now[1]) + '</span></span>' +
    (z.state === 'scanning' && z.search_left && !run ? '<span class="left" aria-hidden="true">' + T('fmt.s', { s: z.search_left }) + '</span>' : '') + '</div></div>' + pairing() + (alone() && on ? alertBox('w', t('zb.alone')) : '') +
    '<div class="card">' + (on ? '<button class="r go" data-a="map"><span class="tile">' + ic('hub', 24) + '</span><span class="tx"><span class="t1">' + T('h.map') + '</span><span class="t2">' + T('zb.map_note') + '</span></span>' + ic('chev', 18, 'chev') + '</button>' : '') + namesRow() + '</div>' +
    (on ? hd(T('h.link')) + '<div class="card" id="link">' + parentRow() + (h ? row(T('k.signal'), esc(rawSignal(h))) : '') + row(T('k.children'), esc(z.children)) + row(T('k.neighbors'), esc(z.neighbors)) + pingRow() + '</div>' + pingResult() : '') +
    hd(T('h.reports')) + '<div class="card"><div class="f"><label for="every">' + T('k.interval') + '</label><select id="every" data-a="interval">' + opts + '</select></div>' +
    (on ? row(T('k.last_report'), r && r.last_ago != null ? T('zb.ago', { t: ago(r.last_ago) }) : T('zb.never'), unheard() ? 'warn' : '') +
      (sent && sent.phase === 'run' ? working(t('zb.report_sending')) : action('zbreport', T('zb.report_now'))) : '') + '</div>' + failed('interval') +
    (sent && sent.phase !== 'run' ? alertBox(sent.phase === 'ok' ? 'g' : '', t(sent.phase === 'ok' ? 'zb.report_ok' : 'zb.report_bad')) : '') +
    '<p class="note">' + T('zb.reports_note') + '</p>' + wifiCard() +
    hd(T('h.module')) + '<div class="card">' +
    '<div class="r"><span class="tx"><span class="t1" id="br-l">' + T('zb.bridge') + '</span><span class="t2">' + (br.on && br.port ? esc(pair('TCP ' + (S.wifi.ip || '') + ':' + br.port, br.client ? t('zb.bridge_client', { ip: br.client }) : '')) : T('zb.bridge_off')) + '</span></span>' +
    '<button class="sw" role="switch" aria-checked="' + br.on + '" aria-labelledby="br-l" data-a="bridge"' + (run ? ' disabled' : '') + '><i></i></button></div>' +
    (run ? working(t('zb.restarting')) : action('zbreset', T('zb.restart'))) + '</div>' + failed('bridge') +
    (again && again.phase === 'ok' ? alertBox('g', t(z.state === 'online' ? 'zb.restarted' : 'zb.restarted_none', { s: (again.took / 1000).toFixed(1) })) : '') +
    (again && again.phase === 'bad' ? alertBox('', t('zb.restart_bad')) : '') +
    (on ? '<div class="card">' + action('zbleave', T('zb.leave'), 'red') + '</div>' : '');
}

/* ---------- device names ---------- */
const NERRS = { bad_address: 'nerr.address', no_connection: 'nerr.connection', no_answer: 'nerr.answer', password: 'nerr.password', not_tasmota: 'nerr.not_tasmota', not_zigbee: 'nerr.not_zigbee', interrupted: 'nerr.interrupted', unknown_node: 'nerr.unknown_node', save_failed: 'nerr.save', no_wifi: 'nerr.wifi', no_memory: 'ota.e_memory', in_use: 'ota.e_in_use', busy: 'up.busy', unreached: 'a.failed' };
function namesAge() { const a = S.names.age; return a == null ? '' : t('nm.read_ago', { t: ago(a) }); }
function namesRow() {
  const n = S.names || {};
  return '<button class="r go" data-a="names"><span class="tile">' + ic('tag', 22) + '</span><span class="tx"><span class="t1">' + T('nm.title') + '</span><span class="t2">' +
    esc(n.host ? pair(t('nm.count', { n: n.count }), namesAge()) : t('nm.show_note')) + '</span></span>' + ic('chev', 18, 'chev') + '</button>';
}
// Why the last question from this page failed: about one node, or null for all of them.
function namesError(node) {
  if (!asked || asked.wait || asked.node !== node) return '';
  return asked.err || S.names.error || '';
}
function namesText(e) { return t(NERRS[e] || 'nerr.answer', { ip: asked.ip || S.names.tried || S.names.host }); }
function namesFail(node) { const e = namesError(node); return e ? alertBox('', namesText(e)) : ''; }
function namesReading(node) { return !!(asked && asked.wait && asked.node === node); }
function askRow(n) { return namesReading(n) ? working(t('nm.asking')) : '<button class="r lnk" data-a="nameone" data-v="' + n + '">' + T(N.by[n] ? 'nm.ask_again' : 'nm.ask') + '</button>'; }
function namesForm() {
  const run = namesReading(null), e = namesError(null), lock = F.lock || e === 'password';
  if (lock) F.lock = true;
  const near = /^\d+\.\d+\.\d+\./.exec(S.wifi.ip || '') || ['192.168.1.'];
  const ipBad = e && e !== 'password', pwBad = e === 'password' && asked.pass;
  return h1(T('nm.title')) + '<p class="lead">' + T('nm.lead') + '</p>' + lost() +
    '<div class="pw' + (ipBad ? ' bad' : '') + '"><label for="ip">' + T('nm.ip') + '</label><input id="ip" type="text" inputmode="decimal" autocomplete="off" autocapitalize="none" autocorrect="off" spellcheck="false" enterkeyhint="go" placeholder="' + esc(near[0] + '20') + '" value="' + esc(F.ip) + '"' + (ipBad ? ' aria-invalid="true" aria-describedby="ip-e"' : '') + (run ? ' disabled' : '') + '></div>' +
    (ipBad ? fieldErr('ip-e', namesText(e)) : '') +
    (lock ? '<div class="pw' + (pwBad ? ' bad' : '') + '"><label for="tp">' + T('wf.password') + '</label><input id="tp" type="' + (F.show ? 'text' : 'password') + '" autocomplete="off" autocapitalize="none" autocorrect="off" spellcheck="false" enterkeyhint="go" value="' + esc(F.pass) + '"' + (pwBad ? ' aria-invalid="true" aria-describedby="tp-e"' : '') + (run ? ' disabled' : '') + '>' + eye('tpeye', F.show) + '</div>' +
      (pwBad ? fieldErr('tp-e', namesText(e)) : '<p class="note">' + T('nm.locked') + '</p>') : '') +
    '<button class="b" data-a="nameall"' + (run ? ' disabled' : '') + '>' + (run ? T('nm.reading') + (S.names.done ? ' ' + esc(S.names.done) : '') : T('nm.read')) + '</button>' +
    (S.names.host ? '<button class="b b3" data-a="nameedit"' + (run ? ' disabled' : '') + '>' + T('nm.keep', { ip: S.names.host }) + '</button>' : '') +
    '<p class="note">' + T('nm.ip_note') + '</p>';
}
function kindIcon(type) { return ['hub', 'mesh', 'sensor', 'chip'][type]; }
function nameRow(d) {
  const open = F.open === d[0], title = d[1] || d[2] || hex4(d[0]), i = M ? M.nodes.findIndex(n => n[0] === d[0]) : -1, ls = i > 0 ? nodeLinks(i) : [];
  return '<button class="r" data-a="nameopen" data-v="' + d[0] + '" aria-expanded="' + open + '"><span class="tile">' + ic(kindIcon(i > 0 ? M.nodes[i][1] : 3), 22) + '</span><span class="tx"><span class="t1">' + esc(title) + '</span>' +
    (title === hex4(d[0]) ? '' : '<span class="t2">' + esc(pair(d[1] && d[2], hex4(d[0]))) + '</span>') + '</span>' + (ls.length ? bars(map3d.tier(ls[0].q)) + '<span class="vh">' + esc(lqiWord(ls[0].q)) + '</span>' : '') + ic('chev', 18, 'chev ' + (open ? 'up' : 'down')) + '</button>' +
    (open ? '<div class="more">' + (d[2] ? row(T('k.model'), esc(d[2])) : '') + (i > 0 ? row(T('k.type'), esc(nodeKind(i))) : '') +
      (i > 0 ? '<button class="r lnk" data-a="nameonmap" data-v="' + i + '">' + T('nm.on_map') + '</button>' : '') + askRow(d[0]) + '</div>' + namesFail(d[0]) : '');
}
function namesScreen() {
  const n = S.names, run = namesReading(null);
  if (!n.host || F.edit) return topBar(true) + '<div class="main tabbed">' + namesForm() + '</div>' + tabBar();
  const q = F.q.trim().toLowerCase(), by = (a, b) => (a[1] || a[2] || hex4(a[0])).localeCompare(b[1] || b[2] || hex4(b[0]), L, { numeric: true });
  const hits = N.list.filter(d => !q || [d[1], d[2], hex4(d[0])].some(x => x.toLowerCase().includes(q))).sort(by);
  const some = hits.filter(d => d[1]), none = hits.filter(d => !d[1]);
  return topBar(true) + '<div class="main tabbed">' + h1(T('nm.title'), false, pill('nameall', T('nm.again'), run)) + lost() +
    '<div class="card">' + (run ? working(t('nm.reading'), n.done ? String(n.done) : '') : '<div class="r"><span class="tile">' + ic('tag', 22) + '</span><span class="tx"><span class="t1">' + T('nm.count', { n: n.count }) + '</span><span class="t2">' + esc(namesAge()) + '</span></span></div>') +
    '<a class="r"' + newTab(coordUrl()) + '><span class="k">' + esc(B.product || 'Tasmota') + '</span><span class="v">' + esc(B.name || n.host) + '</span>' + ic('ext', 18, 'chev') + '</a></div>' +
    namesFail(null) + (n.other && !run ? alertBox('w', t('nm.other')) : '') +
    (N.list.length > 7 ? '<div class="pw">' + ic('search', 20) + '<input id="nq" type="text" inputmode="search" autocomplete="off" autocapitalize="none" autocorrect="off" spellcheck="false" enterkeyhint="search" aria-label="' + T('nm.search') + '" placeholder="' + T('nm.search') + '"></div>' : '') +
    (n.count && !N.list.length ? skeleton(3, '<span class="tile"></span>') : '') +
    (some.length ? hd(T('nm.named', { n: some.length })) + '<div class="card">' + some.map(nameRow).join('') + '</div>' : '') +
    (none.length ? hd(T('nm.nameless', { n: none.length })) + '<div class="card">' + none.map(nameRow).join('') + '</div><p class="note">' + T('nm.how', { a: hex4(none[0][0]) }) + '</p>' : '') +
    (!hits.length && (q || !n.count) ? '<div class="card empty">' + ic(q ? 'search' : 'tag', 34) + '<span>' + T(q ? 'nm.no_match' : 'nm.empty') + '</span></div>' : '') + (n.count >= 99 ? '<p class="note">' + T('nm.most') + '</p>' : '') +
    '<div class="card"><button class="r go" data-a="nameedit"' + (run ? ' disabled' : '') + '><span class="tx">' + T('nm.change') + '</span>' + ic('chev', 18, 'chev') + '</button>' + action('nameforget', T('nm.forget'), 'red', run) + '</div>' +
    '<p class="note">' + T('nm.note') + '</p></div>' + tabBar();
}
async function askNames(node) {
  const b = node == null ? { action: 'read' } : { action: 'read_one', node: node };
  asked = { node: node, wait: true, err: '' };
  if (node == null && (F.edit || !S.names.host)) {
    // A pasted address of its web page will do.
    F.ip = F.ip.trim().replace(/^https?:\/\//i, '').replace(/\/.*$/, '');
    asked.ip = b.host = F.ip;
    if (F.pass) asked.pass = b.password = F.pass;
    if (!/^(\d{1,3}\.){3}\d{1,3}$/.test(F.ip) || F.ip.split('.').some(x => x > 255)) { asked.wait = false; asked.err = 'bad_address'; render(); toField(); return; }
  }
  S.names = Object.assign({}, S.names, { state: 'reading', error: '', done: 0 }); render();
  try { await api('/api/names', b); } catch (e) { asked.wait = false; asked.err = e.code || 'unreached'; toField(); }
  poll();
}
function openNames() { F = { ip: '', pass: '', show: false, q: '', edit: false, open: null, back: view }; if (!(asked && asked.wait)) asked = null; view = 'names'; render(); window.scrollTo(0, 0); }

/* ---------- the network map ---------- */
function nodeName(i) {
  const n = M && M.nodes[i];
  return !n ? '' : i === 0 ? devName() : n[1] === 0 ? nodeLabel(0) : deviceName(n[0]);
}
function nodeKind(i) { return t(i === 0 ? 'm.this' : ['m.coordinator', 'm.router', 'm.end', 'm.unknown'][M.nodes[i][1]]); }
// A coordinator's address is always 0, so it tells nothing.
function nodeAddr(i) { return M.nodes[i][1] === 0 && i ? '' : hex4(M.nodes[i][0]); }
function nodeModel(i) { const d = N.by[M.nodes[i][0]]; return M.nodes[i][1] === 0 && i ? B.product : d && d[2] || ''; }
function about(i) {
  const name = nodeName(i), also = i && M.nodes[i][1] === 0 ? B.product : nodeAddr(i);
  return pair(nodeKind(i) === name ? '' : nodeKind(i), also === name ? '' : also);
}
function nodeLinks(i) {
  return map3d.links().filter(l => l.a.i === i || l.b.i === i).map(l => {
    const mine = l.a.i === i;
    return { to: mine ? l.b.i : l.a.i, hears: mine ? l.ab : l.ba, heard: mine ? l.ba : l.ab, q: l.q };
  }).sort((a, b) => b.q - a.q);
}
function pickNode(i) { mapPick = i === mapPick ? -1 : i; map3d.pick(mapPick); render(); }
// A coordinator with a known address: a tap also opens its web page.
function nodeUrl(i) { return i > 0 && M.nodes[i] && M.nodes[i][1] === 0 ? coordUrl() : ''; }
function tapNode(i) {
  const url = nodeUrl(i);
  if (url) { mapPick = -1; window.open(url, '_blank', 'noreferrer'); }
  pickNode(i);
}
function nodeRow(i, text, extra) {
  const url = nodeUrl(i);
  return (url ? '<a' + newTab(url) : '<button') + ' class="r" data-a="node" data-v="' + i + '"' + (extra || '') + '><span class="tile">' + ic(i === 0 ? 'router' : kindIcon(M.nodes[i][1]), 22) + '</span><span class="tx">' + text + '</span>' + (url ? ic('ext', 18, 'chev') + '</a>' : '</button>');
}
const AIR = { used: 'm.w_used', ready: 'm.w_ready', lost: 'm.w_lost' };
// The other end of the Wi-Fi path, for the two nodes that have one, else -1.
function wifiEnd(i) {
  const c = wifiPath() ? M.nodes.findIndex((n, k) => k && n[1] === 0) : -1;
  return c < 0 ? -1 : i === 0 ? c : i === c ? 0 : -1;
}
async function loadMap() {
  clearTimeout(mapTimer);
  if (view !== 'map') return;
  try {
    const m = await api('/api/map');
    if (view !== 'map') return;
    // Nothing drawn since it started: draw now.
    if (m.state === 'idle') { drawMap(); return; }
    M = m; M.at = Date.now(); mapErr = false;
    const h = S.zigbee.next_hop;
    render();
    map3d.data(M, h ? h.node : null);
    if (mapPick >= M.nodes.length) mapPick = -1;
    render();
  } catch (e) { mapErr = true; render(); }
  if (mapErr || M.state === 'running') mapTimer = setTimeout(loadMap, 1500);
}
function openMap() { mapPick = -1; map3d.pick(-1); mapErr = false; view = 'map'; render(); window.scrollTo(0, 0); loadMap(); }
async function drawMap() {
  clearTimeout(mapTimer);
  mapPick = -1; map3d.pick(-1); map3d.clear(); M = null; mapErr = false; render(); window.scrollTo(0, 0);
  try { await api('/api/map', {}); } catch (e) {
    if (view !== 'map') return;
    // It looks for an update right now: a second or two.
    if (e.code === 'busy') { mapTimer = setTimeout(drawMap, 1500); return; }
    mapErr = true; render(); return;
  }
  loadMap();
}
function mapScreen() {
  // Without a coordinator on the map there is nowhere for the arc to end.
  const run = !M || M.state === 'running', arc = M && wifiEnd(0) >= 0, p = M && mapPick >= 0 ? M.nodes[mapPick] : null;
  const key = (c, k) => '<span><i class="mc-' + c + '"></i>' + T(k) + '</span>', lk = (n, k) => '<span><i class="ln l' + n + '"></i>' + T(k) + '</span>';
  let side = '';
  if (p) {
    const ls = nodeLinks(mapPick), far = wifiEnd(mapPick), air = wifiPath();
    side = hd(esc(nodeName(mapPick))) + '<div class="card">' + row(T('k.type'), esc(nodeKind(mapPick))) + (nodeModel(mapPick) ? row(T('k.model'), esc(nodeModel(mapPick))) : '') + (nodeAddr(mapPick) ? row(T('k.node'), nodeAddr(mapPick)) : '') +
      (/[1-9a-f]/.test(p[3]) ? row(T('k.eui'), '0x' + esc(p[3])) : '') + (p[2] === 3 ? row(T('k.state'), T('m.silent'), 'warn') : '') +
      (mapPick && p[1] ? askRow(p[0]) : '') + (nodeUrl(mapPick) ? '<a class="r lnk"' + newTab(nodeUrl(mapPick)) + '><span class="tx">' + T('co.open') + '</span>' + ic('ext', 18, 'chev') + '</a>' : '') + '</div>' + namesFail(p[0]) +
      (far < 0 ? '' : hd(T('h.wifipath')) + '<div class="card">' + nodeRow(far, '<span class="t1 el">' + esc(nodeName(far)) + '</span><span class="facts">' + bars(air === 'lost' ? 0 : wifiLevel(S.wifi.rssi)) + '<span>' + T(AIR[air]) + '</span></span>') + '</div>') +
      (ls.length ? hd(T('m.links')) + '<div class="card">' + ls.map(l => nodeRow(l.to, '<span class="t1 el">' + esc(nodeName(l.to)) + '</span><span class="facts">' + bars(map3d.tier(l.q)) + '<span>' + esc(lqiWord(l.q)) + '</span><span>' +
        (l.hears && l.heard ? T('m.both', { a: l.hears, b: l.heard }) : l.q ? T('m.one', { a: l.q }) : '') + '</span></span>')).join('') + '</div>' : '');
  }
  const rank = i => i === 0 ? 0 : M.nodes[i][1] === 0 ? 1 : 2;
  const list = M && M.nodes.length ? hd(T('m.nodes')) + '<div class="card">' + M.nodes.map((n, i) => i).sort((a, b) => rank(a) - rank(b) || nodeName(a).localeCompare(nodeName(b), L, { numeric: true })).map(i => {
    const n = M.nodes[i], ls = nodeLinks(i), q = ls.length ? ls[0].q : 0;
    return nodeRow(i, '<span class="t1 el">' + esc(nodeName(i)) + '</span>' + (about(i) ? '<span class="t2">' + esc(about(i)) + '</span>' : '') + '<span class="facts">' + bars(map3d.tier(q)) + '<span>' + esc(lqiWord(q)) + '</span>' +
      (n[2] === 3 ? '<span class="bad">' + T('m.silent') + '</span>' : '<span>' + esc(pair(t(ls.length === 1 ? 'm.count1' : 'm.count', { n: ls.length }), wifiEnd(i) < 0 ? '' : 'Wi-Fi')) + '</span>') + '</span>', i === mapPick ? ' aria-current="true"' : '');
  }).join('') + '</div>' : '';
  const off = mapErr && S.zigbee.state !== 'online';
  return topBar(true) + '<div class="main tabbed">' + h1(T('h.map'), false, pill('redraw', T('m.redraw'), run && !mapErr)) +
    '<p class="lead" role="status">' + (mapErr ? '' : run ? T('m.running') : T('m.done', { n: M.nodes.length, l: map3d.links().length, t: ago(M.age + (Date.now() - M.at) / 1000) })) + '</p>' + (offline ? lost() : mapErr ? alertBox(off ? 'w' : '', t(off ? 'm.failed' : 'a.failed'), off ? pill('gozigbee', 'Zigbee') : '') : '') +
    '<div class="card stage"><canvas id="map" tabindex="0" role="img" aria-label="' + T('m.hint') + '"></canvas><div class="zm"><button data-a="zoomin" aria-label="' + T('m.zoom_in') + '">' + ic('plus', 20) + '</button><button data-a="zoomout" aria-label="' + T('m.zoom_out') + '">' + ic('minus', 20) + '</button></div>' +
    (run && !mapErr ? '<div class="wait" aria-hidden="true"><span class="spin"></span>' + (M ? T('m.found', { n: M.nodes.length }) : '') + '</div>' : '') + '</div>' +
    '<div class="key">' + key('self', 'm.this') + key('coord', 'm.coordinator') + key('node', 'm.router') + '</div>' +
    '<div class="key">' + lk(4, 'm.strong') + lk(3, 'm.good') + lk(2, 'm.fair') + lk(1, 'm.weak') + (arc ? lk('w', 'h.wifipath') : '') + '</div>' +
    '<p class="note">' + T('m.hint') + (arc ? ' ' + T('m.hint_wifi') : '') + (coordUrl() ? ' ' + T('m.hint_open') : '') + '</p>' + side + (M && M.nodes.length > 1 && !(S.names && S.names.host) ? '<div class="card">' + namesRow() + '</div>' : '') + list + '</div>' + tabBar();
}

/* ---------- settings ---------- */
const OTAERRS = { unsigned: 'ota.e_signature', bad_signature: 'ota.e_signature', no_wifi: 'ota.e_wifi', no_time: 'ota.e_time', no_connection: 'ota.e_server', no_answer: 'ota.e_server', bad_answer: 'ota.e_answer', too_many: 'ota.e_many', bad_certificate: 'ota.e_cert', no_memory: 'ota.e_memory', no_space: 'up.no_space', interrupted: 'ota.e_cut', wrong_checksum: 'up.verify_failed', write_failed: 'up.verify_failed', changed: 'ota.e_changed', in_use: 'ota.e_in_use', busy: 'up.busy', unreached: 'a.failed' };
function progress(text, pct) {
  return '<div class="r"><span class="tx">' + esc(text) + '<span class="prog" role="progressbar" aria-label="' + esc(text) + '" aria-valuemin="0" aria-valuemax="100" aria-valuenow="' + pct.toFixed(0) + '"><i style="width:' + pct.toFixed(0) + '%"></i></span></span><span class="left" aria-hidden="true">' + pct.toFixed(0) + '%</span></div>';
}
// The rows below the version: what runs now, or what the last check found.
function otaRows() {
  const u = S.update;
  if (U && U.phase === 'upload') return progress(t('up.uploading'), U.pct);
  if (U && U.phase === 'restart') return working(t(U.plain ? 'a.restart_wait' : 'up.restarting'));
  if (u.state === 'checking') return working(t('ota.checking'));
  if (u.state === 'downloading') return progress(t('ota.downloading', { v: u.version }), u.size ? (u.done || 0) / u.size * 100 : 0);
  return (u.checked_ago != null && !u.version ? row(T('ota.online'), esc(pair(t('ota.latest'), t('ota.checked', { t: ago(u.checked_ago) })))) : '') + action('otacheck', T('ota.check'));
}
function otaOffer() {
  const u = S.update, n = u.notes || {}, list = n[L] || n[DEFLANG] || [];
  if (!u.version || u.state !== 'idle' || U && U.phase !== 'error') return '';
  // Somebody's own build is offered the newest release whatever its number.
  return '<h2 class="hd" id="offer" tabindex="-1">' + T(u.back ? 'ota.back' : 'ota.new', { v: u.version }) + '</h2><div class="card">' +
    (list.length ? '<ul class="notes">' + list.map(x => '<li>' + esc(x) + '</li>').join('') + '</ul>' : row(T('k.firmware'), esc(u.version))) + '</div>' +
    '<button class="b" data-a="otainstall">' + T(u.back ? 'ota.back_go' : 'ota.install', { v: u.version }) + '</button><p class="note">' + T('ota.note') + '</p>';
}
function versionRow() {
  const v = esc(pair(S.version, S.official ? '' : t('fw.own')));
  return news() ? '<div class="r new"><span class="tx"><span class="k">' + T('k.version') + '</span><span class="t2 ok">' + T('ota.new', { v: news() }) + '</span></span><span class="v">' + v + '</span></div>' : row(T('k.version'), v);
}
// Only a build that knows both has something to choose.
const CHANNELS = [['stable', 'ch.stable'], ['beta', 'ch.beta']];
function channelRow(busy) {
  const c = S.update.channel;
  return c ? '<div class="f"><label for="ch">' + T('k.channel') + '</label><select id="ch" data-a="channel"' + (busy ? ' disabled' : '') + '>' + CHANNELS.map(x => '<option value="' + x[0] + '"' + (x[0] === c ? ' selected' : '') + '>' + T(x[1]) + '</option>').join('') + '</select></div>' : '';
}
// It takes effect at once, and shows what it does when a file comes.
function onlyRow(busy) {
  const on = S.signed_only;
  return '<div class="card"><div class="r"><span class="tx"><span class="t1" id="so-l">' + T('fw.only') + '</span><span class="t2">' + T(on ? 'fw.only_on' : 'fw.only_off') + '</span></span>' +
    '<button class="sw" role="switch" aria-checked="' + on + '" aria-labelledby="so-l" data-a="only"' + (busy ? ' disabled' : '') + '><i></i></button></div></div>' + failed('only');
}

// The two ways to support the project that the website names. Their pictures are
// drawn here, as this page loads nothing: the site's boba, and PayPal's mark on
// a pale tile, since its navy is lost on a dark page.
const SUPPORT = [
  ['sup.boba', 'https://tasict.bobaboba.me', '0 0 240 240', '<path fill="#F3E6D6" d="M0 0h240v240H0z"/><circle cx="120" cy="132" r="96" fill="#EBD6BF"/>' +
    '<g stroke="#4A2E22" stroke-width="5" stroke-linecap="round" stroke-linejoin="round"><path stroke-width="16" d="m137 66 8-37"/><path stroke="#2F8F83" stroke-width="8" d="m137 66 8-37"/>' +
    '<path fill="#FBF7FF" d="M78 79q42-31 84 0"/><path fill="#E7B98A" d="m75.5 93 11.5 115q1 8 9 8h48q8 0 9-8l11.5-115z"/><rect x="66" y="80" width="108" height="13" rx="6.5" fill="#FBF7FF"/>' +
    '<path stroke="#EFD0B2" d="m82.5 101 5 40"/><path fill="none" stroke-width="3" d="M114.5 120q5.5 5 11 0M109 199v-53m0 3 24 7v32l-24 7"/>' +
    '<path stroke-width="8.4" d="M104 114.3h0M136 114.3h0"/><path stroke="#EE9981" stroke-width="6.4" d="M92.5 122.7h5.5M142 122.7h5.5"/>' +
    '<path stroke="#3A2219" stroke-width="15" d="M109 146h0M109 172.3h0M109 199h0M133 161h0M133 184h0"/></g>'],
  ['sup.paypal', 'https://paypal.me/tasict', '-7.3 -7.5 66 66', '<path fill="#E6F1FF" d="M-8-8h68v68H-8z"/>' +
    '<path fill="#002991" d="M38.914 13.35c0 5.574-5.144 12.15-12.927 12.15H18.49l-.368 2.322L16.373 39H7.056l5.605-36h15.095c5.083 0 9.082 2.833 10.555 6.77a9.687 9.687 0 0 1 .603 3.58z"/>' +
    '<path fill="#60CDFF" d="M44.284 23.7A12.894 12.894 0 0 1 31.53 34.5h-5.206L24.157 48H14.89l1.483-9 1.75-11.178.367-2.322h7.497c7.773 0 12.927-6.576 12.927-12.15 3.825 1.974 6.055 5.963 5.37 10.35z"/>' +
    '<path fill="#008CFF" d="M38.914 13.35C37.31 12.511 35.365 12 33.248 12h-12.64L18.49 25.5h7.497c7.773 0 12.927-6.576 12.927-12.15z"/>']
];
function support() {
  return hd(T('sup.title')) + '<div class="sup">' + SUPPORT.map(x => '<a class="b" href="' + x[1] + '" target="_blank" rel="noreferrer"><svg viewBox="' + x[2] + '" fill="none" aria-hidden="true">' + x[3] + '</svg>' + T(x[0]) + '</a>').join('') +
    '</div><p class="note">' + T('sup.note') + '</p>';
}

const HOSTMSG = { bad: 's.host_bad', invalid: 's.host_invalid' };
let typed = null;        // a hostname that wasn't taken, kept in its field
function settingsTab() {
  const u = S.update, busy = u.state !== 'idle' || (U && U.phase !== 'error'), oe = OTAERRS[otaErr || u.error], bad = named === 'bad' || named === 'invalid';
  return h1(T('t.settings'), true) + lost() +
    '<div class="card"><div class="f' + (bad ? ' bad' : '') + '"><label for="nm">' + T('k.host') + '</label>' +
    '<input id="nm" type="text" maxlength="32" autocomplete="off" autocapitalize="none" autocorrect="off" spellcheck="false" enterkeyhint="done" data-a="name" aria-describedby="nm-e" placeholder="' + esc(ownHost()) + '" value="' + esc(typed == null ? S.wifi.hostname : typed) + '"' + (bad ? ' aria-invalid="true"' : '') + '></div>' +
    '<button class="r go" data-a="towifi"><span class="tx">' + T('k.wifi') + '</span><span class="v">' + esc(S.wifi.ssid || '—') + '</span>' + ic('chev', 18, 'chev') + '</button>' +
    '<div class="f"><label for="ls">' + T('a.language') + '</label><select id="ls" data-a="langsel">' + LANGS.map(l => '<option value="' + l.code + '"' + (l.code === L ? ' selected' : '') + '>' + esc(l.name) + '</option>').join('') + '</select></div></div>' +
    '<p class="fe" id="nm-e" role="alert">' + (bad ? T(HOSTMSG[named]) : '') + '</p>' + (named === 'ok' ? alertBox('g', t('s.host_ok', { name: S.wifi.hostname })) : '') + '<p class="note">' + T('s.host_note') + '</p>' +
    hd(T('h.firmware')) + '<div class="card">' + versionRow() + channelRow(busy) + otaRows() + action('upload', T('up.choose'), '', busy) + '</div>' +
    failed('channel') + (oe && !busy ? alertBox('', t(oe, { host: u.host })) : '') + (U && U.phase === 'error' ? alertBox('', t(U.err === 'gone' ? 'up.gone' : UPERRS[U.err] || 'up.failed')) : '') +
    (u.channel === 'beta' ? '<p class="note">' + T('ch.note') + '</p>' : '') + '<p class="note">' + T('up.note') + '</p>' + otaOffer() + onlyRow(busy) +
    '<div class="card">' + action('restart', T('a.restart'), '', busy) + '</div>' +
    '<div class="card">' + action('erase', T('a.erase'), 'red', busy) + '</div><p class="note">' + T('s.erase_note') + '</p>' + support();
}

function logsTab() {
  return h1(T('t.logs'), true, pill('logpause', T(logPaused ? 'a.resume' : 'a.pause'))) + lost() +
    (logText == null ? skeleton(5) : '<div class="card"><pre class="log" id="log" tabindex="0" role="region" aria-label="' + T('t.logs') + '">' + (esc(logText) || T('l.empty')) + '</pre></div>') + '<p class="note">' + T('l.note') + '</p>';
}

/* ---------- actions ---------- */
async function scan() {
  const mine = W;
  W.nets = null; render();
  let nets = null;
  for (let i = 0; i < 20 && !nets && W === mine; i++) {
    try {
      const r = await api('/api/wifi/scan');
      if (!r.scanning) {
        const seen = {};
        nets = (r.networks || []).sort((a, b) => b.rssi - a.rssi).filter(n => !seen[n.ssid] && (seen[n.ssid] = 1));
      }
    } catch (e) { /* retry */ }
    if (!nets) await new Promise(res => setTimeout(res, 1000));
  }
  mine.nets = nets || [];
  render();
}

async function joinWifi() {
  if (W.busy) return;
  if (!passFits()) { W.err = t('err.short'); render(); toField('pw'); return; }
  W.busy = true; W.err = ''; render();
  try {
    await api('/api/wifi', { ssid: W.sel.ssid, password: W.sel.secure ? W.pass : '' });
    view = 'joining'; joinAt = Date.now(); joinTo = W.sel.ssid;
    S.wifi.ssid = W.sel.ssid; S.wifi.connected = false; S.wifi.error = ''; W.pass = ''; W.show = false;
  } catch (e) { W.err = t('a.failed'); }
  W.busy = false; render(); window.scrollTo(0, 0);
}

// The device can't tell a damaged file from a good one, and only opening its
// case would put it right: unpack the file here first. Gives the reason not to
// send it, if there is one.
async function wrongWith(file) {
  const all = blob => new Response(blob).arrayBuffer().then(b => new Uint8Array(b));
  let b = await all(file);
  // Whether the signature is the project's only the device can tell, but one
  // that isn't there (tools/sign.py says where) needn't be sent to find out.
  const at = b[0] === 0x1f ? 12 : 0xe7c, fine = S.signed_only && [90, 82, 128, 1].some((x, i) => b[at + i] !== x) ? 'unsigned' : '';
  if (b[0] === 0x1f) {
    const n = b.length, size = (b[n - 4] | b[n - 3] << 8 | b[n - 2] << 16 | b[n - 1] << 24) >>> 0;
    if (size <= n || size > S.flash) return 'verify_failed';
    if (!window.DecompressionStream) return fine;
    try { b = await all(new Response(b).body.pipeThrough(new DecompressionStream('gzip'))); } catch (e) { return 'verify_failed'; }
  }
  if (b[0] !== 0xe9) return 'not_firmware';
  // A head of 8 bytes, then parts with 8 bytes before each, all there in full:
  // first the boot loader, then the same at 0x1000 for the firmware proper.
  const v = new DataView(b.buffer);
  for (let at = 0; at < 0x1000;) {
    at = at && 0x1000;
    let parts = b[at] === 0xe9 ? b[at + 1] : 0;
    if (!parts) return 'verify_failed';
    for (at += 8; parts && at + 8 <= b.length; parts--) at += 8 + v.getUint32(at + 4, true);
    if (parts || at >= b.length) return 'verify_failed';
  }
  return [.5, .25, 1, 2, 4, 2, 4, 0, 8, 16][b[3] >> 4] * 1048576 > S.flash ? 'wrong_flash_size' : fine;
}
async function upload(file) {
  U = { phase: 'upload', pct: 0 }; render();
  const wrong = await wrongWith(file).catch(() => '');
  if (wrong) { U = { phase: 'error', err: wrong }; render(); return; }
  const fd = new FormData();
  fd.append('firmware', file, file.name);
  const x = new XMLHttpRequest();
  x.open('POST', '/api/firmware');
  // It may go on for a while after the browser has handed over the last byte.
  let quiet = null;
  const alive = ms => { clearTimeout(quiet); if (ms) quiet = setTimeout(() => x.abort(), ms); };
  x.upload.onprogress = e => {
    alive(e.loaded < e.total ? 60000 : 60000 + e.total / 4);  // 4 KB/s is a weak link
    if (!e.lengthComputable) return;
    U.pct = e.loaded / e.total * 100;
    const bar = document.querySelector('.prog i');
    if (bar) bar.style.width = U.pct.toFixed(0) + '%';
  };
  x.onload = () => {
    alive(0);
    let j = {};
    try { j = JSON.parse(x.responseText); } catch (e) { /* not JSON */ }
    if (x.status === 200) { U = { phase: 'restart' }; render(); waitBack(Date.now()); }
    else { U = { phase: 'error', err: j.error }; render(); }
  };
  x.onerror = x.onabort = () => { alive(0); U = { phase: 'error', err: 'aborted' }; render(); };
  alive(60000);
  x.send(fd);
}

async function waitBack(t0) {
  // The new image may be this firmware or another one (Tasmota), which answers
  // that it doesn't know the address: either way it is back.
  await new Promise(res => setTimeout(res, 6000));
  while (Date.now() - t0 < 180000) {
    try { await call('/api/status', {}, 3000); location.reload(); return; } catch (e) { /* still restarting */ }
    await new Promise(res => setTimeout(res, 1000));
  }
  U = { phase: 'error', err: 'gone' }; render();
}

async function setName(el) {
  const name = el.value.trim();
  named = ''; typed = null;
  if (name === S.wifi.hostname) el.value = name;
  else if (name && !/^[a-z0-9]([a-z0-9-]*[a-z0-9])?$/i.test(name)) named = 'invalid';
  else {
    // Its own default name counts as none, so it isn't stored as a choice.
    try { await api('/api/settings', { hostname: name === ownHost() ? '' : name }); S.wifi.hostname = el.value = name || ownHost(); named = 'ok'; } catch (e) { named = 'bad'; }
  }
  if (named && named !== 'ok') { typed = name; toField('nm'); }
  render();  // even while the field has the focus: Enter gets here before it is lost
}
// Characters a hostname can't hold never get in; the line below says why.
function filterName(el) {
  const clean = el.value.replace(/[^a-z0-9-]/gi, ''), cutOut = clean !== el.value;
  if (cutOut) el.value = clean;
  const e = document.getElementById('nm-e');
  if (e) e.textContent = cutOut ? t('s.host_invalid') : '';
}

async function setLang(code) {
  const menu = langMenu;
  L = code; applyLang(); langMenu = false; render();
  if (menu) focusLang();
  try { await api('/api/settings', { lang: code }); } catch (e) { /* stays for this visit */ }
}
function focusLang() { const b = document.getElementById('lang'); if (b) b.focus(); }
function closeLang() { langMenu = false; render(); focusLang(); }

async function ping() {
  pinged = { phase: 'run', at: Date.now(), was: S.zigbee.ping ? S.zigbee.ping.id : -1 }; render();
  try { await api('/api/zigbee', { action: 'ping' }); } catch (e) { pinged = { phase: 'bad' }; }
  poll();
}
async function setBridge(on) {
  oops = '';
  const br = S.efr32.bridge, was = Object.assign({}, br);
  br.on = on; if (!on) br.client = '';
  render();
  try { await api('/api/efr32', { action: on ? 'bridge_on' : 'bridge_off', port: 8888 }); } catch (e) { S.efr32.bridge = was; oops = 'bridge'; render(); throw e; }
}
async function setOnly(on) {
  oops = ''; S.signed_only = on;
  if (U && U.phase === 'error') U = null;  // refused by the rule there was
  render();
  try { await api('/api/settings', { signed_only: on }); } catch (e) { S.signed_only = !on; oops = 'only'; render(); }
}
async function setRelay(on) {
  oops = ''; S.relay.on = on; render();
  try { await api('/api/settings', { relay: on }); } catch (e) { S.relay.on = !on; oops = 'relay'; render(); }
}
// Another channel has other versions: the device looks at once what there is.
async function setChannel(el) {
  const was = S.update;
  oops = otaErr = ''; el.blur();
  if (U && U.phase === 'error') U = null;
  S.update = { state: 'checking', error: '', host: was.host, channel: el.value }; render();
  try { await api('/api/settings', { channel: el.value }); } catch (e) { S.update = was; oops = 'channel'; render(); }
}
function openWifi() { view = 'wifi'; W = { nets: null, sel: null, pass: '', show: false, err: '', busy: false }; render(); window.scrollTo(0, 0); scan(); }
function goTab(v) {
  if (v !== 'status') notice = null;
  named = oops = ''; typed = null;
  if (pinged && pinged.phase !== 'run') pinged = null;
  tab = v; view = null; render(); window.scrollTo(0, 0);
}

app.addEventListener('click', async ev => {
  const el = ev.target.closest('[data-a]');
  if (!el || el.disabled) return;
  const a = el.dataset.a, v = el.dataset.v;
  if (a === 'lang') {
    if (langMenu) return closeLang();
    langMenu = true; render();
    const c = app.querySelector('.menu [aria-checked=true]');
    if (c) c.focus();
  }
  else if (a === 'langclose') { if (!ev.target.closest('.menu')) closeLang(); }
  else if (a === 'setlang') setLang(v);
  else if (a === 'tab') { goTab(v); if (v === 'logs') { await loadLog(); render(); } }
  else if (a === 'gozigbee') { clearTimeout(mapTimer); goTab('zigbee'); }
  else if (a === 'testlink') { goTab('zigbee'); ping(); const c = document.getElementById('link'); if (c) c.scrollIntoView({ block: 'center' }); }
  else if (a === 'offer') { goTab('settings'); const o = document.getElementById('offer'); if (o) { o.focus({ preventScroll: true }); o.scrollIntoView(); } }
  else if (a === 'info') { view = 'info'; render(); window.scrollTo(0, 0); }
  else if (a === 'copyinfo') copyText(infoText(), t('i.copy'), el);
  else if (a === 'copymac') copyText(S.wifi.mac, t('i.copy_mac'), el);
  else if (a === 'towifi') openWifi();
  else if (a === 'back') {
    const to = view === 'wifipw' ? 'wifi' : view === 'names' && F.back === 'map' ? 'map' : null;
    if (view === 'names' && F.edit) { F.edit = false; asked = null; render(); window.scrollTo(0, 0); return; }
    view = to; clearTimeout(mapTimer); render(); window.scrollTo(0, 0);
    if (to === 'map') loadMap();
    if (to === 'wifi' && !W.nets) scan();
  }
  else if (a === 'names') openNames();
  else if (a === 'nameall') askNames(null);
  else if (a === 'nameone') { if (S.names.host) askNames(+v); else openNames(); }
  else if (a === 'nameopen') { F.open = F.open === +v ? null : +v; render(); }
  else if (a === 'nameonmap') { view = 'map'; render(); mapPick = -1; pickNode(+v); window.scrollTo(0, 0); }
  else if (a === 'nameedit') { F.edit = !F.edit; F.ip = F.edit ? S.names.host : ''; F.lock = F.edit && S.names.locked; F.pass = ''; F.show = false; asked = null; render(); window.scrollTo(0, 0); }
  else if (a === 'nameforget') ask({ title: t('nm.forget_title'), lead: t('nm.forget_lead', { n: S.names.count }), go: t('a.remove'), doing: t('a.removing'), red: true, act: async () => {
    asked = null; await api('/api/names', { action: 'forget' }); F.ip = F.pass = ''; F.lock = false; await poll(); window.scrollTo(0, 0);
  } });
  else if (a === 'map') openMap();
  else if (a === 'redraw') drawMap();
  else if (a === 'node') {
    const go = () => { mapPick = -1; pickNode(+v); document.querySelector('.stage').scrollIntoView({ block: 'center' }); };
    // A link is followed after this handler, and drawing the page again may take it away.
    if (el.tagName === 'A') setTimeout(go, 0); else go();
  }
  else if (a === 'zoomin') map3d.zoomBy(1.25);
  else if (a === 'zoomout') map3d.zoomBy(.8);
  else if (a === 'zbjoin' && oldNet()) ask({ title: t('zb.old_title'), lead: t('zb.old_lead'), go: t('zb.old_go'), doing: t('zb.old_doing'), red: true, act: async () => {
    await api('/api/zigbee', { action: 'join' }); S.zigbee = Object.assign({}, S.zigbee, { state: 'leaving', error: '' }); window.scrollTo(0, 0); poll();
  } });
  else if (a === 'zbjoin' || a === 'zbpick') {
    oops = '';
    S.zigbee = Object.assign({}, S.zigbee, { state: a === 'zbjoin' ? 'scanning' : 'joining', error: '' }); render();
    try { await api('/api/zigbee', a === 'zbjoin' ? { action: 'join' } : { action: 'join', index: +v }); } catch (e) { oops = 'zigbee'; }
    poll();
  }
  else if (a === 'zbleave') ask({ title: t('zb.leave_title'), lead: t('zb.leave_lead'), go: t('zb.leave_go'), doing: t('zb.st_leave'), red: true, act: async () => {
    await api('/api/zigbee', { action: 'leave' }); S.zigbee = Object.assign({}, S.zigbee, { state: 'leaving' }); window.scrollTo(0, 0); poll();
  } });
  else if (a === 'zbping') ping();
  else if (a === 'zbreport') {
    const r = S.zigbee.reports || { ok: 0, failed: 0 };
    sent = { phase: 'run', at: Date.now(), ok: r.ok, failed: r.failed }; render();
    try { await api('/api/zigbee', { action: 'report' }); } catch (e) { sent = { phase: 'bad', at: Date.now() }; }
    poll();
  }
  else if (a === 'rescan') { if (view === 'wifi') scan(); else openWifi(); }
  else if (a === 'pick') { W.sel = W.nets[+v]; W.pass = ''; W.show = false; W.err = ''; view = 'wifipw'; render(); window.scrollTo(0, 0); toField('pw'); }
  else if (a === 'retype') { if (!W.sel || W.sel.ssid !== S.wifi.ssid) W.sel = { ssid: S.wifi.ssid, secure: true }; W.pass = ''; W.show = false; W.err = ''; view = 'wifipw'; render(); toField('pw'); }
  else if (a === 'eye') { W.show = !W.show; render(); toField('pw'); }
  else if (a === 'tpeye') { F.show = !F.show; render(); toField('tp'); }
  else if (a === 'join') joinWifi();
  else if (a === 'otacheck' || a === 'otainstall') {
    const go = a === 'otainstall', want = S.update.version;
    otaErr = ''; U = null;
    S.update = Object.assign({}, S.update, { state: go ? 'downloading' : 'checking', error: '', done: 0 }); render();
    try { await api('/api/update', go ? { action: 'install', version: want } : { action: 'check' }); } catch (e) { otaErr = e.code || 'unreached'; }
    poll();
  }
  else if (a === 'only') setOnly(!S.signed_only);
  else if (a === 'relay') setRelay(!S.relay.on);
  else if (a === 'upload') document.getElementById('f-bin').click();
  else if (a === 'restart') ask({ title: t('a.restart_title'), lead: t('a.restart_lead'), go: t('a.restart_go'), doing: t('zb.st_restart'), act: async () => {
    await api('/api/restart', {}); U = { phase: 'restart', plain: true }; tab = 'settings'; waitBack(Date.now());
  } });
  else if (a === 'erase') askErase();
  else if (a === 'logpause') { logPaused = !logPaused; render(); }
  else if (a === 'zbreset') ask({ title: t('zb.restart_title'), lead: t('zb.restart_lead'), go: t('a.restart_go'), doing: t('zb.st_restart'), act: async () => {
    await api('/api/efr32', { action: 'reset' }); again = { phase: 'run', at: Date.now() }; poll();
  } });
  else if (a === 'zbpress') {
    try { await api('/api/efr32', { action: 'press', ms: 5000 }); pressing = Date.now() + 5000; setTimeout(render, 5100); } catch (e) { /* next poll */ }
    render();
  }
  // Turning the bridge off cuts whoever is using it (a firmware upload, say): ask first then.
  else if (a === 'bridge') {
    const b = S.efr32.bridge;
    if (b.on && b.client) ask({ title: t('zb.cut_title', { ip: b.client }), lead: t('zb.cut_lead'), go: t('zb.cut_go'), doing: t('zb.cut_doing'), red: true, act: async () => { await setBridge(false); poll(); } });
    else { try { await setBridge(!b.on); } catch (e) { /* said below the switch */ } poll(); }
  }
});

dlg.addEventListener('click', ev => {
  const el = ev.target.closest('[data-d]'), d = el && !el.disabled ? el.dataset.d : '';
  if (d === 'close') closeSheet();
  else if (d === 'go') { if (Q && 'id' in Q) eraseCount(); else sheetGo(); }
  else if (ev.target === dlg && Q && !Q.busy) {
    // The scrim: outside the sheet's own box.
    const r = dlg.getBoundingClientRect();
    if (ev.clientY < r.top || ev.clientY > r.bottom || ev.clientX < r.left || ev.clientX > r.right) closeSheet();
  }
});
dlg.addEventListener('input', ev => {
  if (ev.target.id !== 'er-id' || !Q) return;
  Q.id = ev.target.value;
  document.getElementById('dlg-go').disabled = !idFits();
});
dlg.addEventListener('keydown', ev => { if (ev.key === 'Enter' && ev.target.id === 'er-id' && !ev.isComposing) { ev.preventDefault(); eraseCount(); } });
dlg.addEventListener('cancel', ev => { if (Q && Q.busy) ev.preventDefault(); });
dlg.addEventListener('close', sheetClosed);

app.addEventListener('change', async ev => {
  const el = ev.target;
  if (el.dataset.a === 'langsel') setLang(el.value);
  else if (el.dataset.a === 'name') setName(el);
  else if (el.dataset.a === 'channel') setChannel(el);
  else if (el.dataset.a === 'interval') {
    const n = +el.value;
    oops = ''; el.blur();
    try { await api('/api/settings', { report_interval: n }); S.report_interval = n; } catch (e) { oops = 'interval'; el.value = S.report_interval; }
    render();
  }
});

app.addEventListener('input', ev => {
  const el = ev.target;
  if (el.id === 'ip') F.ip = el.value;
  else if (el.id === 'tp') F.pass = el.value;
  else if (el.id === 'nq') { F.q = el.value; F.open = null; render(); }
  else if (el.id === 'pw') { W.pass = el.value; document.getElementById('join').disabled = !passFits(); }
  else if (el.id === 'nm' && !ev.isComposing) filterName(el);
});
app.addEventListener('compositionend', ev => { if (ev.target.id === 'nm') filterName(ev.target); });

app.addEventListener('keydown', ev => {
  if (ev.key === 'Enter' && (ev.target.id === 'ip' || ev.target.id === 'tp')) { ev.target.blur(); askNames(null); }
  if (ev.key === 'Enter' && ev.target.id === 'pw') joinWifi();
  // Enter also ends an input method's composition (229 in Safari): that one doesn't save.
  if (ev.key === 'Enter' && ev.target.id === 'nm' && !ev.isComposing && ev.keyCode !== 229) {
    ev.target.blur();
    if (named === 'bad') setName(ev.target);  // the same text again: no change event
  }
  if (!langMenu) return;
  if (ev.key === 'Escape' || ev.key === 'Tab') { ev.preventDefault(); closeLang(); }
  const d = { ArrowDown: 1, ArrowUp: -1 }[ev.key];
  if (d) {
    ev.preventDefault();
    const l = Array.from(app.querySelectorAll('.menu button'));
    l[(l.indexOf(document.activeElement) + d + l.length) % l.length].focus();
  }
});

document.getElementById('f-bin').addEventListener('change', ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (f) upload(f);
});

L = pickLang('');
applyLang();
render();
poll();
