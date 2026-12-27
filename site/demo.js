// SPDX-License-Identifier: GPL-3.0-or-later
// The demo: the router's own page against a router made up in the browser.
// tools/build_site.py loads this ahead of the page's script. It answers every
// request itself, like tools/mock_server.py, so nothing leaves the browser.
(() => {
  const want = (/[?&]l=([\w-]+)/.exec(location.search) || [])[1], all = window.ZR_DEMO.langs;
  const words = all[want] || all[Object.keys(all)[0]], VERSION = window.ZR_DEMO.version;
  const now = () => Date.now() / 1000, t0 = now() - 97000;

  // The same mesh every time: a place for each node, and links to its nearest.
  let seed = 7;
  const rnd = () => { seed = (seed * 1103515245 + 12345) % 2147483648; return seed / 2147483648; };
  const eui = () => Array.from({ length: 16 }, () => Math.floor(rnd() * 16).toString(16)).join('');
  const nodes = [[0x3A7C, 1, 2, eui()], [0, 0, 2, eui()]], at = [[0, 0, 0], [2.2, .4, .5]], links = [[1, 0, 204], [0, 1, 187]];
  while (nodes.length < 24) { nodes.push([1 + Math.floor(rnd() * 0xFFE0), rnd() < .45 ? 2 : 1, 2, eui()]); at.push([0, 0, 0].map(() => rnd() * 6 - 3)); }
  at.forEach((p, i) => {
    const near = at.map((q, j) => [Math.hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]), j]).filter(x => x[1] !== i && i + x[1] !== 1).sort((a, b) => a[0] - b[0]);
    for (const [d, j] of near.slice(0, nodes[i][1] === 2 ? 1 : 4)) {
      const q = Math.round(Math.max(8, Math.min(255, 300 - d * 75 + rnd() * 50 - 25)));
      links.push([j, i, q]);
      if (nodes[i][1] !== 2 && nodes[j][1] !== 2) links.push([i, j, Math.max(8, Math.min(255, q + Math.round(rnd() * 60 - 30)))]);
    }
  });
  const named = i => { const n = words.names[i % words.names.length]; return [nodes[i + 2][0], n && i >= words.names.length ? n + ' 2' : n, '']; };

  const D = { state: 'online', error: '', until: 0, then: null, interval: 300, lang: want || '', host: '', bridge: false, only: true, channel: 'stable',
    ok: 318, failed: 1, last: now() - 130, ping: 0, pingAt: 0, mapAt: 0, scanAt: 0, searchAt: 0, checkAt: 0, checked: 0, gone: 0, started: t0, ssid: words.net,
    names: { rev: 0, host: '' }, kept: [], asking: null };
  const go = (state, s, then) => { D.state = state; D.until = now() + s; D.then = then; };
  const end = (state, error) => { D.state = state; D.error = error || ''; };
  const log = [[8.1, 'boot', 'ZigRouter ' + VERSION], [8.1, 'boot', 'settings loaded'], [9.3, 'ezsp', 'EmberZNet 9.1.2.0, EZSP version 19'], [9.4, 'zigbee', 'on the network, channel 15, 20 dBm'], [12.1, 'wifi', 'connected, 192.0.2.30']];
  const say = (who, what) => { log.push([now() - D.started, who, what]); };

  function tick() {
    while (D.then && now() >= D.until) { const f = D.then; D.then = null; f(); }
    if (D.checkAt && now() - D.checkAt > 1.5) { D.checkAt = 0; D.checked = now(); say('ota', 'up to date'); }
    const a = D.asking, n = D.names;
    if (!a || now() < a.until) return;
    D.asking = null;
    if (a.node) { D.kept = D.kept.filter(d => d[0] !== a.node); const i = nodes.findIndex(x => x[0] === a.node); if (i > 1) D.kept.push(named(i - 2)); }
    else { D.kept = nodes.slice(2).map((_, i) => named(i)); n.at = now(); n.host = a.host; n.locked = n.other = false; }
    n.rev++; n.count = D.kept.length; n.named = D.kept.filter(d => d[1]).length;
  }

  function status() {
    const z = { state: D.state, error: D.error, stack: D.state === 'starting' || D.state === 'off' ? '' : '9.1.2.0', ezsp: 19, eui64: nodes[0][3],
      search_left: D.state === 'scanning' ? Math.max(0, Math.ceil(D.searchAt + 30 - now())) : 30 };
    if (D.state === 'online') {
      Object.assign(z, { node: nodes[0][0], pan: 0x1A62, channel: 15, power: 20, neighbors: 9, children: 3, next_hop: { node: 0, lqi: 204, rssi: -58 },
        reports: { ok: D.ok, failed: D.failed, last_ago: Math.floor(now() - D.last) } });
      if (D.ping) { const k = Math.min(4, Math.floor((now() - D.pingAt) / .55) + 1); z.ping = { id: D.ping, running: now() - D.pingAt < 2.2, node: 0, sent: k, of: 4, ok: k, min: 18, avg: 27, max: 41, lqi: 204, rssi: -58 }; }
    }
    const n = Object.assign({}, D.names, { state: D.asking ? 'reading' : 'idle' });
    if (n.host) n.age = Math.floor(now() - n.at);
    delete n.at;
    const u = { state: D.checkAt ? 'checking' : 'idle', error: '', host: 'api.github.com', channel: D.channel };
    if (D.checked) u.checked_ago = Math.floor(now() - D.checked);
    return { id: '7C2E', version: VERSION, build: 'demo', official: true, signed_only: D.only, core: '3.1.2', sdk: '2.2.2', chip: 'ESP8266EX', cpu_mhz: 160, flash: 2097152,
      heap: 33000, heap_max_block: 32000, uptime: Math.floor(now() - D.started), reset_reason: 'Power On', lang: D.lang, report_interval: D.interval, migrated: '',
      wifi: { connected: true, ssid: D.ssid, rssi: -57, channel: 6, ip: '192.0.2.30', gateway: '192.0.2.1', mac: '02:00:00:00:00:01', hostname: D.host || 'zigrouter-7c2e', hotspot: false, hotspot_ssid: D.host || 'ZigRouter-7C2E', error: '', via: 'home' },
      efr32: { mode: 'running', rx_bytes: 0, tx_bytes: 0, bridge: { on: D.bridge, port: D.bridge ? 8888 : 0, client: '' } }, zigbee: z, update: u, names: n };
  }
  function map() {
    if (!D.mapAt) return { state: 'idle', age: 0, nodes: [], links: [] };
    const age = now() - D.mapAt, shown = Math.min(nodes.length, 4 + Math.floor(age * 4)), run = shown < nodes.length;
    return { state: run ? 'running' : 'done', age: run ? 0 : Math.floor(age - 5), nodes: nodes.slice(0, shown).map((n, i) => [n[0], n[1], run && i > shown / 2 && n[1] < 2 ? 1 : n[2], n[3]]),
      links: links.filter(l => l[0] < shown && l[1] < shown) };
  }
  function restart() { D.gone = now() + 5; D.started = now() - 3; log.length = 0; say('boot', 'ZigRouter ' + VERSION); }

  function post(path, b) {
    const a = b.action;
    if (path === '/api/settings') {
      if ('report_interval' in b) D.interval = b.report_interval;
      if ('lang' in b) D.lang = b.lang;
      if ('hostname' in b) D.host = b.hostname;
      if ('signed_only' in b) D.only = b.signed_only;
      if ('channel' in b) { D.channel = b.channel; D.checked = 0; D.checkAt = now(); }
    } else if (path === '/api/update') D.checkAt = now();
    else if (path === '/api/wifi') D.ssid = b.ssid;
    else if (path === '/api/restart' || path === '/api/factory-reset') restart();
    else if (path === '/api/efr32' && a === 'reset') { const was = D.state; go('starting', 1.2, () => end(was)); }
    else if (path === '/api/efr32') { D.bridge = a === 'bridge_on'; if (D.bridge) end('off'); else go('starting', 1.2, () => end('online')); }
    else if (path === '/api/zigbee' && a === 'join') { D.searchAt = now(); D.error = ''; go('scanning', 5, () => go('joining', 2, () => { end('online'); say('zigbee', 'joined, channel 15'); })); }
    else if (path === '/api/zigbee' && a === 'leave') { D.mapAt = 0; go('leaving', 1.5, () => end('no_network')); }
    else if (path === '/api/zigbee' && a === 'ping') { D.ping++; D.pingAt = now(); }
    else if (path === '/api/zigbee' && a === 'report') go(D.state, 1.5, () => { D.ok++; D.last = now(); say('zigbee', 'report acknowledged'); });
    else if (path === '/api/names' && a === 'forget') { D.names = { rev: D.names.rev + 1, host: '' }; D.kept = []; }
    else if (path === '/api/names') D.asking = { host: b.host || D.names.host, node: b.node, until: now() + 1.2 };
    else if (path === '/api/map') D.mapAt = now();
    return { ok: true };
  }

  const answer = (x, text) => new Response(text ? x : JSON.stringify(x), { status: 200, headers: { 'Content-Type': text ? 'text/plain; charset=utf-8' : 'application/json' } });
  window.fetch = async (url, o) => {
    await new Promise(r => setTimeout(r, 60 + Math.random() * 90));
    if (now() < D.gone) { await new Promise(r => setTimeout(r, 400)); throw new TypeError('restarting'); }
    tick();
    const path = String(url).split('?')[0];
    if (o && o.method === 'POST') return answer(post(path, JSON.parse(o.body || '{}')));
    if (path === '/api/status') return answer(status());
    if (path === '/api/map') return answer(map());
    if (path === '/api/names') return answer({ rev: D.names.rev, names: D.kept });
    if (path === '/api/log') return answer(log.map(l => l[0].toFixed(3).padStart(9) + ' ' + l[1].padEnd(6) + ' ' + l[2] + '\n').join(''), true);
    if (path === '/api/wifi/scan') {
      D.scanAt = D.scanAt || now();
      if (now() - D.scanAt < 1.5) return answer({ scanning: true });
      D.scanAt = 0;
      return answer({ scanning: false, networks: [{ ssid: words.net, rssi: -48, secure: true }, { ssid: 'Garden', rssi: -66, secure: true }, { ssid: 'Guest', rssi: -71, secure: false }] });
    }
    return new Response('{}', { status: 404 });
  };
  // Nothing is uploaded, and no other page opens, from here.
  window.XMLHttpRequest = class { constructor() { this.upload = {}; } open() {} setRequestHeader() {} abort() {} send() { setTimeout(() => this.onerror && this.onerror(new Event('error')), 300); } };
  window.open = () => null;
  document.addEventListener('click', e => { const a = e.target.closest && e.target.closest('a[href]'); if (a) e.preventDefault(); }, true);
})();
