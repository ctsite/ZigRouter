// SPDX-License-Identifier: GPL-3.0-or-later
// How the router's own page tells of a new version, in a headless Chrome
// against tools/mock_server.py: the dot on Settings, which every page with tabs
// shows, when it comes and when it goes. And that the pages fit, dark and light,
// on narrow screens and wide ones.
//
//   node test/web/page.mjs [--shots DIR]
import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const CHROME = process.env.CHROME || ['/Applications/Google Chrome.app/Contents/MacOS/Google Chrome', '/usr/bin/google-chrome'].find(existsSync);
const MOCK = fileURLToPath(new URL('../../tools/mock_server.py', import.meta.url));
const shotsAt = process.argv.indexOf('--shots'), SHOTS = shotsAt > 0 ? process.argv[shotsAt + 1] : '';
if (!CHROME) throw new Error('Chrome is missing');
if (SHOTS) mkdirSync(SHOTS, { recursive: true });
const sleep = ms => new Promise(r => setTimeout(r, ms));
let good = 0, bad = 0;
function check(ok, what) { if (ok) good++; else { bad++; console.log('FAILED  ' + what); } }

const tmp = mkdtempSync(join(tmpdir(), 'zigrouter-page-')), mocks = [], errors = [];
const chrome = spawn(CHROME, ['--headless=new', '--remote-debugging-port=0', '--user-data-dir=' + tmp, '--no-first-run', '--hide-scrollbars', '--host-resolver-rules=MAP * ~NOTFOUND,EXCLUDE 127.0.0.1', ...(process.env.CI ? ['--no-sandbox'] : []), 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const socket = await new Promise((r, no) => { let b = ''; chrome.stderr.on('data', d => { b += d; const m = /ws:\/\/\S+/.exec(b); if (m) r(m[0]); }); chrome.on('exit', () => no(new Error('Chrome ended: ' + b))); });
const ws = new WebSocket(socket); await new Promise(r => { ws.onopen = r; });
let id = 0; const wait = new Map();
ws.onmessage = e => {
  const m = JSON.parse(e.data);
  if (m.id) { const [a, b] = wait.get(m.id); wait.delete(m.id); if (m.error) b(new Error(m.error.message)); else a(m.result); }
  else if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text);
};
const send = (method, params = {}, sessionId) => new Promise((a, b) => {
  const late = setTimeout(() => b(new Error('no answer from Chrome to ' + method)), 20000);
  wait.set(++id, [x => { clearTimeout(late); a(x); }, x => { clearTimeout(late); b(x); }]); ws.send(JSON.stringify({ id, method, params, sessionId }));
});

// A made-up router of its own, for a page of its own.
async function router(...flags) {
  const port = await new Promise(r => { const s = createServer().listen(0, '127.0.0.1', () => { const n = s.address().port; s.close(() => r(n)); }); });
  const m = spawn('python3', [MOCK, '--port', port, ...flags], { stdio: ['ignore', 'pipe', 'inherit'] });
  mocks.push(m); await new Promise((r, no) => { m.stdout.once('data', r); m.once('exit', () => no(new Error('the mock server ended'))); });
  return 'http://127.0.0.1:' + port + '/';
}
async function open(url, { w = 390, h = 844, lang = 'en-US', dark = false, still = false } = {}) {
  const { browserContextId } = await send('Target.createBrowserContext');
  const { targetId } = await send('Target.createTarget', { url: 'about:blank', browserContextId });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true }), c = (m, p) => send(m, p, sessionId);
  await c('Page.enable'); await c('Runtime.enable'); await c('Emulation.setFocusEmulationEnabled', { enabled: true });
  await c('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: w < 600 });
  await c('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: dark ? 'dark' : 'light' }, { name: 'prefers-reduced-motion', value: still ? 'reduce' : '' }] });
  await c('Emulation.setUserAgentOverride', { userAgent: (await send('Browser.getVersion')).userAgent, acceptLanguage: lang });
  await c('Page.navigate', { url });
  const ev = async x => { const r = await c('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); if (r.exceptionDetails) throw new Error(x + ': ' + (r.exceptionDetails.exception?.description || r.exceptionDetails.text)); return r.result.value; };
  const until = async (x, what, s = 12) => { const end = Date.now() + s * 1000; for (;;) { let ok = false; try { ok = await ev(x); } catch { /* the page is loading */ } if (ok) { check(true, what); return true; } if (Date.now() > end) { check(false, what); return false; } await sleep(60); } };
  const shot = async name => { if (SHOTS) writeFileSync(join(SHOTS, name + '.png'), Buffer.from((await c('Page.captureScreenshot', { format: 'png' })).data, 'base64')); };
  const press = s => ev('document.querySelector(' + JSON.stringify(s) + ').click()');
  const pick = v => ev('(() => { const s = document.querySelector("#ch"); s.value = "' + v + '"; s.dispatchEvent(new Event("change", { bubbles: true })); })()');
  return { ev, until, shot, press, pick, tab: t => press('.tabs [data-v=' + t + ']') };
}
const ROW = 'document.querySelector(".r.new")?.getBoundingClientRect().bottom < innerHeight - 80';
const DOT = '!!document.querySelector(".tabs [data-v=settings] .nd")', TABS = 'document.querySelectorAll(".tabs button").length', LABEL = 'document.querySelector(".tabs [data-v=settings]").getAttribute("aria-label")';
const TEXT = 'document.querySelector("#app").innerText', WHERE = '[...document.querySelectorAll(".tabs svg")].map(x => { const r = x.getBoundingClientRect(); return [r.x, r.y, r.width].join(); }).join(" ")';

// The router finds one while the page is open.
async function found() {
  const p = await open(await router('--update', '--auto', '5'));
  await p.until(TABS + ' === 4', 'the page is there'); check(!await p.ev(DOT) && await p.ev(LABEL) === null, 'no dot before there is a version');
  const before = await p.ev(WHERE); await p.ev('(window.kept = document.querySelector("h1")), document.querySelector(".tabs [data-v=zigbee]").focus()');
  await p.until(DOT, 'the dot comes by itself');
  check(await p.ev('window.kept === document.querySelector("h1") && document.activeElement === document.querySelector(".tabs [data-v=zigbee]")'), 'without drawing the page again, or moving the focus');
  check(await p.ev(WHERE) === before, 'and the icons stay where they were');
  check(await p.ev(LABEL) === 'Settings, new firmware available', 'a screen reader says it: ' + await p.ev(LABEL));
  check(/Version 0\.3\.0 is available/.test(await p.ev(TEXT)), 'Status names the version'); await p.shot('new-status');
  await p.press('[data-a=offer]'); check(await p.ev('(() => { const b = document.querySelector("[data-a=otainstall]").getBoundingClientRect(); return document.activeElement.id === "offer" && b.top > 0 && b.bottom <= document.querySelector(".tabs").getBoundingClientRect().top; })()'), 'which leads to where it is installed'); await p.shot('new-offer');
  for (const t of ['zigbee', 'logs', 'settings']) { await p.tab(t); check(await p.ev(DOT), 'the dot is on ' + t); }
  await p.tab('zigbee');
  for (const a of ['map', 'names']) {
    await p.press('[data-a=' + a + ']'); check(await p.ev(TABS + ' === 4 && ' + DOT + ' && document.querySelector(".tabs [aria-current]").dataset.v === "zigbee"'), 'the dot is on ' + a);
    await p.press('[data-a=back]');
  }
  await p.tab('status'); await p.press('[data-a=info]'); check(await p.ev(TABS + ' === 4 && ' + DOT), 'the dot is on the bridge information');
  await p.tab('settings'); check(await p.ev('!!document.querySelector("#ch")'), 'a tab leads away from there');
  await p.press('[data-a=towifi]'); check(await p.ev(TABS) === 0, 'choosing a Wi-Fi network has no tabs'); await p.press('[data-a=back]');
  // Another check with an offer there, another channel, and the update itself.
  await p.press('[data-a=otacheck]'); check(await p.ev(DOT), 'the dot stays when a check begins');
  let gone = 0; for (const end = Date.now() + 3500; Date.now() < end; await sleep(50)) if (!await p.ev(DOT)) gone++;
  check(!gone, 'and until it ends');
  await p.pick('beta'); check(!await p.ev(DOT), 'another channel takes it away at once');
  await p.until(DOT + ' && /0\\.4\\.0-beta\\.1/.test(' + TEXT + ')', 'the version there brings it back');
  await p.press('[data-a=otainstall]'); check(!await p.ev(DOT), 'no dot while it is installed');
  await p.until('/0\\.4\\.0-beta\\.1/.test(' + TEXT + ') && ' + TABS + ' === 4 && !document.querySelector("[role=progressbar]") && !/0\\.2\\.0/.test(' + TEXT + ')', 'the update is done', 30);
  check(!await p.ev(DOT), 'nor afterwards');
}
// Whoever built their own isn't told that the official version is new.
async function own() {
  const p = await open(await router('--own', '--auto', '0.5'));
  await p.until(TABS + ' === 4', 'the page of an own build'); await sleep(5500);
  check(!await p.ev(DOT) && !/0\.3\.0/.test(await p.ev(TEXT)), 'the official version is no news there');
  await p.tab('settings'); check(/Official version 0\.3\.0/.test(await p.ev(TEXT)) && !await p.ev('!!document.querySelector(".r.new")'), 'but it is offered');
}
// Back on Stable there is nothing newer.
async function withdrawn() {
  const p = await open(await router('--beta', '--auto', '0.5'));
  await p.until(DOT, 'a beta on the Beta channel'); await p.tab('settings'); await p.pick('stable');
  check(!await p.ev(DOT), 'none on Stable'); await p.until('/Up to date/.test(' + TEXT + ')', 'the check there ends'); await sleep(3200); check(!await p.ev(DOT), 'and it finds none');
}
async function failing() {
  const p = await open(await router('--fail', '--auto', '0.5'));
  await p.until(TABS + ' === 4', 'the page of a router without internet'); await sleep(5500); check(!await p.ev(DOT) && !await p.ev('!!document.querySelector(".tabbed .alert")'), 'a check of its own fails quietly');
}
// A module that was a coordinator: joining deletes its network, so it asks first.
async function old() {
  const url = await router('--old'), LEAD = 'document.querySelector("#dlg .lead")?.innerText', STATE = 'document.querySelector("[role=status] .t1").innerText';
  for (const [w, dark, lang] of [[390, false, 'zh-TW'], [390, true, 'en-US'], [320, false, 'ja'], [320, true, 'zh-TW'], [320, false, 'en-US'], [1100, false, 'en-US']]) {
    const p = await open(url, { w, dark, lang }), name = 'old-' + w + (dark ? '-dark-' : '-') + lang.slice(0, 2);
    await p.until(TABS + ' === 4', name + ': the page is there'); await sleep(350); await p.shot(name + '-status'); await p.tab('zigbee'); await sleep(350); await p.shot(name);
    check(await p.ev('document.documentElement.scrollWidth') <= w, name + ' scrolls sideways');
    await p.press('[data-a=zbjoin]'); await sleep(350); await p.shot(name + '-asks');
    check(await p.ev('[...document.querySelectorAll("#dlg button")].every(b => b.scrollWidth <= b.clientWidth && b.offsetHeight === 52)'), name + ': its buttons fit on a line');
    await p.press('#dlg [data-d=close]');
  }
  const p = await open(url);
  await p.until(TABS + ' === 4', 'the page of a former coordinator'); await p.tab('zigbee');
  check(await p.ev(STATE) === 'Not paired' && /ran as a coordinator/.test(await p.ev(TEXT)), 'it isn\'t called relaying: ' + await p.ev(STATE));
  await p.press('[data-a=zbjoin]'); check(/can't be brought back/.test(await p.ev(LEAD)), 'the button asks first');
  await p.press('#dlg [data-d=close]'); await sleep(1500); check(await p.ev(STATE) === 'Not paired', 'Cancel leaves it alone');
  await p.press('[data-a=zbjoin]'); await p.press('#dlg-go');
  await p.until('!document.querySelector("#dlg").open && ' + STATE + ' === "Leaving"', 'the old network goes');
  await p.until(STATE + ' === "Searching"', 'then it searches'); await p.until('!/ran as a coordinator/.test(' + TEXT + ') && !!document.querySelector("#link")', 'and joins', 20);
}
// The Wi-Fi path is there only for whom a bridge has set it up.
async function wifi() {
  const ROWS = 'document.querySelector("[data-a=relay]")', LINE = ROWS + '.previousElementSibling.querySelector(".t2").textContent', SEE = ROWS + '.scrollIntoView({ block: "center", behavior: "instant" })', KEY = '!!document.querySelector(".key .lw")';
  // The bridge is another site to the page, so its name comes across origins.
  const bridge = new URL(await router('--bridge', '2F <b>&amp; stairs')).host;
  const [none, ready, used, lost, bad] = await Promise.all([router(), router('--link', 'ready'), router('--link', 'used', '--at', bridge), router('--link', 'lost'), router('--link', 'ready', '--fail')]);
  const onZigbee = async (url, what) => { const p = await open(url); await p.until(TABS + ' === 4', what); await p.tab('zigbee'); return p; };
  const onMap = async (p, what) => { await p.tab('zigbee'); await p.press('[data-a=map]'); await p.until('/^\\d+ nodes, |^\\d+ 個節點|^\\d+ ノード/.test(document.querySelector("p.lead").textContent)', what + ': the map is drawn', 25); };
  let p = await onZigbee(none, 'a router without a bridge'); check(!await p.ev('!!' + ROWS), 'no Wi-Fi path without one');
  await onMap(p, 'without a bridge'); check(!await p.ev(KEY) && !/Wi-Fi/.test(await p.ev(TEXT)), 'nor on the map');
  p = await onZigbee(lost, 'a silent bridge'); check(await p.ev(LINE) === 'Waiting for the bridge', 'it waits for the bridge: ' + await p.ev(LINE));
  await onMap(p, 'a silent bridge'); await p.press('.card [data-a=node][data-v="0"]'); check(/Wi-Fi path\s+Coordinator\s+Not connected/.test(await p.ev(TEXT)), 'the map says that it isn\'t connected'); await p.shot('wifi-lost-map');
  check(!/0x0000/.test(await p.ev(TEXT)), 'without a name it is just the coordinator');
  p = await onZigbee(ready, 'a bridge'); check(await p.ev(LINE) === 'Connected to the bridge, not used yet', 'it says it is ready: ' + await p.ev(LINE)); await p.ev(SEE); await p.shot('wifi-ready');
  await p.press('[data-a=relay]'); check(await p.ev(ROWS + '.getAttribute("aria-checked") === "false" && /^Off/.test(' + LINE + ')'), 'the switch turns it off at once');
  await sleep(2500); check(await p.ev(ROWS + '.getAttribute("aria-checked")') === 'false', 'and it stays, with the way back'); await p.ev(SEE); await p.shot('wifi-off');
  await onMap(p, 'switched off'); check(!await p.ev(KEY), 'and the map shows none');
  // No violet in the canvas's first rows: the top of the arc, or its name, would be cut off.
  const EDGE = '(() => { const c = document.querySelector("#map"), d = c.getContext("2d").getImageData(0, 0, c.width, 3).data; for (let i = 0; i < d.length; i += 4) if (d[i + 3] > 60 && d[i + 2] - d[i + 1] > 70 && d[i] - d[i + 1] > 25) return false; return true; })()';
  // Without motion the arc is there as well, with its dots at rest.
  const VIOLET = '(() => { const c = document.querySelector("#map"), d = c.getContext("2d").getImageData(0, 0, c.width, c.height).data; let n = 0; for (let i = 0; i < d.length; i += 4) if (d[i + 3] && Math.abs(d[i] - 122) < 12 && Math.abs(d[i + 1] - 63) < 12 && Math.abs(d[i + 2] - 208) < 12) n++; return n; })()';
  p = await open(used, { still: true }); await p.until(TABS + ' === 4', 'a page without motion'); await onMap(p, 'without motion'); await sleep(300);
  const arc = await p.ev(VIOLET); check(arc > 150, 'the arc is drawn without motion: ' + arc); await sleep(700); check(await p.ev(VIOLET) === arc, 'and stands still'); await p.shot('wifi-still-map');
  p = await onZigbee(bad, 'one that saves nothing');
  await p.press('[data-a=relay]'); await p.until(ROWS + '.getAttribute("aria-checked") === "true" && !!document.querySelector(".alert")', 'a failure turns the switch back and says so'); await p.ev(SEE); await sleep(300); await p.shot('wifi-failed');
  await Promise.all([[390, false, 'zh-TW'], [390, true, 'ja'], [320, false, 'ja'], [320, true, 'en-US'], [1100, false, 'en-US'], [1100, true, 'zh-TW']].map(async ([w, dark, lang]) => {
    const q = await open(used, { w, dark, lang }), name = 'wifi-' + w + (dark ? '-dark-' : '-') + lang.slice(0, 2), fits = async at => check(await q.ev('document.documentElement.scrollWidth') <= w, name + at + ' scrolls sideways');
    await q.until(TABS + ' === 4', name + ': the page is there'); await q.tab('zigbee'); await q.ev(SEE); await sleep(350); await q.shot(name); await fits('');
    await onMap(q, name); check(await q.ev(KEY), name + ': the key names the path'); await sleep(2500); await q.shot(name + '-map'); await fits(' map');
    await q.press('.card [data-a=node][data-v="0"]'); await sleep(900); check(await q.ev(EDGE), name + ': the arc stays inside the picture'); await q.shot(name + '-picked');
    check(/Wi-Fi (path|路徑|経路)\s+2F <b>&amp; stairs\s+(In use|使用中)/.test(await q.ev(TEXT)), name + ': this device has it beside its links');
    await q.ev('document.querySelector(".key").scrollIntoView({ block: "start", behavior: "instant" })'); await q.shot(name + '-links'); await fits(' links');
    check(await q.ev('[...document.querySelectorAll(".facts")].every(f => f.scrollWidth <= f.clientWidth)'), name + ': what the rows say isn\'t cut off');
    await q.ev('document.querySelector("[data-a=node][aria-current]").scrollIntoView({ block: "center", behavior: "instant" })'); await q.shot(name + '-nodes');
    check(/2F <b>&amp; stairs\s+(Coordinator · |協調器、|コーディネーター、)NamiBridge32/.test(await q.ev(TEXT)) && !/0x0000/.test(await q.ev(TEXT)), name + ': the coordinator has its own name, and not the address they all have');
  }));
}
async function looks() {
  const url = await router('--update', '--auto', '0.1');
  for (const [w, dark, lang] of [[390, false, 'zh-TW'], [390, true, 'zh-TW'], [320, false, 'ja'], [320, true, 'en-US'], [1100, false, 'en-US'], [1100, true, 'zh-TW']]) {
    const p = await open(url, { w, dark, lang }), name = w + (dark ? '-dark-' : '-') + lang.slice(0, 2);
    await p.until(DOT, name + ': the dot is there'); await sleep(350); await p.shot('status-' + name);
    check(await p.ev('document.documentElement.scrollWidth') <= w, name + ' scrolls sideways');
    await p.tab('settings'); await sleep(350); check(await p.ev(ROW), name + ': Settings names it without scrolling'); await p.shot('settings-' + name);
    await p.ev('scrollTo({ top: 1e6, behavior: "instant" }), 0'); await sleep(200); await p.shot('settings-end-' + name);
    check(await p.ev('(() => { const b = [...document.querySelectorAll(".sup a")], end = document.querySelector(".tabbed").lastElementChild.getBoundingClientRect(); return b.length === 2 && b.every(x => /^https:/.test(x.href) && x.target === "_blank" && x.rel === "noreferrer" && x.offsetHeight === 52 && x.scrollWidth <= x.clientWidth) && end.bottom <= document.querySelector(".tabs").getBoundingClientRect().top; })()'), name + ': Settings ends with the two ways to support the project, each on a line');
    await p.tab('zigbee'); await p.press('[data-a=map]'); await sleep(2500); await p.shot('map-' + name);
    await p.ev('scrollTo({ top: 1e6, behavior: "instant" }), 0'); await sleep(200); await p.shot('map-end-' + name);
    check(await p.ev('(() => { const last = document.querySelector(".tabbed").lastElementChild.getBoundingClientRect(); return last.bottom <= document.querySelector(".tabs").getBoundingClientRect().top; })()'), name + ': the end of the map clears the tabs');
    await p.press('[data-a=back]'); await p.press('[data-a=names]'); await sleep(350); await p.shot('names-' + name);
    await p.tab('status'); await p.press('[data-a=info]'); await sleep(350); await p.shot('info-' + name);
  }
}

try {
  await Promise.all([found(), own(), withdrawn(), failing(), old(), wifi(), looks()]);
  check(!errors.length, 'errors: ' + errors.join('\n'));
} finally {
  mocks.forEach(m => m.kill()); ws.close(); chrome.kill(); await sleep(300); rmSync(tmp, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
}
console.log(good + ' checks passed' + (bad ? ', ' + bad + ' failed' : ''));
process.exit(bad ? 1 : 0);
