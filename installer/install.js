// SPDX-License-Identifier: GPL-3.0-or-later
// The install page's screens. tools/build_installer.py puts them together with
// board.js, the device's style and the texts, and defines INSTALL: the version
// and the files beside this page.
//
// The bridge has no USB port for data, so there are two ways in. Out of a
// running Tasmota, over the network, with the case closed: the page explains
// and hands out the file, since a page from https can't talk to a device at
// home. And with the case open, over a serial adapter (board.js). After both
// comes the Zigbee chip, whose firmware ZigRouter needs in a newer version
// than any bridge brings along.
//
// What was chosen is in the hash, so the browser's Back and a link work. Once
// a chip is on the line its screens are state only.
'use strict';
const app = document.getElementById('app'), dlg = document.getElementById('dlg');
const WAYS = { net: ['put', 'radio', 'pair'], wire: ['wire', 'board', 'write', 'run', 'radio', 'pair'], undo: ['wire', 'board', 'write'] };
// Where Back leads. Not from a screen where the chip is busy.
const UP = { put: '', wire: '', ours: '', radio: '', pair: 'radio', board: 'wire', failed: 'wire' };
const DRIVERS = [['CP210x (Silicon Labs)', 'https://www.silabs.com/software-and-tools/usb-to-uart-bridge-vcp-drivers'],
  ['CH34x (WCH)', 'https://www.wch-ic.com/downloads/CH341SER_ZIP.html']];
const SPOT = 'ZigRouter-', NCP = 'https://github.com/xsp1989/zigbeeFirmware';
let L = DEFLANG, scr = '', way = '', langMenu = false, busy = false, shown = '', copied = '', from = null, act = null;
let host = '', open = {}, D = {}, loader = null;   // D: what is known of the chip on the line

function t(k, p) {
  const s = STR[L][k] || STR[DEFLANG][k] || k;
  return p ? s.replace(/\{(\w+)\}/g, (m, n) => (n in p ? p[n] : m)) : s;
}
function esc(s) { return String(s == null ? '' : s).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c])); }
function T(k, p) { return esc(t(k, p)); }

/* ---------- parts ---------- */
const I = {
  router: '<rect x="4" y="14" width="16" height="6" rx="2"/><path d="M8 17h.01M11 17h.01M12 14V9M9.2 6.6a4 4 0 0 1 5.6 0M6.6 4.1a7.6 7.6 0 0 1 10.8 0"/>',
  globe: '<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3a14 14 0 0 1 0 18M12 3a14 14 0 0 0 0 18"/>',
  check: '<path d="M20 6 9 17l-5-5"/>', warn: '<circle cx="12" cy="12" r="9"/><path d="M12 7.5v5.5M12 16.5h.01"/>',
  chev: '<path d="m9 6 6 6-6 6"/>', back: '<path d="m15 6-6 6 6 6"/>', download: '<path d="M12 4v12M7 11l5 5 5-5M4 20h16"/>',
  copy: '<rect x="8.5" y="8.5" width="12" height="12" rx="2.5"/><path d="M15.5 5V4a1.5 1.5 0 0 0-1.5-1.5H5A1.5 1.5 0 0 0 3.5 4v9A1.5 1.5 0 0 0 5 14.5"/>',
  ext: '<path d="M14 4h6v6M20 4l-9 9M18 14v5a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1h5"/>'
};
function ic(n, s, c) { return '<svg width="' + (s || 24) + '" height="' + (s || 24) + '" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"' + (c ? ' class="' + c + '"' : '') + '>' + I[n] + '</svg>'; }
function head(title, lead) { return '<h1 tabindex="-1">' + esc(title) + '</h1>' + (lead ? '<p class="lead">' + esc(lead) + '</p>' : ''); }
function hero(cls, icon) { return '<div class="hero ' + cls + '">' + ic(icon, 52) + '</div>'; }
function note(text) { return '<p class="note">' + esc(text) + '</p>'; }
function alertBox(cls, text) { return '<div class="alert' + (cls ? ' ' + cls : '') + '" role="' + (cls ? 'status' : 'alert') + '">' + ic(cls === 'g' ? 'check' : 'warn', 22) + '<span class="tx">' + esc(text) + '</span></div>'; }
function btn(text, a, cls, v) { return '<button type="button" class="b' + (cls ? ' ' + cls : '') + '" data-a="' + a + '"' + (v == null ? '' : ' data-v="' + v + '"') + '>' + esc(text) + '</button>'; }
function file(text, href) { return '<a class="b b2" download href="' + esc(href) + '">' + ic('download', 20) + '<span>' + esc(text) + '</span></a>'; }
// A page of the device's, or nothing to press while its address isn't known.
function away(text, cls) {
  const h = address();
  return '<a class="b' + (cls ? ' ' + cls : '') + '" target="_blank" rel="noopener noreferrer"' + (h ? ' href="http://' + esc(h) + '/"' : ' aria-disabled="true"') + '><span>' + esc(text) + '</span>' + ic('ext', 18) + '</a>';
}
function link(text, href) { return '<a class="r lnk" target="_blank" rel="noopener noreferrer" href="' + esc(href) + '"><span class="tx">' + esc(text) + '</span>' + ic('ext', 18, 'chev') + '</a>'; }
// The author's other projects, last of all: nobody is led away before it runs.
function sisters() {
  const to = LANGS.find(l => l.code === L).sisters;
  return '<p class="note">' + T('z.more').replace(/KazeBridge32|NamiBridge32/g, n => '<a target="_blank" rel="noopener noreferrer" href="' + to[n] + '">' + n + '</a>') + '</p>';
}
function row(k, v) { return '<div class="r"><span class="k">' + esc(k) + '</span><span class="v">' + esc(v) + '</span></div>'; }
function choice(to, k) {
  return '<button type="button" class="r go" data-a="go" data-v="' + to + '"><span class="tx"><span class="t1">' + T(k) + '</span><span class="t2">' + T(k + '2') + '</span></span>' + ic('chev', 20, 'chev') + '</button>';
}
// Steps whose content is html.
function steps(list) { return '<ol class="steps">' + list.map((s, i) => '<li><span class="num">' + (i + 1) + '</span><div class="tx">' + s + '</div></li>').join('') + '</ol>'; }
function code(text, k) {
  return '<div class="code"><code translate="no">' + text.split(' ').map(w => '<span class="nw">' + esc(w) + '</span>').join(' ') + '</code>' +
    '<button type="button" class="ib" data-a="copy" data-v="' + k + '" aria-label="' + T('c.copy') + '">' + ic(copied === k ? 'check' : 'copy', 22) + '</button></div>';
}
// Something for those who need it.
function disc(k, inner) {
  return '<button type="button" class="disc" data-a="disc" data-v="' + k + '" aria-expanded="' + !!open[k] + '">' + T(k) + ic('chev', 16) + '</button>' + (open[k] ? '<div class="in-disc">' + inner() + '</div>' : '');
}
function kb(n) { return Math.round(n / 1024); }
function percent(part) { return Math.floor(part * 100) + '%'; }
function progress(part) { return '<span class="prog" aria-hidden="true"><i style="width:' + part * 100 + '%"></i></span>'; }

// The wires by the names on the board, never by their places. IO0 only for the
// installation, so it looks unlike the others.
function wires() {
  const pad = (x, y, name) => '<rect x="' + (x - 36) + '" y="' + (y - 15) + '" width="72" height="30" rx="8"/><text x="' + x + '" y="' + (y + 5) + '">' + name + '</text>';
  const rows = [['GND', 'GND'], ['ERX', 'TX'], ['ETX', 'RX'], ['3V3', '3V3']];
  return '<div class="pic"><svg class="wires" viewBox="0 0 340 252" role="img" aria-label="' + T('wi.alt') + '">' +
    '<text class="side" x="100" y="14">' + T('wi.board') + '</text><text class="side" x="288" y="14">' + T('wi.adapter') + '</text>' +
    '<path class="io" d="M64 48H48Q32 48 32 64V76Q32 92 48 92H64"/>' + pad(100, 48, 'IO0') +
    rows.map((r, i) => '<path d="M136 ' + (92 + 44 * i) + 'H252"/>' + pad(100, 92 + 44 * i, r[0]) + pad(288, 92 + 44 * i, r[1])).join('') + '</svg></div>';
}

// The address as it was typed, if it is one: it goes into a command to paste.
function address() {
  const h = host.trim().replace(/^https?:\/\//i, '').replace(/\/.*$/, '');
  return /^[a-z0-9]([a-z0-9.-]*[a-z0-9])?(:\d{1,5})?$/i.test(h) ? h : '';
}
function hostField(why) {
  const bad = host.trim() && !address();
  return '<label class="lbl" for="host">' + T('ad.label') + '</label><input class="in" id="host" inputmode="url" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false" maxlength="80" placeholder="192.168.1.20" value="' + esc(host) + '" aria-describedby="host-n"' + (bad ? ' aria-invalid="true"' : '') + '>' +
    '<p class="' + (bad ? 'fe' : 'note') + '" id="host-n">' + T(bad ? 'ad.bad' : why) + '</p>';
}

/* ---------- screens ---------- */
const V = {};
V.start = () => hero('app', 'router') + head(t('s.title', { v: INSTALL.version }), t('s.lead')) +
  '<div class="card">' + choice('tasmota', 's.tas') + choice('wire', 's.wire') + choice('zigrouter', 's.ours') + '</div>' + alertBox('w', t('s.coord')) + note(t('s.note')) +
  (INSTALL.site ? '<p class="note"><a href="../">' + T('s.site') + '</a></p>' : '');

// Out of Tasmota. Its upgrade page turns away whoever comes from another
// site, so the link goes to the front page and the text names the button.
V.put = () => head(t('p.title'), t('p.lead')) + '<div class="box">' + T('p.risk') + '</div>' + hostField('ad.link') + steps([
  T('p.get', { n: kb(INSTALL.gz.size) }) + file(t('p.file', { v: INSTALL.version }), './firmware/' + INSTALL.gz.file),
  T('p.open') + away(t('p.go'), 'b2'),
  T('p.pick') + '<p class="note in-step">' + T('p.safari') + '</p>',
  T('p.wait')
]) + btn(t('p.done'), 'go', '', 'radio') + disc('p.lost', () => steps(['p.lost1', 'p.lost2', 'p.lost3', 'p.lost4'].map(k => T(k, { name: SPOT + 'XXXX' }))));

V.radio = () => head(t('r.title'), t('r.lead')) + (address() ? '' : hostField('ad.fill')) + '<div class="box">' + T('r.need') + '</div>' + away(t('c.open'), 'b2') + steps([
  T('r.get') + file(t('r.file'), './efr32_xmodem.py'),
  T('r.shell'),
  T('r.run') + code('python3 efr32_xmodem.py --ncp ' + (address() || t('ad.none')), 'ncp') + '<p class="note in-step">' + T('r.win') + '</p>',
  T('r.wait')
]) + btn(t('r.done'), 'go', '', 'pair') + note(t('r.note')) + '<div class="card">' + link(t('r.src'), NCP) + '</div>';

V.pair = () => head(t('z.title'), t('z.lead')) + (address() ? '' : hostField('ad.link')) + steps([T('z.permit'), T('z.join'), T('z.done')]) + away(t('c.open')) + btn(t('c.another'), 'go', 'b3', '') + sisters();

V.ours = () => head(t('o.title')) + '<div class="card">' + choice('radio', 'o.radio') + choice('restore', 'o.undo') + '</div>' + note(t('o.note'));

function canSerial() { return !!navigator.serial && isSecureContext; }
V.wire = () => head(t(way === 'undo' ? 'u.title' : 'wi.title'), t(way === 'undo' ? 'u.lead' : 'wi.lead')) + alertBox('w', t('wi.volt')) + wires() +
  steps(['wi.s1', 'wi.s2', 'wi.s3'].map(k => T(k))) +
  (canSerial() ? btn(t('wi.pick'), 'pick') : alertBox('w', t(isSecureContext ? 'wi.browser' : 'wi.https'))) +
  (canSerial() ? disc('wi.none', () => note(t('wi.noneLead')) + '<div class="card">' + DRIVERS.map(d => link(d[0], d[1])).join('') + '</div>') : '') +
  (way === 'undo' ? '' : disc('wi.hand', () => note(t('wi.handLead', { n: kb(INSTALL.bin.size) })) + file(t('p.file', { v: INSTALL.version }), './firmware/' + INSTALL.bin.file) + code('esptool --chip esp8266 write-flash --erase-all 0x0 ' + INSTALL.bin.file, 'hand')));

V.checking = () => head(t('b.checking'), t('b.checkingLead')) + '<div class="card"><div class="r" role="status"><span class="spin"></span><span class="tx">' + T('b.asking') + '</span></div></div>';
V.board = () => {
  const chip = '<div class="card">' + row(t('b.chip'), 'ESP8266') + row(t('b.flash'), D.is.flash + ' MB') + (way === 'undo' ? '' : row(t('b.new'), 'ZigRouter ' + INSTALL.version)) + '</div>';
  if (way === 'undo') return head(t('b.title'), t('u.pickLead')) + chip + (D.bad ? alertBox('', t('x.' + D.bad.code, D.bad.data)) : '') + btn(t('u.pick'), 'copyPick');
  return head(t('b.title'), t(D.copy ? 'b.leadSaved' : 'b.lead')) + chip +
    (D.copy ? alertBox('g', t('b.saved', { file: D.copy })) + btn(t('b.go'), 'write') : btn(t('b.copy'), 'copyAll') + btn(t('b.skip'), 'writeAsk', 'b3') + note(t('b.copyNote')));
};
function stages(list, now) {
  return '<div class="card" role="status">' + list.map((s, i) => '<div class="r">' + (i < now ? ic('check', 20, 'ok') : i === now ? '<span class="spin"></span>' : '<span class="todo"></span>') + '<span class="tx' + (i > now ? ' later' : '') + '">' + T(s) + '</span>' +
    (i === now && D.part ? '<span class="left" aria-hidden="true">' + percent(D.part) + '</span>' : '') + '</div>').join('') + '</div>' + progress(D.part || 0);
}
V.copying = () => head(t('b.copying'), t('w.lead')) + stages(['b.reading'], 0);
V.writing = () => head(t(way === 'undo' ? 'u.writing' : 'w.title', { v: INSTALL.version }), t('w.lead')) + stages(['w.erase', 'w.write', 'w.verify'], ['erase', 'write', 'verify'].indexOf(D.stage));

V.run = () => hero('okc', 'check') + head(t('n.title'), t('n.lead')) + steps([T('n.s1'), T('n.s2'), T('n.s3', { name: SPOT + (D.is && D.is.id || 'XXXX') }), T('n.s4')]) + btn(t('n.done'), 'go', '', 'radio');
V.undone = () => hero('okc', 'check') + head(t('u.done'), t('u.doneLead')) + steps([T('n.s1'), T('n.s2')]) + btn(t('c.another'), 'go', 'b2', '');

// Where the wires can be the reason. The others say themselves what helps.
const LOOSE = ['noBoard', 'stopped', 'noFlash', 'portGone', 'copy', 'verify', 'write'];
V.failed = () => hero('badc', 'warn') + head(t(D.half ? 'f.half' : 'f.title'), t('x.' + D.err.code, D.err.data)) + (D.half ? alertBox('w', t('f.halfLead')) : '') +
  (LOOSE.includes(D.err.code) ? wires() + steps(['f.s1', 'f.s2', 'f.s3', 'f.s4'].map(k => T(k))) : '') + (D.err.code === 'wrongChip' ? '' : btn(t('f.again'), 'pick'));

/* ---------- drawing ---------- */
const AT = { checking: 'board', copying: 'board', writing: 'write' };
function topBar() {
  const l = LANGS.find(x => x.code === L), names = WAYS[way] || [], n = names.indexOf(AT[scr] || scr) + 1;
  return '<header class="top">' + (scr in UP && !busy ? '<button type="button" class="ib" data-a="back" aria-label="' + T('a.back') + '">' + ic('back') + '</button>' : '<span class="sp"></span>') +
    (n ? '<div class="stp"><div class="bar" aria-hidden="true">' + names.map((_, i) => '<i' + (i < n ? ' class="on"' : '') + '></i>').join('') + '</div><span>' + T('st.of', { n: n, all: names.length, name: t('st.' + names[n - 1]) }) + '</span></div>' : '') +
    '<button type="button" class="ib" id="lang" data-a="lang" aria-haspopup="menu" aria-expanded="' + langMenu + '" aria-label="' + esc(t('a.language') + ': ' + l.name) + '">' + ic('globe', 20) + esc(l.label) + '</button></header>';
}
function menu() {
  return !langMenu ? '' : '<div class="menu-bg" data-a="lang"><div class="menu-in"><div class="menu" role="menu" aria-label="' + T('a.language') + '">' + LANGS.map(l =>
    '<button type="button" class="r" role="menuitemradio" aria-checked="' + (l.code === L) + '" data-a="setlang" data-v="' + l.code + '" lang="' + l.html + '"><span class="tx">' + esc(l.name) + '</span>' + (l.code === L ? ic('check', 20) : '') + '</button>').join('') + '</div></div></div>';
}
function morph(a, b) {
  const an = a.childNodes, bn = b.childNodes;
  for (let i = 0; i < bn.length; i++) {
    const x = an[i], y = bn[i];
    if (!x) { a.appendChild(y.cloneNode(true)); continue; }
    if (x.nodeType !== y.nodeType || x.nodeName !== y.nodeName) { a.replaceChild(y.cloneNode(true), x); continue; }
    if (x.nodeType !== 1) { if (x.nodeValue !== y.nodeValue) x.nodeValue = y.nodeValue; continue; }
    for (const at of Array.from(x.attributes)) if (!y.hasAttribute(at.name)) x.removeAttribute(at.name);
    // What is typed stays the field's own: its value attribute follows it.
    for (const at of Array.from(y.attributes)) if (x.getAttribute(at.name) !== at.value) x.setAttribute(at.name, at.value);
    morph(x, y);
  }
  while (an.length > bn.length) a.removeChild(a.lastChild);
}
function render() {
  const l = LANGS.find(x => x.code === L), key = scr + '/' + way, html = topBar() + '<main class="main" data-s="' + scr + '">' + V[scr]() + '</main>' + menu();
  document.documentElement.lang = l.html;
  document.body.style.fontFamily = l.font;
  document.title = t('s.title', { v: '' }).trim();
  if (key === shown) {
    const tpl = document.createElement('div');
    tpl.innerHTML = html;
    return morph(app, tpl);
  }
  const first = !shown;
  shown = key;
  app.innerHTML = html;
  if (first) return;
  scrollTo(0, 0);
  app.querySelector('h1').focus({ preventScroll: true });
}
function show(s) { scr = s; langMenu = false; render(); }
let toastTimer = null;
function toast(text) {
  const e = document.getElementById('toast');
  e.textContent = text; clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { e.textContent = ''; }, 4000);
}
// One question, in a sheet of its own.
function ask(title, lead, go, then) {
  from = document.activeElement; act = then;
  dlg.innerHTML = '<h2 id="dlg-t" tabindex="-1">' + esc(title) + '</h2><p class="lead">' + esc(lead) + '</p><div class="row2"><button type="button" class="b b2" data-d="close">' + T('a.cancel') + '</button><button type="button" class="b bred" data-d="go">' + esc(go) + '</button></div>';
  dlg.showModal();
  document.getElementById('dlg-t').focus();
}

/* ---------- the chip on the line ---------- */
async function hangUp() { const l = loader; loader = null; if (l) await l.close(); }
function trouble(e, half) {
  if (!e.known) console.warn(e);
  busy = false;
  D.err = e.known ? e : fault('stopped', { why: String(e.message || e).slice(0, 120) });
  D.half = half;
  show('failed');
}
async function look(port) {
  busy = true; D = {};
  show('checking');
  await hangUp();
  loader = new Loader(port);
  try {
    if (way !== 'undo') await firmware();
    D.is = await loader.look();
    busy = false;
    show('board');
  } catch (e) { await hangUp(); trouble(e); }
}
// Only the numbers change until it ends. half: whether the old firmware is
// gone when this fails.
async function work(name, half, todo, next) {
  busy = true; D.part = 0; D.stage = '';
  show(name);
  try {
    await todo((stage, part) => {
      const was = D.stage + percent(D.part);
      D.stage = stage; D.part = part;
      if (was !== stage + percent(part)) render();
    });
  } catch (e) { await hangUp(); return trouble(e, half); }
  busy = false;
  show(next);
}
function saveAs(data, name) {
  const a = document.createElement('a'), url = URL.createObjectURL(new Blob([data], { type: 'application/octet-stream' }));
  a.href = url; a.download = name; a.click();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
}
function today() { const d = new Date(); return [d.getFullYear(), d.getMonth() + 1, d.getDate()].map(n => String(n).padStart(2, '0')).join('-'); }
async function writeIt(image) {
  await work('writing', true, async say => { await loader.write(image, say); await hangUp(); }, way === 'undo' ? 'undone' : 'run');
}
async function takeCopy(f) {
  D.bad = null;
  try {
    const size = D.is.flash * MB;
    // One of a wrong size isn't even read.
    const image = copyOf(f.size === size ? new Uint8Array(await f.arrayBuffer()) : { length: f.size }, size);
    render();
    const of = /-([0-9A-F]{4})-\d{4}-\d\d-\d\d/.exec(f.name);
    ask(t('u.q'), t('u.qLead', { file: f.name }) + (of && D.is.id && of[1] !== D.is.id ? ' ' + t('u.other') : ''), t('u.go'), () => writeIt(image));
  } catch (e) { D.bad = e.known ? e : fault('bkOther'); render(); }
}

/* ---------- what can be pressed ---------- */
const ROUTES = { '': 'start', tasmota: 'put', wire: 'wire', zigrouter: 'ours', restore: 'wire', radio: 'radio', pair: 'pair' };
const hash = () => location.hash.replace(/^#\/?/, '');
function route() {
  // The browser's Back while the chip is being written: stay.
  if (busy) return;
  hangUp();
  const to = hash() in ROUTES ? hash() : '';
  if (to === 'tasmota') way = 'net'; else if (to === 'wire') way = 'wire'; else if (to === 'restore') way = 'undo'; else if (to === '' || to === 'zigrouter') way = '';
  show(ROUTES[to]);
}
const A = {
  go(v) { if (hash() === v) route(); else location.hash = v; },
  back() {
    if (scr === 'board' || scr === 'failed') return route();
    if (scr === 'radio') return A.go(way === 'net' ? 'tasmota' : way === 'wire' ? 'wire' : 'zigrouter');
    A.go(way === 'undo' ? 'zigrouter' : UP[scr]);
  },
  disc(k) { open[k] = !open[k]; render(); },
  lang() {
    langMenu = !langMenu; render();
    (langMenu ? app.querySelector('.menu [aria-checked=true]') : document.getElementById('lang')).focus();
  },
  setlang(v) {
    L = v; langMenu = false;
    try { localStorage.setItem('zigrouter-install-language', v); } catch (e) { /* not kept then */ }
    render(); document.getElementById('lang').focus();
  },
  copy(k, el) {
    const c = el.parentNode.querySelector('code');
    navigator.clipboard.writeText(c.textContent).then(() => {
      copied = k; render(); toast(t('c.copied'));
      setTimeout(() => { copied = ''; render(); }, 2000);
    }, () => { getSelection().selectAllChildren(c); toast(t('c.select')); });
  },
  pick() {
    if (busy) return;
    navigator.serial.requestPort().then(look, e => {
      // Closed without a choice, most often because the adapter isn't listed.
      if (e.name !== 'NotFoundError') return trouble(fault('portBusy'));
      if (scr === 'wire') { open['wi.none'] = true; render(); }
    });
  },
  copyAll() {
    work('copying', false, async say => {
      const data = await loader.copy(part => say('copy', part));
      D.copy = 'zbbridge-' + (D.is.id ? D.is.id + '-' : '') + today() + '.bin';
      saveAs(data, D.copy);
    }, 'board');
  },
  writeAsk() { ask(t('b.q'), t('b.qLead'), t('b.go'), A.write); },
  async write() { writeIt(await firmware()); },
  copyPick() {
    const f = document.createElement('input');
    f.type = 'file'; f.accept = '.bin,application/octet-stream';
    f.onchange = () => { if (f.files[0]) takeCopy(f.files[0]); };
    f.click();
  }
};

document.addEventListener('click', e => {
  const el = e.target.closest('[data-a]');
  if (el && !(el.classList.contains('menu-bg') && e.target.closest('.menu'))) A[el.dataset.a](el.dataset.v, el);
});
document.addEventListener('input', e => { if (e.target.id === 'host') { host = e.target.value; render(); } });
document.addEventListener('keydown', e => {
  if (!langMenu) return;
  if (e.key === 'Escape') return A.lang();
  if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
  const all = Array.from(app.querySelectorAll('.menu .r')), at = all.indexOf(document.activeElement);
  e.preventDefault();
  all[(at + (e.key === 'ArrowDown' ? 1 : all.length - 1)) % all.length].focus();
});
dlg.addEventListener('click', e => {
  const d = e.target === dlg ? 'close' : (e.target.closest('[data-d]') || { dataset: {} }).dataset.d, then = act;
  if (!d) return;
  dlg.close();
  if (d === 'go') then();
});
// It may come after the next question was opened, so it leaves that one's answer alone.
dlg.addEventListener('close', () => { if (from && from.isConnected) from.focus({ preventScroll: true }); });
addEventListener('hashchange', route);
addEventListener('beforeunload', e => { if (busy && scr !== 'checking') e.preventDefault(); });

(function () {
  let kept = '';
  try { kept = localStorage.getItem('zigrouter-install-language'); } catch (e) { /* the browser's language then */ }
  const tag = (navigator.languages && navigator.languages[0] || navigator.language || '').toLowerCase();
  L = STR[kept] ? kept : (LANGS.find(l => l.match.some(m => tag === m || tag.startsWith(m + '-'))) || LANGS.find(l => l.code === DEFLANG)).code;
  route();
})();
