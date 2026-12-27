// SPDX-License-Identifier: GPL-3.0-or-later
// The website in a headless Chrome: the house, the languages, and every
// screen of the demo, whose router is made up in the browser.
//
//   python3 tools/build_site.py --no-installer --quick --out DIR
//   node test/web/site.mjs DIR [--shots DIR]
import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { extname, join, normalize } from 'node:path';

const CHROME = process.env.CHROME || ['/Applications/Google Chrome.app/Contents/MacOS/Google Chrome', '/usr/bin/google-chrome'].find(existsSync);
const DIR = process.argv[2], shotsAt = process.argv.indexOf('--shots'), SHOTS = shotsAt > 0 ? process.argv[shotsAt + 1] : '';
if (!DIR || !CHROME) throw new Error('node test/web/site.mjs DIR, and Chrome');
if (SHOTS) mkdirSync(SHOTS, { recursive: true });
const sleep = ms => new Promise(r => setTimeout(r, ms));
let good = 0, bad = 0;
function check(ok, what) { if (ok) good++; else { bad++; console.log('FAILED  ' + what); } }

const TYPES = { '.html': 'text/html; charset=utf-8', '.css': 'text/css', '.js': 'text/javascript', '.svg': 'image/svg+xml', '.png': 'image/png' };
const server = createServer((q, r) => {
  let f = join(DIR, normalize(decodeURIComponent(new URL(q.url, 'http://x').pathname)));
  if (existsSync(f) && statSync(f).isDirectory()) f = join(f, 'index.html');
  if (!existsSync(f)) { r.writeHead(404); return r.end(); }
  r.writeHead(200, { 'Content-Type': TYPES[extname(f)] || 'application/octet-stream' }); r.end(readFileSync(f));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const HERE = 'http://127.0.0.1:' + server.address().port + '/';

const tmp = mkdtempSync(join(tmpdir(), 'zigrouter-site-'));
const chrome = spawn(CHROME, ['--headless=new', '--remote-debugging-port=0', '--user-data-dir=' + tmp, '--no-first-run', '--hide-scrollbars', ...(process.env.CI ? ['--no-sandbox'] : []), 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const socket = await new Promise((r, no) => { let b = ''; chrome.stderr.on('data', d => { b += d; const m = /ws:\/\/\S+/.exec(b); if (m) r(m[0]); }); chrome.on('exit', () => no(new Error('Chrome ended: ' + b))); });
const ws = new WebSocket(socket); await new Promise(r => { ws.onopen = r; });
let id = 0; const wait = new Map(), errors = [], outside = [];
ws.onmessage = e => {
  const m = JSON.parse(e.data), p = m.params;
  if (m.id) { const [a, b] = wait.get(m.id); wait.delete(m.id); if (m.error) b(new Error(m.error.message)); else a(m.result); }
  else if (m.method === 'Runtime.exceptionThrown') errors.push(p.exceptionDetails.exception?.description || p.exceptionDetails.text);
  else if (m.method === 'Network.requestWillBeSent' && !p.request.url.startsWith(HERE) && !p.request.url.startsWith('data:')) outside.push(p.request.url);
};
const send = (method, params = {}, sessionId) => new Promise((a, b) => { wait.set(++id, [a, b]); ws.send(JSON.stringify({ id, method, params, sessionId })); });
async function open(path, { w = 1280, h = 900, lang = 'en-US', dark = false } = {}) {
  const { browserContextId } = await send('Target.createBrowserContext'), { targetId } = await send('Target.createTarget', { url: 'about:blank', browserContextId });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true }), c = (m, p) => send(m, p, sessionId);
  for (const d of ['Page', 'Runtime', 'Network']) await c(d + '.enable');
  await c('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: w < 600 });
  await c('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: dark ? 'dark' : 'light' }] });
  const { userAgent } = await send('Browser.getVersion');
  await c('Emulation.setUserAgentOverride', { userAgent, acceptLanguage: lang });
  await c('Page.navigate', { url: HERE + path });
  const ev = async x => { const r = await c('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); if (r.exceptionDetails) throw new Error(x + ': ' + (r.exceptionDetails.exception?.description || r.exceptionDetails.text)); return r.result.value; };
  const until = async (x, what, s = 12) => { const end = Date.now() + s * 1000; for (;;) { let ok = false; try { ok = await ev(x); } catch { /* the page is loading */ } if (ok) { check(true, what); return true; } if (Date.now() > end) { check(false, what); return false; } await sleep(100); } };
  const shot = async name => { if (SHOTS) writeFileSync(join(SHOTS, name + '.png'), Buffer.from((await c('Page.captureScreenshot', { format: 'png' })).data, 'base64')); };
  return { ev, until, shot, press: s => ev('document.querySelector(' + JSON.stringify(s) + ').click()') };
}

async function house() {
  const p = await open('');
  await p.until('document.querySelector("#at-landing").checked && document.querySelector(".place.moves")', 'the house plugs ZigRouter in by itself');
  for (const [at, count] of [['none', 3], ['kitchen', 6], ['landing', 9], ['attic', 3]]) {
    if (at === 'none') await p.press('label[for=at-none]'); else await p.ev('document.querySelector(".outlet[data-at=' + at + ']").dispatchEvent(new MouseEvent("click",{bubbles:true}))');
    await sleep(900);
    const got = await p.ev('({ on: [...document.querySelectorAll(".dev circle")].filter(c => getComputedStyle(c).fill === "rgb(255, 255, 255)").length, says: document.querySelector(".says").innerText })');
    check(got.on === count && got.says.includes(String(at === 'attic' ? '' : count)), at + ': ' + JSON.stringify(got));
    await p.shot('house-' + at);
  }
}
async function languages() {
  for (const [lang, path, html] of [['zh-TW', '/zh-TW/', 'zh-Hant-TW'], ['ja-JP', '/ja/', 'ja'], ['de-DE', '/', 'en']]) {
    const p = await open('', { lang });
    await p.until('document.readyState === "complete" && location.pathname === "' + path + '"', lang + ' lands on ' + path);
    check(await p.ev('document.documentElement.lang') === html, lang + ' has its language');
  }
  const p = await open('', { lang: 'ja-JP' });
  await p.until('location.pathname === "/ja/" && document.readyState === "complete"', 'Japanese first');
  await p.press('[data-lang=en]');
  await p.until('location.pathname === "/" && document.readyState === "complete"', 'a chosen language stays');
  for (const w of [320, 390, 820, 1280]) for (const path of ['', 'zh-TW/', 'ja/']) {
    const q = await open(path, { w, lang: 'en' });
    await q.until('document.readyState === "complete"', path + ' loads');
    check(await q.ev('document.documentElement.scrollWidth') <= w, path + ' at ' + w + ' scrolls sideways');
  }
}
async function demo(l, dark) {
  const p = await open('demo/?l=' + l, { w: 390, h: 760, dark }), tab = t => p.press('[data-v=' + t + ']');
  await p.until('document.querySelector(".tabs, [data-v=zigbee]")', l + ': the demo shows its status');
  check((await p.ev('[...document.querySelectorAll("[data-a=tab]")].map(x => x.dataset.v).join()')) === 'status,zigbee,logs,settings', l + ': the tabs are in their order');
  await p.shot('demo-' + l + '-status');
  await tab('zigbee');
  await p.until('document.querySelector("[data-a=zbping]")', l + ': there is a ping'); await p.press('[data-a=zbping]');
  await p.until('/27/.test(document.querySelector("#app").innerText)', l + ': the ping is answered');
  await p.shot('demo-' + l + '-zigbee');
  await p.press('[data-a=names]'); await p.until('document.querySelector("#ip")', l + ': the names ask for an address');
  await p.ev('(() => { const i = document.querySelector("#ip"); i.value = "192.0.2.10"; i.dispatchEvent(new Event("input", { bubbles: true })); i.dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true })); })()');
  await p.until('document.querySelector("#nq")', l + ': the names arrive'); await p.shot('demo-' + l + '-names');
  await p.press('[data-a=back]'); await p.press('[data-a=map]');
  await p.until('document.querySelector("#map") && /24/.test(document.querySelector("#app").innerText)', l + ': the map is drawn', 15); await sleep(1500); await p.shot('demo-' + l + '-map');
  await p.press('[data-a=back]'); await tab('settings');
  await p.ev('(() => { const s = document.querySelector("#ch"); s.value = "beta"; s.dispatchEvent(new Event("change", { bubbles: true })); })()'); await sleep(2500);
  check(await p.ev('document.querySelector("#ch").value') === 'beta', l + ': the channel stays'); await p.shot('demo-' + l + '-settings');
  await tab('logs'); await p.until('/EmberZNet/.test(document.querySelector("#app").innerText)', l + ': the logs are there');
}

try {
  await Promise.all([house(), languages(), demo('zh-Hant', false), demo('en', true)]);
  check(!errors.length, 'errors: ' + errors.join('\n'));
  check(!outside.length, 'requests elsewhere: ' + outside.join(' '));
} finally {
  ws.close(); chrome.kill(); server.close(); await sleep(300); rmSync(tmp, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
}
console.log(good + ' checks passed' + (bad ? ', ' + bad + ' failed' : ''));
process.exit(bad ? 1 : 0);
