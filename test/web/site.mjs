// SPDX-License-Identifier: GPL-3.0-or-later
// The website in a headless Chrome: the house, the languages, the question
// about analytics, and every screen of the demo, whose router is made up in the
// browser. The site's own name leads to this computer here and no other name
// anywhere, so nothing is ever sent to Google.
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
const PORT = server.address().port, HERE = 'http://127.0.0.1:' + PORT + '/', SITE = 'http://zigrouter.ctsite.cc:' + PORT + '/';

const tmp = mkdtempSync(join(tmpdir(), 'zigrouter-site-'));
const chrome = spawn(CHROME, ['--headless=new', '--remote-debugging-port=0', '--user-data-dir=' + tmp, '--no-first-run', '--hide-scrollbars', '--host-resolver-rules=MAP zigrouter.ctsite.cc 127.0.0.1,MAP * ~NOTFOUND,EXCLUDE 127.0.0.1', ...(process.env.CI ? ['--no-sandbox'] : []), 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const socket = await new Promise((r, no) => { let b = ''; chrome.stderr.on('data', d => { b += d; const m = /ws:\/\/\S+/.exec(b); if (m) r(m[0]); }); chrome.on('exit', () => no(new Error('Chrome ended: ' + b))); });
const ws = new WebSocket(socket); await new Promise(r => { ws.onopen = r; });
const STARS = 'https://api.github.com/repos/ctsite/ZigRouter';  // the one request elsewhere without a yes; it fails here
let id = 0; const wait = new Map(), errors = [], outside = [];
ws.onmessage = e => {
  const m = JSON.parse(e.data), p = m.params;
  if (m.id) { const [a, b] = wait.get(m.id); wait.delete(m.id); if (m.error) b(new Error(m.error.message)); else a(m.result); }
  else if (m.method === 'Runtime.exceptionThrown') errors.push(p.exceptionDetails.exception?.description || p.exceptionDetails.text);
  else if (m.method === 'Network.requestWillBeSent' && !p.request.url.startsWith(HERE) && !p.request.url.startsWith(SITE) && !p.request.url.startsWith('data:') && p.request.url !== STARS) outside.push(p.request.url);
};
// Chrome doesn't always answer. Scrolling is one case: it returns a promise
// there, which a page in the background never keeps, so nothing waits for it.
const send = (method, params = {}, sessionId) => new Promise((a, b) => {
  const late = setTimeout(() => b(new Error('no answer from Chrome to ' + method + ' ' + JSON.stringify(params).slice(0, 200))), 20000);
  wait.set(++id, [x => { clearTimeout(late); a(x); }, x => { clearTimeout(late); b(x); }]); ws.send(JSON.stringify({ id, method, params, sessionId }));
});
const contexts = [];
const closeAll = () => Promise.all(contexts.splice(0).map(browserContextId => send('Target.disposeBrowserContext', { browserContextId })));
async function open(path, { w = 1280, h = 900, lang = 'en-US', dark = false, at = HERE } = {}) {
  const { browserContextId } = await send('Target.createBrowserContext'); contexts.push(browserContextId);
  const { targetId } = await send('Target.createTarget', { url: 'about:blank', browserContextId });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true }), c = (m, p) => send(m, p, sessionId);
  for (const d of ['Page', 'Runtime', 'Network']) await c(d + '.enable');
  await c('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: w < 600 });
  await c('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: dark ? 'dark' : 'light' }] });
  const { userAgent } = await send('Browser.getVersion');
  await c('Emulation.setUserAgentOverride', { userAgent, acceptLanguage: lang });
  await c('Page.navigate', { url: at + path });
  const ev = async x => { const r = await c('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); if (r.exceptionDetails) throw new Error(x + ': ' + (r.exceptionDetails.exception?.description || r.exceptionDetails.text)); return r.result.value; };
  const until = async (x, what, s = 12) => { const end = Date.now() + s * 1000; for (;;) { let ok = false; try { ok = await ev(x); } catch { /* the page is loading */ } if (ok) { check(true, what); return true; } if (Date.now() > end) { check(false, what); return false; } await sleep(100); } };
  const shot = async name => { if (SHOTS) writeFileSync(join(SHOTS, name + '.png'), Buffer.from((await c('Page.captureScreenshot', { format: 'png' })).data, 'base64')); };
  return { ev, until, shot, go: url => c('Page.navigate', { url }), press: s => ev('document.querySelector(' + JSON.stringify(s) + ').click()') };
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
async function stars() {
  const p = await open('', { w: 1280 }); await p.until('document.readyState === "complete"', 'the page loads'); await sleep(300);
  check(await p.ev('[...document.querySelectorAll(".gh [data-gh-stars], .gh [data-gh-forks]")].every(x => x.hidden)'), 'no counts without an answer');
  for (const [facts, says] of [[{ stars: 0, forks: 0 }, ''], [{ stars: 7, forks: 0 }, '7'], [{ stars: 1234, forks: 12 }, '1.2k 12']]) {
    await p.ev('sessionStorage.setItem("zigrouter-gh", ' + JSON.stringify(JSON.stringify(facts)) + ')'); await p.go(HERE + 'zh-TW/'); await sleep(700);
    const got = await p.ev('[...document.querySelectorAll(".gh .gh-fact[data-gh-stars], .gh .gh-fact[data-gh-forks]")].filter(x => !x.hidden).map(x => x.innerText.trim()).join(" ")');
    check(got === says, 'the counts say "' + got + '" for ' + JSON.stringify(facts));
  }
  await p.shot('header-1280'); await p.ev('document.querySelector("#support").scrollIntoView({ block: "end", behavior: "instant" }), 0'); await sleep(200); await p.shot('support-1280');
  for (const [path, w, dark] of [['zh-TW/', 390, true], ['ja/', 320, false], ['', 820, false]]) {
    const q = await open(path, { w, dark }); await q.until('document.readyState === "complete"', path + ' loads'); await sleep(2200);
    const at = await q.ev('(() => { const g = document.querySelector(".gh").getBoundingClientRect(), n = document.querySelector(".top .name").getBoundingClientRect(); return [Math.abs(g.top + g.height / 2 - n.top - n.height / 2), innerWidth - g.right, g.width, g.height].map(Math.round); })()');
    check(at[0] <= 2 && at[1] <= 30 && at[2] >= 44 && at[3] >= 44, path + ' at ' + w + ': the repository is at the right of the first line: ' + at);
    await q.shot('header-' + w); for (const s of ['#fit', '#support']) { await q.ev('document.querySelector("' + s + '").scrollIntoView({ block: "center", behavior: "instant" }), 0'); await sleep(200); await q.shot(s.slice(1) + '-' + w); }
  }
}
// The way over Wi-Fi: its drawing and what it takes, in every language and width.
async function wayRound() {
  for (const [dir, w, dark] of [['', 1280, false], ['zh-TW/', 1280, true], ['ja/', 820, false], ['zh-TW/', 390, false], ['', 390, true], ['ja/', 320, false]]) {
    const p = await open(dir, { w, dark, h: w < 600 ? 1500 : 900 }); await p.until('document.readyState === "complete"', dir + ' loads');
    const at = await p.ev('(() => { const s = document.querySelector("#path"), d = s.querySelector("svg").getBoundingClientRect(); return { wide: d.width, right: d.right, all: s.scrollWidth, text: s.innerText, to: s.querySelector(".needs a")?.href || "", label: s.querySelector("svg").getAttribute("aria-label") }; })()');
    check(at.wide >= Math.min(w - 40, 480) && at.right <= w && at.all <= w, dir + ' at ' + w + ': the drawing fits: ' + JSON.stringify([at.wide, at.right, at.all]));
    check(/0\.8\.0/.test(at.text) && at.to.startsWith('https://namibridge32.ctsite.cc/') && at.label.length > 30 && !/[{}]/.test(at.text), dir + ' says what it takes');
    await p.ev('document.querySelector("#path").scrollIntoView({ block: "start", behavior: "instant" }), 0'); await sleep(250); await p.shot('path-' + (dir.slice(0, 2) || 'en') + '-' + w + (dark ? '-dark' : ''));
  }
}
async function family() {
  const NAMI = 'https://namibridge32.ctsite.cc/', KAZE = 'https://kazebridge32.ctsite.cc/';
  for (const [path, dir, nami] of [['', '', ''], ['zh-TW/', 'zh-TW/', 'zh-TW/'], ['ja/', 'ja/', '']]) for (const [w, dark] of [[320, true], [390, false], [800, true], [1280, false]]) {
    const p = await open(path, { w, dark, lang: 'en' }); await p.until('document.readyState === "complete"', path + ' loads');
    const got = await p.ev('[...document.querySelectorAll("#family a")].map(a => a.href).join(" ")');
    check(got === KAZE + dir + ' ' + NAMI + nami, path + ' leads to the other projects: ' + got);
    check(await p.ev('[...document.querySelectorAll("main > section")].slice(-2).map(s => s.id).join()') === 'family,support', path + ': they come after everything else, before the support');
    await p.ev('document.querySelector("#family").scrollIntoView({ block: "start", behavior: "instant" }), 0');
    await p.until('[...document.querySelectorAll("#family img")].every(i => i.complete && i.naturalWidth)', path + ' at ' + w + ' has both marks');
    check(await p.ev('[...document.querySelectorAll("#family a")].every(a => a.getBoundingClientRect().height >= 44)'), path + ' at ' + w + ': both links can be tapped');
    await p.shot('family-' + (dir.slice(0, 2) || 'en') + '-' + w);
  }
}
async function analytics() {
  const asks = 'document.querySelector(".consent")', cookies = 'document.cookie.split("; ").filter(x => x.startsWith("_ga")).length', loads = 'document.querySelectorAll("script[src*=googletagmanager]").length';
  const sent = '(window.dataLayer || []).map(a => Array.from(a)).filter(a => a[0] === "event").map(a => a[1] + ":" + Object.entries(a[2]).filter(x => !["site_lang", "page_type"].includes(x[0])).map(x => x[1]).join()).join(" ")';
  // Not the site's own address: no question, and no button for it.
  const other = await open(''); await other.until('document.readyState === "complete"', 'a copy loads'); await sleep(300);
  check(!await other.ev(asks) && await other.ev('document.querySelector("footer [data-consent-reset]").hidden'), 'a copy of the site asks nothing');
  // No: nothing is loaded, and the question stays away.
  const no = await open('', { at: SITE, w: 390 });
  await no.until(asks, 'the site asks'); check(!await no.ev(loads) && !await no.ev('"zrTrack" in window'), 'nothing before an answer'); await no.shot('ask-en-390');
  const wide = await no.ev('[...document.querySelectorAll(".consent button")].map(b => Math.round(b.getBoundingClientRect().width)).join()');
  const room = await no.ev('(() => { const b = document.querySelector(".consent"), o = b.getBoundingClientRect(), p = b.querySelector("p").getBoundingClientRect(); return [p.left - o.left, p.top - o.top, o.height].map(Math.round); })()');
  check(room[0] === 20 && room[1] <= 20 && room[2] < 210, 'the question has its margins: ' + room);
  check(new Set(wide.split(',')).size === 1, 'both answers are as large: ' + wide);
  await no.ev('scrollTo({ top: 1e6, behavior: "instant" }), 0'); await sleep(900);
  check(await no.ev('document.querySelector("footer .in").getBoundingClientRect().bottom <= document.querySelector(".consent").getBoundingClientRect().top + 1'), 'the footer can be read above the question');
  await no.press('[data-consent=denied]'); check(!await no.ev(asks) && !await no.ev(loads), 'Decline loads nothing');
  await no.go(SITE + 'privacy/'); await no.until('document.querySelector(".doc") && document.readyState === "complete"', 'the privacy page loads'); await sleep(300);
  check(!await no.ev(asks), 'and the question stays away'); check(!outside.length, 'requests elsewhere before a yes: ' + outside.join(' '));
  // Yes: what is counted, and a changed mind.
  const yes = await open('', { at: SITE, dark: true });
  await yes.until(asks, 'the site asks again elsewhere'); await yes.shot('ask-en-dark'); await yes.press('[data-consent=granted]');
  check(!await yes.ev(asks) && await yes.ev(loads) === 1, 'Allow loads it');
  await yes.ev('document.addEventListener("click", e => { if (e.target.closest("a")) e.preventDefault(); })');
  for (const s of ['.go a[href$="install/"]', '#install .plain', 'footer a[href$=issues]', '#fit .no a', '.gh', '#support .b', '.pay', '#family li:first-child a', '[data-lang=ja]', '[data-lang=en]', '.top .name']) await yes.press(s);
  await yes.until('document.querySelector("#demo").scrollIntoView({ behavior: "instant" }), document.querySelector("#demo").contentDocument.querySelector("[data-v=zigbee]")', 'the demo is there');
  await yes.ev('[1, 2].forEach(() => document.querySelector("#demo").contentWindow.dispatchEvent(new PointerEvent("pointerdown")))');
  const got = await yes.ev(sent); check(got === 'page_view: link_click:install link_click:releases link_click:issues link_click:namibridge link_click:github link_click:boba link_click:paypal link_click:kazebridge lang_switch:ja demo_use:', 'events: ' + got);
  const set = await yes.ev('JSON.stringify(window.dataLayer.map(a => Array.from(a)).filter(a => a[0] === "consent" || a[0] === "set"))');
  check(/"ad_storage":"denied"/.test(set) && /"cookie_domain":"zigrouter.ctsite.cc"/.test(set) && /"allow_google_signals":false/.test(set) && /"send_page_view":false/.test(set), 'set up as told: ' + set);
  check(await yes.ev('window.dataLayer.map(a => Array.from(a)).filter(a => a[0] === "event").every(a => a[2].site_lang === "en" && a[2].page_type === "home")'), 'every event says the language and the kind of page');
  await yes.ev('document.cookie = "_ga=1; path=/; domain=zigrouter.ctsite.cc"'); check(await yes.ev(cookies) === 1, 'a cookie to remove');
  await yes.press('footer [data-consent-reset]');
  check(await yes.ev(asks + ' !== null') && !await yes.ev(cookies) && !await yes.ev('"zrTrack" in window'), 'Analytics settings stops it, removes its cookies and asks again');
  await yes.press('[data-consent=denied]'); check(await yes.ev('localStorage.getItem("zigrouter-analytics")') === 'denied', 'the new answer is kept');
  check(outside.length && outside.every(u => u.startsWith('https://www.googletagmanager.com/gtag/js?id=G-')), 'only the one script from elsewhere: ' + outside.join(' ')); outside.length = 0;
  for (const [path, w, dark] of [['zh-TW/privacy/', 390, false], ['ja/privacy/', 320, true], ['privacy/', 1280, false]]) {
    const p = await open(path, { at: SITE, w, dark }); await p.until(asks, path + ' asks'); await p.press('[data-consent=denied]');
    check(await p.ev('document.documentElement.scrollWidth') <= w, path + ' at ' + w + ' scrolls sideways');
    check(await p.ev('document.querySelector(".doc h1").getBoundingClientRect().top - document.querySelector(".top").getBoundingClientRect().bottom') >= 40, path + ' starts clear of the header');
    check(!/[{}*`]/.test(await p.ev('document.querySelector(".doc").innerText')), path + ' has no marks left'); await p.shot('privacy-' + path.replace(/\W/g, '') + w);
    await p.press('.doc [data-consent-reset]'); check(await p.ev(asks + ' !== null'), path + ' asks again from its own button'); await p.shot('privacy-ask-' + path.replace(/\W/g, '') + w);
    await p.press('.top .name'); await p.until('document.querySelector(".place")', path + ' leads home');
    check(await p.ev('location.pathname') === '/' + path.replace('privacy/', ''), path + ' leads to its own language');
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
  await closeAll();
  await Promise.all([stars(), analytics()]);
  await closeAll();
  await wayRound();
  await family();
  check(!errors.length, 'errors: ' + errors.join('\n'));
  check(!outside.length, 'requests elsewhere: ' + outside.join(' '));
} finally {
  ws.close(); chrome.kill(); server.close(); await sleep(300); rmSync(tmp, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
}
console.log(good + ' checks passed' + (bad ? ', ' + bad + ' failed' : ''));
process.exit(bad ? 1 : 0);
