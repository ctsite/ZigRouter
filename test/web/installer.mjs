// SPDX-License-Identifier: GPL-3.0-or-later
// The install page in a headless Chrome, with the real esptool-js on a serial
// port whose other end is a made-up ESP8266 in here: its ROM's downloader and
// the program esptool puts into it, as far as the page needs them.
//
//   python3 tools/build_installer.py
//   node test/web/installer.mjs [--shots DIR] [--only PART-OF-A-NAME]
//
// It answers at once, so it says nothing about a real chip's speed, an
// adapter's driver or the wires.
import { spawn } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { homedir, tmpdir } from 'node:os';
import { extname, join } from 'node:path';
import { inflateSync } from 'node:zlib';

const CHROME = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
const DIR = process.env.INSTALLER || join(homedir(), 'esp/build/zigrouter/installer');
const at = process.argv.indexOf('--shots'), SHOTS = at > 0 ? process.argv[at + 1] : '';
const sleep = ms => new Promise(r => setTimeout(r, ms)), md5 = b => createHash('md5').update(b).digest();
const tmp = mkdtempSync(join(tmpdir(), 'zigrouter-installer-')), MB = 1 << 20;
if (SHOTS) mkdirSync(SHOTS, { recursive: true });
let bad = 0, good = 0;
function check(ok, what) { if (ok) good++; else { bad++; console.log('FAILED  ' + what); } }
function same(a, b, what) { check(a === b, what + (a === b ? '' : ': ' + JSON.stringify(a) + ' instead of ' + JSON.stringify(b))); }

/* ---------- the chip ---------- */
class Chip {
  constructor(o = {}) {
    Object.assign(this, { magic: 0xfff0c101, size: 2 * MB, silent: false, stopAt: 0, flips: false, frames: 0, erased: 0, stub: false, rx: [], open: false }, o);
    this.flash = Buffer.concat([Buffer.from([0xe9, 1, 3, 0x30]), randomBytes(this.size - 4)]);
  }
  reg(a) {
    if (a === 0x40001000) return this.magic;
    // The MAC address 5c:cf:7f:12:ab:cd, spread as the chip has it.
    if (a === 0x3ff00050) return 0xcd000000;
    if (a === 0x3ff00054) return 0x000012ab;
    if (a === 0x3ff0005c) return 0x005ccf7f;
    if (a === 0x60000014) return 451;
    if (a === 0x60000240) return (Math.log2(this.size) << 16 | 0x40c8) >>> 0;
    return 0;
  }
  frame(b) {
    const out = [0xc0];
    for (const x of b) x === 0xc0 ? out.push(0xdb, 0xdc) : x === 0xdb ? out.push(0xdb, 0xdd) : out.push(x);
    out.push(0xc0);
    this.say(Buffer.from(out));
  }
  answer(op, value = 0, data = Buffer.alloc(0), status = [0, 0]) {
    const h = Buffer.alloc(8);
    h[0] = 1; h[1] = op; h.writeUInt16LE(data.length + 2, 2); h.writeUInt32LE(value >>> 0, 4);
    this.frame(Buffer.concat([h, data, Buffer.from(status)]));
  }
  hear(bytes) {
    for (const x of bytes) {
      if (x !== 0xc0) { if (this.in) this.rx.push(x); continue; }
      if (this.in && this.rx.length) { const f = this.rx; this.rx = []; this.in = false; this.take(f); } else { this.in = true; this.rx = []; }
    }
  }
  take(raw) {
    const f = [];
    for (let i = 0; i < raw.length; i++) f.push(raw[i] === 0xdb ? (raw[++i] === 0xdc ? 0xc0 : 0xdb) : raw[i]);
    const b = Buffer.from(f);
    if (this.silent) return;
    if (this.stopAt && ++this.frames >= this.stopAt) return this.unplug();
    if (this.reading) return this.more(b);
    if (b[0] !== 0) return;
    const op = b[1], d = b.subarray(8), u = n => d.readUInt32LE(4 * n);
    // The ROM says something here and esptool's program zero: that is how they are told apart.
    if (op === 0x08) { for (let i = 0; i < (this.stub ? 1 : 8); i++) this.answer(op, this.stub ? 0 : 0x20120707); } else if (op === 0x0a) this.answer(op, this.reg(u(0)));
    else if (op === 0x09 || op === 0x05 || op === 0x07) this.answer(op);
    else if (op === 0x06) { this.answer(op); this.stub = true; this.frame(Buffer.from('OHAI')); } else if (!this.stub) this.answer(op, 0, undefined, [1, 5]);
    else if (op === 0xd0) { this.flash.fill(0xff); this.erased++; this.answer(op); } else if (op === 0x10) { this.job = { size: u(0), blocks: u(1), at: u(3), got: [] }; this.answer(op); } else if (op === 0x11) {
      const data = d.subarray(16, 16 + u(0));
      if (u(1) !== this.job.got.length || data.reduce((a, x) => a ^ x, 0xef) !== b.readUInt32LE(4)) return this.answer(op, 0, undefined, [1, 7]);
      this.job.got.push(data);
      this.answer(op);
      if (this.job.got.length === this.job.blocks) {
        const all = inflateSync(Buffer.concat(this.job.got));
        same(all.length, this.job.size, 'the size told to the chip');
        // Flash can only be written where it was erased.
        for (let i = 0; i < all.length; i++) this.flash[this.job.at + i] &= all[i];
        if (this.flips) this.flash[this.job.at + 5000] ^= 1;
      }
    } else if (op === 0x12) this.answer(op);
    else if (op === 0x13) this.answer(op, 0, md5(this.flash.subarray(u(0), u(0) + u(1))));
    else if (op === 0xd2) { this.answer(op); this.reading = { at: u(0), n: u(1), block: u(2), sent: 0 }; this.more(null); } else this.answer(op, 0, undefined, [1, 5]);
  }
  more(ack) {
    const r = this.reading;
    if (ack) same(ack.readUInt32LE(0), r.sent, 'the acknowledged part of the copy');
    if (r.sent === r.n) { this.reading = null; return this.frame(md5(this.flash.subarray(r.at, r.at + r.n))); }
    const part = this.flash.subarray(r.at + r.sent, r.at + r.sent + r.block);
    r.sent += part.length;
    this.frame(part);
  }
}

// navigator.serial, whose bytes go through the debugger to the chip.
const PORT = `(() => {
  const lost = n => new DOMException(n, n), serial = new EventTarget(), b64 = u => btoa(String.fromCharCode(...u));
  const port = new EventTarget();
  Object.assign(port, { connected: true, readable: null, writable: null, getInfo: () => ({}), setSignals: async () => {}, getSignals: async () => ({}),
    async open() {
      if (fake.taken) throw lost('NetworkError');
      if (this.readable) throw lost('InvalidStateError');
      this.readable = new ReadableStream({ start: c => { fake.in = c; } });
      this.writable = new WritableStream({ write: u => { if (!port.connected) throw lost('NetworkError'); for (let i = 0; i < u.length; i += 8192) toChip(b64(u.subarray(i, i + 8192))); } });
    },
    async close() { if (this.readable && this.readable.locked) throw new TypeError('locked'); this.readable = this.writable = null; } });
  window.fake = { port, taken: false, pick: true,
    feed(s) { try { fake.in.enqueue(Uint8Array.from(atob(s), c => c.charCodeAt(0))); } catch (e) { /* closed */ } },
    unplug() { port.connected = false; try { fake.in.error(lost('NetworkError')); } catch (e) {} const e = new Event('disconnect'); Object.defineProperty(e, 'target', { value: port }); serial.dispatchEvent(e); } };
  serial.requestPort = async () => { if (!fake.pick) throw lost('NotFoundError'); return port; };
  serial.getPorts = async () => [port];
  Object.defineProperty(navigator, 'serial', { value: serial, configurable: true });
})()`;

/* ---------- the browser ---------- */
const kinds = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.gz': 'application/gzip' };
const swap = new Map();   // files to serve otherwise: path -> body, or null for none
const www = createServer((q, a) => {
  // Below a path, as on Pages.
  const p = decodeURIComponent(q.url.split('?')[0]).replace(/^\/ZigRouter\//, '').replace(/^$/, 'index.html'), who = q.headers['x-swap'];
  let body = swap.has(p) && who !== 'no' ? swap.get(p) : undefined;
  if (body === undefined) try { body = readFileSync(join(DIR, p)); } catch { body = null; }
  a.writeHead(body ? 200 : 404, { 'Content-Type': kinds[extname(p)] || 'application/octet-stream' });
  a.end(body || '');
});
await new Promise(r => www.listen(0, '127.0.0.1', r));
const SITE = 'http://localhost:' + www.address().port + '/ZigRouter/';
const chrome = spawn(CHROME, ['--headless=new', '--remote-debugging-port=0', '--user-data-dir=' + join(tmp, 'profile'), '--no-first-run', '--no-default-browser-check', '--disable-extensions',
  '--disable-background-networking', '--disable-renderer-backgrounding', '--disable-backgrounding-occluded-windows', '--disable-background-timer-throttling', '--hide-scrollbars', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
process.on('exit', () => chrome.kill());
const ws = new WebSocket(await new Promise((ok, no) => {
  let s = '';
  chrome.stderr.on('data', d => { s += d; const m = /ws:\/\/\S+/.exec(s); if (m) ok(m[0]); });
  chrome.on('exit', () => no(new Error('Chrome ended: ' + s.slice(-300))));
}));
await new Promise(r => { ws.onopen = r; });
let id = 0;
const waits = new Map(), hears = new Map();
const call = (method, params = {}, sessionId) => new Promise((ok, no) => { waits.set(++id, [ok, no]); ws.send(JSON.stringify({ id, method, params, sessionId })); });
ws.onmessage = e => {
  const m = JSON.parse(e.data);
  if (m.id) { const [ok, no] = waits.get(m.id); waits.delete(m.id); m.error ? no(new Error(m.error.message)) : ok(m.result); } else if (hears.has(m.sessionId)) hears.get(m.sessionId)(m);
};

async function visit({ width = 390, height = 844, dark = false, lang = 'en-US', hash = '', chip = null, serial = true } = {}) {
  const { browserContextId } = await call('Target.createBrowserContext'), down = mkdtempSync(join(tmp, 'down-'));
  const { targetId } = await call('Target.createTarget', { url: 'about:blank', browserContextId, newWindow: true });
  const { sessionId } = await call('Target.attachToTarget', { targetId, flatten: true }), c = (m, a) => call(m, a, sessionId);
  const p = { down, chip, errors: [], asked: [], chooser: null };
  hears.set(sessionId, m => {
    const a = m.params;
    if (m.method === 'Runtime.exceptionThrown') p.errors.push(a.exceptionDetails.exception?.description || a.exceptionDetails.text);
    if (m.method === 'Runtime.consoleAPICalled' && a.type === 'error') p.errors.push(a.args.map(x => x.value || x.description).join(' '));
    if (m.method === 'Log.entryAdded' && a.entry.level === 'error' && a.entry.source !== 'network') p.errors.push(a.entry.text);
    if (m.method === 'Network.requestWillBeSent') p.asked.push(a.request.url);
    if (m.method === 'Runtime.bindingCalled') p.chip.hear(Buffer.from(a.payload, 'base64'));
    if (m.method === 'Page.fileChooserOpened') p.chooser = a.backendNodeId;
  });
  await Promise.all(['Runtime.enable', 'Page.enable', 'Log.enable', 'Network.enable'].map(m => c(m)));
  await call('Browser.setDownloadBehavior', { behavior: 'allow', browserContextId, downloadPath: down });
  await c('Emulation.setFocusEmulationEnabled', { enabled: true });
  await c('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1.5, mobile: width < 600 });
  await c('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: dark ? 'dark' : 'light' }, { name: 'prefers-reduced-motion', value: 'reduce' }] });
  await c('Emulation.setUserAgentOverride', { userAgent: 'zigrouter-test', acceptLanguage: lang });
  await c('Page.setInterceptFileChooserDialog', { enabled: true });
  await c('Runtime.addBinding', { name: 'toChip' });
  await c('Page.addScriptToEvaluateOnNewDocument', { source: serial ? PORT : "Object.defineProperty(navigator,'serial',{value:undefined})" });
  p.run = async js => {
    const r = await c('Runtime.evaluate', { expression: js, awaitPromise: true, returnByValue: true, userGesture: true });
    if (r.exceptionDetails) throw new Error((r.exceptionDetails.exception?.description || r.exceptionDetails.text) + ' in ' + js);
    return r.result.value;
  };
  p.until = async (js, ms = 20000) => {
    for (const end = Date.now() + ms; ;) {
      if (await p.run(js).catch(() => false)) return;
      if (Date.now() > end) throw new Error('waited for ' + js + '; the page says: ' + (await p.run('document.body.innerText')).replace(/\s+/g, ' ').slice(0, 300) + '; errors: ' + p.errors.join(' '));
      await sleep(40);
    }
  };
  p.on = (s, ms) => p.until('document.querySelector(".main").dataset.s===' + JSON.stringify(s), ms);
  p.press = (a, v) => p.run(`(()=>{const e=document.querySelector('[data-a=${JSON.stringify(a)}]${v == null ? '' : `[data-v=${JSON.stringify(v)}]`}');if(!e)throw new Error('no ${a}');e.click()})()`);
  p.type = s => p.run(`(()=>{const e=document.getElementById('host');e.focus();e.value=${JSON.stringify(s)};e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
  p.text = () => p.run('document.body.innerText');
  p.give = async f => { for (let i = 0; !p.chooser; i++) { if (i > 100) throw new Error('no file chooser'); await sleep(20); } await c('DOM.setFileInputFiles', { files: [f], backendNodeId: p.chooser }); p.chooser = null; };
  p.plug = next => {
    p.chip = next;
    let line = Promise.resolve();
    next.say = b => { line = line.then(() => c('Runtime.evaluate', { expression: `fake.feed('${b.toString('base64')}')` })); };
    next.unplug = () => { next.silent = true; line = line.then(() => c('Runtime.evaluate', { expression: 'fake.unplug()' })); };
    return c('Runtime.evaluate', { expression: 'fake.port.connected=true' });
  };
  p.pic = async name => {
    const wide = await p.run('document.documentElement.scrollWidth');
    check(wide <= width, name + ': ' + wide + ' px wide in ' + width);
    const two = await p.run('[...document.querySelectorAll(".b")].filter(e=>{const r=document.createRange();r.selectNodeContents(e.querySelector("span")||e);return new Set([...r.getClientRects()].map(x=>Math.round(x.top/8))).size>1}).map(e=>e.innerText).join(" | ")');
    check(!two, name + ': two lines in ' + two);
    if (!SHOTS) return;
    const h = Math.max(height, await p.run('document.documentElement.scrollHeight'));
    await c('Emulation.setDeviceMetricsOverride', { width, height: h, deviceScaleFactor: 1.5, mobile: width < 600 });
    await sleep(60);
    writeFileSync(join(SHOTS, name + '.png'), Buffer.from((await c('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
    await c('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1.5, mobile: width < 600 });
  };
  p.end = async what => {
    same(p.errors.join('\n'), '', what + ': errors');
    check(p.asked.every(u => u.startsWith(SITE) || /^(data|blob):/.test(u)), what + ': asked only its own site: ' + p.asked.filter(u => !u.startsWith(SITE)));
    await call('Target.closeTarget', { targetId });
  };
  if (chip) await p.plug(chip);
  await c('Page.navigate', { url: SITE + (hash ? '#' + hash : '') });
  await p.until('document.readyState==="complete" && !!document.querySelector(".main h1")');
  return p;
}

/* ---------- what is tried ---------- */
const INSTALL = JSON.parse(/const INSTALL=(\{.*?\}),LANGS=/.exec(readFileSync(join(DIR, 'index.html'), 'utf8'))[1]);
const IMAGE = readFileSync(join(DIR, 'firmware', INSTALL.bin.file));
const tests = {
  async 'every screen, language, width and theme'() {
    await Promise.all([['en-US', 'en'], ['zh-TW', 'zh'], ['ja-JP', 'ja']].flatMap(([lang, short]) => [[320, true], [320, false], [390, true], [390, false], [1100, true]].map(async ([width, dark]) => {
      const p = await visit({ width, dark, lang });
      for (const h of ['', 'tasmota', 'radio', 'pair', 'zigrouter', 'wire', 'restore']) {
        await p.run(`location.hash=${JSON.stringify(h)}`);
        await p.until(`!busy && scr===ROUTES[${JSON.stringify(h)}]`);
        for (const d of await p.run('[...document.querySelectorAll("[data-a=disc]")].map(e=>e.dataset.v)')) await p.press('disc', d);
        await p.pic([short, width, h || 'start'].join('-') + (dark ? '-dark' : ''));
      }
      await p.run('location.hash="pair"'); await p.until('!busy && scr===ROUTES.pair');
      same(await p.run('[...app.querySelectorAll(".note a")].map(a=>a.href).join(" ")'), 'https://kazebridge32.ctsite.cc/' + { en: '', zh: 'zh-TW/', ja: 'ja/' }[short] + ' https://namibridge32.ctsite.cc/' + { en: '', zh: 'zh-TW/', ja: '' }[short], lang + ': the last screen leads to the other projects');
      await p.end(lang + ' ' + width);
    })));
  },
  async 'out of Tasmota'() {
    const p = await visit({ width: 390 });
    await p.press('go', 'tasmota'); await p.on('put');
    same(await p.run('document.activeElement.tagName'), 'H1', 'the focus is on the new title');
    const link = () => p.run('(e=>e.getAttribute("href")+"|"+e.getAttribute("aria-disabled"))(document.querySelector("a[target=_blank]"))');
    same(await link(), 'null|true', 'nothing to open without an address');
    // Only an address gets into a link and a command.
    for (const x of ['192.168.1.20; rm -rf ~', '$(id)', '1.2.3.4 && x', '"', '-h', 'a`b`', '1.2.3.4|x']) {
      await p.type(x);
      same(await link(), 'null|true', 'not an address: ' + x);
      check(await p.run('document.getElementById("host").getAttribute("aria-invalid")==="true"'), 'it is told about ' + x);
    }
    await p.pic('en-390-tasmota-bad');
    await p.type(' http://192.168.1.20/up ');
    // Tasmota turns /up away for whoever comes from another site.
    same(await link(), 'http://192.168.1.20/|null', 'the link goes to the front page');
    await p.pic('en-390-tasmota-address');
    await p.press('go', 'radio'); await p.on('radio');
    check((await p.text()).includes('Step 2 of 3'), 'the second step of three');
    same(await p.run('document.querySelector("code").textContent'), 'python3 efr32_xmodem.py --ncp 192.168.1.20', 'the command has the address');
    await p.pic('en-390-tasmota-radio');
    await p.press('go', 'pair'); await p.on('pair');
    same(await link(), 'http://192.168.1.20/|null', 'the address is kept to the end');
    await p.press('back'); await p.on('radio'); await p.press('back'); await p.on('put'); await p.press('back'); await p.on('start');
    // What it hands out is what was published.
    for (const f of [INSTALL.gz, INSTALL.bin]) same(createHash('sha256').update(readFileSync(join(DIR, 'firmware', f.file))).digest('hex'), f.sha256, f.file);
    await p.end('out of Tasmota');
  },
  async 'by the cable, with a copy, and back again'() {
    const chip = new Chip(), was = Buffer.from(chip.flash), p = await visit({ hash: 'wire', chip, lang: 'zh-TW' });
    await p.press('pick'); await p.on('board');
    same(chip.erased, 0, 'nothing erased by looking');
    await p.pic('zh-390-board');
    await p.press('copyAll'); await p.until('scr==="copying" && D.part>.05'); await p.pic('zh-390-copying');
    await p.until('scr==="board" && !!D.copy', 20000);
    await p.pic('zh-390-board-saved');
    await p.until('true'); for (let i = 0; !readdirSync(p.down).some(f => f.endsWith('.bin')) && i < 100; i++) await sleep(50);
    const name = readdirSync(p.down)[0], copy = join(p.down, name);
    check(/^zbbridge-ABCD-\d{4}-\d\d-\d\d\.bin$/.test(name), 'the name of the copy: ' + name);
    check(readFileSync(copy).equals(was) && chip.flash.equals(was), 'the copy is the whole flash, which is untouched');
    await p.press('write'); await p.on('run', 20000);
    check(chip.flash.subarray(0, IMAGE.length).equals(IMAGE), 'the chip has the published firmware');
    check(chip.flash.subarray(IMAGE.length).every(x => x === 0xff), 'and nothing behind it');
    check((await p.text()).includes('ZigRouter-ABCD'), 'the hotspot by its name');
    await p.pic('zh-390-run');
    await p.press('go', 'radio'); await p.on('radio');
    check((await p.text()).includes('第 5 步，共 6 步'), 'the fifth step of six');
    await p.pic('zh-390-wire-radio');

    // The copy goes back. First files that aren't one.
    await p.run('location.hash="restore"'); await p.on('wire');
    chip.stub = false;
    await p.press('pick'); await p.on('board'); await p.pic('zh-390-undo');
    const small = join(tmp, 'small.bin'), other = join(tmp, 'other.bin');
    writeFileSync(small, was.subarray(0, MB)); writeFileSync(other, Buffer.concat([Buffer.from([0]), was.subarray(1)]));
    for (const [f, code] of [[small, 'bkSize'], [other, 'bkOther']]) { await p.press('copyPick'); await p.give(f); await p.until(`D.bad && D.bad.code==='${code}'`); }
    await p.pic('zh-390-undo-bad');
    same(chip.erased, 1, 'nothing erased for a wrong file');
    await p.press('copyPick'); await p.give(copy); await p.until('dlg.open');
    await p.pic('zh-390-undo-ask');
    await p.run('dlg.querySelector("[data-d=close]").click()');
    same(chip.erased, 1, 'nothing erased before the answer');
    await p.press('copyPick'); await p.give(copy); await p.until('dlg.open');
    await p.run('dlg.querySelector("[data-d=go]").click()'); await p.on('undone', 20000);
    check(chip.flash.equals(was), 'the old contents are back to the last byte');
    await p.pic('zh-390-undone');
    await p.end('by the cable');
  },
  async 'without a copy'() {
    const chip = new Chip(), p = await visit({ hash: 'wire', chip, dark: true });
    await p.press('pick'); await p.on('board');
    await p.press('writeAsk'); await p.until('dlg.open'); await p.pic('en-390-ask');
    same(chip.erased, 0, 'the question comes first');
    await p.run('dlg.querySelector("[data-d=go]").click()'); await p.on('run', 20000);
    check(chip.flash.subarray(0, IMAGE.length).equals(IMAGE), 'the chip has the firmware');
    await p.end('without a copy');
  },
  async 'what goes wrong before anything is erased'() {
    const went = async (name, chip, code, before) => {
      const p = await visit({ hash: 'wire', chip });
      if (before) await p.run(before);
      await p.press('pick'); await p.on('failed', 40000);
      same(await p.run('D.err.code'), code, name); same(chip.erased, 0, name + ': erased'); same(await p.run('D.half'), undefined, name + ': half');
      await p.pic('en-390-failed-' + code);
      await p.end(name);
    };
    await Promise.all([
      went('a chip that says nothing', new Chip({ silent: true }), 'noBoard'),
      went('an ESP32', new Chip({ magic: 0x00f01d83 }), 'wrongChip'),
      went('1 MB of flash', new Chip({ size: MB }), 'smallFlash'),
      went('a port in use', new Chip(), 'portBusy', 'fake.taken=true'),
      went('an adapter pulled out', new Chip({ stopAt: 30 }), 'portGone')
    ]);
    const p = await visit({ hash: 'wire', chip: new Chip() });
    await p.run('fake.pick=false'); await p.press('pick'); await p.until('!!document.querySelector("[data-v=\\"wi.none\\"][aria-expanded=true]")');
    check(true, 'no choice opens the help'); await p.end('no choice');
  },
  async 'what goes wrong while it is written'() {
    const chip = new Chip({ flips: true }), p = await visit({ hash: 'wire', chip });
    await p.press('pick'); await p.on('board'); await p.run('A.write()'); await p.on('failed', 20000);
    same(await p.run('D.err.code+D.half'), 'verifytrue', 'one wrong bit is found');
    await p.pic('en-390-failed-verify');
    // The same port again, after an adapter that was pulled out halfway.
    const cut = new Chip({ magic: 0xfff0c101 });
    await p.plug(cut); await p.press('pick'); await p.on('board'); cut.stopAt = 8;
    await p.run('A.write()'); await p.on('failed', 20000);
    same(await p.run('D.err.code+D.half'), 'portGonetrue', 'pulled out halfway');
    const last = new Chip();
    await p.plug(last); await p.press('pick'); await p.on('board'); await p.run('A.write()'); await p.on('run', 20000);
    check(last.flash.subarray(0, IMAGE.length).equals(IMAGE), 'the next try works');
    await p.end('while it is written');
  },
  async 'keyboard, languages, no serial port'() {
    const p = await visit({ serial: false, hash: 'wire' });
    check(!await p.run('!!document.querySelector("[data-a=pick]")') && (await p.text()).includes('Chrome or Edge'), 'it says which browser can');
    await p.press('lang'); same(await p.run('document.activeElement.dataset.v'), 'en', 'the menu has the focus'); await p.pic('en-390-menu');
    await p.run('document.dispatchEvent(new KeyboardEvent("keydown",{key:"Escape"}))');
    same(await p.run('document.activeElement.id'), 'lang', 'Escape goes back to the button');
    await p.press('lang'); await p.press('setlang', 'ja');
    same(await p.run('document.documentElement.lang+document.title'), 'jaZigRouter をインストール', 'the language changes');
    await p.run('location.reload()'); await sleep(300); await p.until('!!document.querySelector(".main h1")');
    same(await p.run('L'), 'ja', 'and is kept');
    await p.end('keyboard');
  },
  // Last, as every page here would get the wrong files.
  async 'files that are missing or damaged'() {
    const name = 'firmware/' + INSTALL.bin.file;
    for (const [what, file, body, code] of [['missing', name, null, 'download'], ['damaged', name, Buffer.concat([IMAGE.subarray(0, -1), Buffer.from([1])]), 'damaged'], ['no esptool-js', INSTALL.tool.slice(2), null, 'download']]) {
      swap.set(file, body);
      const chip = new Chip(), p = await visit({ hash: 'wire', chip });
      await p.press('pick'); await p.on('failed'); same(await p.run('D.err.code'), code, what); same(chip.erased, 0, what + ': erased');
      await p.end(what); swap.clear();
    }
  }
};
const only = process.argv.indexOf('--only') > 0 ? process.argv[process.argv.indexOf('--only') + 1] : '';
const started = Date.now(), names = Object.keys(tests).filter(n => n.includes(only));
const one = async n => { const t = Date.now(); try { await tests[n](); console.log('%s  %ss', n, ((Date.now() - t) / 1000).toFixed(1)); } catch (e) { check(false, n + ': ' + e.message); } };
await Promise.all(names.slice(0, -1).map(one));
await one(names.at(-1));
ws.close(); chrome.kill(); www.close();
await sleep(300);
rmSync(tmp, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
console.log('%d ok, %d failed, %ss', good, bad, ((Date.now() - started) / 1000).toFixed(0));
process.exit(bad ? 1 : 0);
