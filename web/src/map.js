// SPDX-License-Identifier: GPL-3.0-or-later
// The network map: a force-directed layout in three dimensions, drawn on a
// canvas with its own projection. Dragging turns it, pinching zooms, and
// tapping a node picks it. The page keeps the data and the picked node.
const map3d = (() => {
  let cv = null, g = null, W0 = 0, H0 = 0, dpr = 1, raf = 0, last = 0;
  let nodes = [], links = [], byAddr = new Map(), hop = null, onPick = null, names = i => '';
  let heat = 0, yaw = .6, pitch = .42, zoom = 1, fit = 1, spin = true, vx = 0, vy = 0, hover = -1, picked = -1;
  let C = {}, quiet = false, air = '';
  // Where the camera looks, how close, and the floor's height.
  let eye = { x: 0, y: 0, z: 0 }, close = 1, floor = 1, mid = eye;
  const pts = new Map();
  let pinch = 0, moved = 0;

  const rgb = h => [1, 3, 5].map(i => parseInt(h.slice(i, i + 2), 16));
  const mix = (a, b, k) => { const x = rgb(a), y = rgb(b); return 'rgb(' + x.map((v, i) => Math.round(v + (y[i] - v) * k)).join() + ')'; };
  function colors() {
    const s = getComputedStyle(document.documentElement), v = n => s.getPropertyValue('--' + n).trim();
    C = { card: v('m-card'), ink: v('m-ink'), sub: v('m-sub'), line: v('m-line'), coord: v('m-coord'), self: v('m-self'), node: v('m-node'), wifi: v('m-wifi'), l: [v('m-l0'), v('m-l1'), v('m-l2'), v('m-l3'), v('m-l4')] };
  }
  // 0 unknown, then weak, fair, good, strong.
  const tier = q => !q ? 0 : q < 60 ? 1 : q < 120 ? 2 : q < 180 ? 3 : 4;

  // The same mesh starts from the same place every time.
  function start(addr, k) { const x = Math.sin(addr * 12.9898 + k * 78.233) * 43758.5453; return x - Math.floor(x) - .5; }

  function data(m, next) {
    const old = byAddr;
    byAddr = new Map();
    nodes = m.nodes.map((n, i) => {
      const was = old.get(n[0]);
      const o = was || { x: 0, y: 0, z: 0, u: 0, v: 0, w: 0, born: performance.now(), fresh: true };
      o.addr = n[0]; o.type = n[1]; o.ask = n[2]; o.i = i; o.deg = 0;
      byAddr.set(n[0], o);
      return o;
    });
    const pair = new Map();
    for (const l of m.links) {
      const a = Math.min(l[0], l[1]), b = Math.max(l[0], l[1]), key = a * 256 + b;
      let p = pair.get(key);
      if (!p) { p = { a: nodes[a], b: nodes[b], ab: 0, ba: 0 }; pair.set(key, p); p.a.deg++; p.b.deg++; }
      if (l[0] === a) p.ab = l[2]; else p.ba = l[2];
    }
    links = Array.from(pair.values());
    // A link is as good as its worse direction.
    for (const l of links) { l.q = l.ab && l.ba ? Math.min(l.ab, l.ba) : l.ab || l.ba; l.t = tier(l.q); }
    let added = 0;
    for (const n of nodes) {
      if (!n.fresh) continue;
      n.fresh = false; added++;
      const l = links.find(e => (e.a === n && !e.b.fresh) || (e.b === n && !e.a.fresh)), from = l ? (l.a === n ? l.b : l.a) : { x: 0, y: 0, z: 0 };
      n.x = from.x + start(n.addr, 1) * 1.6; n.y = from.y + start(n.addr, 2) * 1.6; n.z = from.z + start(n.addr, 3) * 1.6;
    }
    hop = next == null ? null : links.find(l => (l.a.i === 0 && l.b.addr === next) || (l.b.i === 0 && l.a.addr === next)) || null;
    if (added || !heat) heat = Math.max(heat, added ? 1 : .15);
    if (quiet) { while (heat > .01) step(); refit(1); }
    draw(performance.now());
  }

  function step() {
    const n = nodes.length;
    for (let i = 0; i < n; i++) {
      const a = nodes[i];
      for (let j = i + 1; j < n; j++) {
        const b = nodes[j];
        let dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        const d2 = dx * dx + dy * dy + dz * dz + .02, f = .1 / d2;
        dx *= f; dy *= f; dz *= f;
        a.u += dx; a.v += dy; a.w += dz; b.u -= dx; b.v -= dy; b.w -= dz;
      }
      const pull = i ? .012 : .06;  // this device stays near the middle
      a.u -= a.x * pull; a.v -= a.y * pull * 2.4; a.w -= a.z * pull;
    }
    for (const l of links) {
      // Weak links are drawn longer.
      const want = 1.75 - .2 * (l.t || 2), a = l.a, b = l.b;
      const dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z, d = Math.sqrt(dx * dx + dy * dy + dz * dz) + .001;
      const f = (d - want) / d * .16 / Math.sqrt(Math.max(1, Math.min(a.deg, b.deg)));
      a.u += dx * f; a.v += dy * f; a.w += dz * f; b.u -= dx * f; b.v -= dy * f; b.w -= dz * f;
    }
    for (const a of nodes) {
      const s = Math.sqrt(a.u * a.u + a.v * a.v + a.w * a.w), k = heat * Math.min(1, .5 / (s + 1e-6));
      a.x += a.u * k; a.y += a.v * k; a.z += a.w * k;
      a.u *= .55; a.v *= .55; a.w *= .55;
    }
    heat *= .982;
    if (heat < .01) heat = 0;
  }
  function refit(k) {
    const n = nodes.length || 1, c = { x: 0, y: 0, z: 0 };
    for (const a of nodes) { c.x += a.x / n; c.y += a.y / n; c.z += a.z / n; }
    let r = 1.1, low = .4;
    for (const a of nodes) { r = Math.max(r, Math.hypot(a.x - c.x, a.z - c.z), Math.abs(a.y - c.y) * 1.3); low = Math.max(low, a.y - c.y); }
    const p = nodes[picked] || c;
    fit += (r - fit) * k;
    floor += (c.y + low + r * .16 - floor) * k;
    close += ((nodes[picked] ? 1.5 : 1) - close) * k;
    for (const q of ['x', 'y', 'z']) eye[q] += (p[q] - eye[q]) * k;
    mid = c;
  }

  function project(x, y, z) {
    x -= eye.x; y -= eye.y; z -= eye.z;
    const cy = Math.cos(yaw), sy = Math.sin(yaw), cp = Math.cos(pitch), sp = Math.sin(pitch);
    const X = x * cy + z * sy, Z = z * cy - x * sy, Y = y * cp - Z * sp, D = Z * cp + y * sp;
    const cam = fit * 3.4, k = cam / Math.max(cam * .25, cam + D), s = Math.min(W0, H0 * 1.25) * .46 / fit * zoom * close;
    return { x: W0 / 2 + X * s * k, y: H0 * .41 + Y * s * k, k: k, d: D / fit };
  }
  const fog = d => Math.max(.3, Math.min(1, .72 - d * .42));

  function size(n) { return (n.type === 0 ? 11 : n.i === 0 ? 10 : n.type === 2 ? 4.5 : 7) * Math.min(1.25, Math.max(.75, 9 / Math.sqrt(nodes.length + 30))); }

  function draw(now) {
    if (!g || !W0) return;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.clearRect(0, 0, W0, H0);
    if (!nodes.length) return;
    const focus = picked >= 0 && nodes[picked] ? nodes[picked] : hover >= 0 ? nodes[hover] : null;
    const near = new Set();
    if (focus) { near.add(focus); for (const l of links) if (l.a === focus) near.add(l.b); else if (l.b === focus) near.add(l.a); }

    // The floor: rings and soft shadows give the depth something to stand on.
    g.lineWidth = 1; g.strokeStyle = C.line;
    for (const r of [.4, .75, 1.1]) {
      g.beginPath();
      for (let i = 0; i <= 64; i++) {
        const a = i / 64 * Math.PI * 2, p = project(mid.x + Math.cos(a) * r * fit, floor, mid.z + Math.sin(a) * r * fit);
        if (i) g.lineTo(p.x, p.y); else g.moveTo(p.x, p.y);
      }
      g.stroke();
    }
    const flat = Math.max(.12, Math.sin(Math.abs(pitch)));
    g.fillStyle = C.ink;
    for (const n of nodes) {
      const p = project(n.x, floor, n.z), r = size(n) * p.k;
      g.globalAlpha = .07;
      g.beginPath(); g.ellipse(p.x, p.y, r * 1.3, r * 1.3 * flat, 0, 0, 7); g.fill();
    }
    g.globalAlpha = 1;

    for (const n of nodes) { n.p = project(n.x, n.y, n.z); n.r = size(n) * n.p.k * Math.sqrt(zoom * close) * Math.min(1, (now - n.born) / 450 + (quiet ? 1 : .05)); }
    const list = links.map(l => ({ l: l, d: (l.a.p.d + l.b.p.d) / 2 + .02 })).concat(nodes.map(n => ({ n: n, d: n.p.d }))), way = arc();
    if (way) list.push({ way: way, d: (way.a.p.d + way.b.p.d) / 2 + .01 });
    list.sort((a, b) => b.d - a.d);
    for (const it of list) if (it.l) drawLink(it.l, focus, now); else if (it.n) drawNode(it.n, focus, near, now); else drawArc(way, focus, now);
    labels(focus, near, way);
  }

  // The Wi-Fi path between this device and the coordinator leaves the mesh and
  // runs above it, so it can't be taken for one of its links.
  function arc() {
    const a = nodes[0], b = nodes.find(n => n.i && n.type === 0);
    if (!air || !b) return null;
    // As high on the screen whatever the zoom, or its top would leave the picture.
    const up = (.5 * fit + .2 * Math.hypot(b.x - a.x, b.y - a.y, b.z - a.z)) / (close * Math.max(1, zoom)), p = [];
    for (let i = 0; i <= 40; i++) {
      const f = i / 40, q = project(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f - up * 4 * f * (1 - f), a.z + (b.z - a.z) * f);
      if ([a, b].every(n => Math.hypot(q.x - n.p.x, q.y - n.p.y) > n.r + 2)) p.push(q);
    }
    return p.length > 2 ? { a: a, b: b, p: p } : null;
  }
  function drawArc(w, focus, now) {
    const on = !focus || w.a === focus || w.b === focus, k = (w.a.p.k + w.b.p.k) / 2;
    g.globalAlpha = on ? 1 : .2;
    g.strokeStyle = air === 'lost' ? C.l[0] : C.wifi;
    g.lineWidth = (on && focus ? 2.8 : 2.2) * k;
    g.lineCap = 'round';
    g.setLineDash(air === 'lost' ? [1, 6] : [6, 6]);
    g.beginPath(); w.p.forEach((q, i) => i ? g.lineTo(q.x, q.y) : g.moveTo(q.x, q.y)); g.stroke();
    g.setLineDash([]);
    if (air === 'used') {
      // Both ways: commands one way, what devices report the other.
      g.fillStyle = C.wifi;
      for (let i = 0; i < 4; i++) {
        const f = quiet ? (i + 1) / 5 : (now / 3200 + (i >> 1) / 2) % 1, q = w.p[Math.round((i & 1 ? 1 - f : f) * (w.p.length - 1))];
        g.beginPath(); g.arc(q.x, q.y, 3 * k, 0, 7); g.fill();
      }
    }
    g.globalAlpha = 1;
  }

  function drawLink(l, focus, now) {
    const on = !focus || l.a === focus || l.b === focus, k = (l.a.p.k + l.b.p.k) / 2;
    // From surface to surface, so no line runs across a ball.
    const dx = l.b.p.x - l.a.p.x, dy = l.b.p.y - l.a.p.y, len = Math.hypot(dx, dy);
    if (len <= l.a.r + l.b.r + 2) return;
    const cut = (n, s) => ({ x: n.p.x + dx / len * n.r * s, y: n.p.y + dy / len * n.r * s, d: n.p.d });
    const a = cut(l.a, 1), b = cut(l.b, -1);
    g.globalAlpha = fog((a.d + b.d) / 2) * (on ? 1 : .16);
    g.strokeStyle = C.l[l.t];
    g.lineWidth = [1, 1.2, 1.6, 2.1, 2.7][l.t] * k * (on && focus ? 1.35 : 1);
    g.lineCap = 'round';
    g.setLineDash(l.t ? [] : [1, 5]);
    g.beginPath(); g.moveTo(a.x, a.y); g.lineTo(b.x, b.y); g.stroke();
    g.setLineDash([]);
    if (l !== hop) return;
    // Beads run from this device along its way to the coordinator.
    const from = l.a.i === 0 ? a : b, to = l.a.i === 0 ? b : a;
    g.fillStyle = C.self;
    g.globalAlpha = on ? 1 : .3;
    for (let i = 0; i < 3; i++) {
      const f = quiet ? (i + 1) / 4 : (now / 2400 + i / 3) % 1;
      g.beginPath(); g.arc(from.x + (to.x - from.x) * f, from.y + (to.y - from.y) * f, 2.6 * k, 0, 7); g.fill();
    }
  }

  function drawNode(n, focus, near, now) {
    const p = n.p, r = Math.max(.5, n.r), base = n.type === 0 ? C.coord : n.i === 0 ? C.self : C.node;
    const dim = focus && !near.has(n), a = fog(p.d) * (dim ? .3 : 1);
    if (n.ask === 1 && !quiet) {  // still to be asked
      const f = (now / 1400 + start(n.addr, 4)) % 1;
      g.globalAlpha = (1 - f) * .5 * a; g.strokeStyle = base; g.lineWidth = 1.2;
      g.beginPath(); g.arc(p.x, p.y, r * (1 + f * 1.5), 0, 7); g.stroke();
    }
    g.globalAlpha = 1; g.fillStyle = C.card;
    g.beginPath(); g.arc(p.x, p.y, r + 2, 0, 7); g.fill();
    g.globalAlpha = a;
    const s = g.createRadialGradient(p.x - r * .38, p.y - r * .42, r * .08, p.x, p.y, r);
    s.addColorStop(0, mix(base, '#ffffff', .62)); s.addColorStop(.45, base); s.addColorStop(1, mix(base, '#000000', .28));
    g.fillStyle = s;
    g.beginPath(); g.arc(p.x, p.y, r, 0, 7); g.fill();
    if (n === focus) {
      g.globalAlpha = 1; g.strokeStyle = C.ink; g.lineWidth = 1.5;
      g.beginPath(); g.arc(p.x, p.y, r + 4, 0, 7); g.stroke();
    }
    g.globalAlpha = 1;
  }

  function labels(focus, near, way) {
    const boxes = [];
    const put = (text, x, y, font, color, own) => {
      g.font = font;
      const w = g.measureText(text).width, b = [x - w / 2 - 3, y - 8, x + w / 2 + 3, y + 8];
      if (b[0] < 0) { x -= b[0]; b[2] -= b[0]; b[0] = 0; }
      if (b[2] > W0) { x -= b[2] - W0; b[0] -= b[2] - W0; b[2] = W0; }
      if (boxes.some(o => b[0] < o[2] && b[2] > o[0] && b[1] < o[3] && b[3] > o[1])) return false;
      // Lesser labels also keep off the nodes.
      if (own && nodes.some(n => n !== own && n.p.x + n.r > b[0] && n.p.x - n.r < b[2] && n.p.y + n.r > b[1] + 2 && n.p.y - n.r < b[3] - 2)) return false;
      boxes.push(b);
      g.lineJoin = 'round'; g.lineWidth = 4; g.strokeStyle = C.card; g.strokeText(text, x, y);
      g.fillStyle = color; g.fillText(text, x, y);
      return true;
    };
    g.textAlign = 'center'; g.textBaseline = 'middle';
    const fam = getComputedStyle(document.body).fontFamily;
    if (way && (!focus || focus === way.a || focus === way.b)) {
      const top = way.p.reduce((a, b) => b.y < a.y ? b : a);
      put('Wi-Fi', top.x, Math.max(10, top.y - 11), '600 12px ' + fam, air === 'lost' ? C.sub : C.wifi);
    }
    const few = nodes.filter(n => n.type !== 2).length <= 14 * zoom * zoom;  // zooming in makes room for more
    const rank = n => n === focus ? 0 : n.i === 0 ? 1 : n.type === 0 ? 2 : near.has(n) ? 3 : 4 + n.p.d;
    for (const n of nodes.slice().sort((a, b) => rank(a) - rank(b))) {
      const main = n === focus || n.i === 0 || n.type === 0;
      if (!main && !(focus ? near.has(n) : few && n.type !== 2)) continue;
      const text = names(n.i), font = (main ? '600 12px ' : '12px ') + fam, x = n.p.x, y = n.p.y, own = main || focus ? null : n;
      g.font = font;
      const side = n.r + 7 + g.measureText(text).width / 2;
      // Below its node, or wherever else around it there is room.
      [[x, y + n.r + 12], [x, y - n.r - 11], [x + side, y], [x - side, y]].some(at => put(text, at[0], at[1], font, main ? C.ink : C.sub, own));
    }
    if (focus) for (const l of links) {
      if ((l.a !== focus && l.b !== focus) || !l.q) continue;
      const o = l.a === focus ? l.b : l.a, f = .58;
      put(String(l.q), focus.p.x + (o.p.x - focus.p.x) * f, focus.p.y + (o.p.y - focus.p.y) * f, '600 12px ' + fam, C.ink);
    }
  }

  function frame(now) {
    raf = 0;
    if (!cv || !cv.isConnected) return stop();
    const dt = Math.min(50, now - last || 16);
    last = now;
    if (heat) { step(); if (nodes.length < 60) step(); }
    refit(.08);
    if (!pts.size) {
      if (spin && !quiet && picked < 0) yaw += dt * .00012;
      yaw += vx; pitch = clampPitch(pitch + vy); vx *= .93; vy *= .93;
    }
    draw(now);
    // With reduced motion nothing moves by itself: draw only on changes.
    if (!quiet) raf = requestAnimationFrame(frame);
  }
  const clampPitch = p => Math.max(-.2, Math.min(1.35, p));
  const again = () => { if (quiet) draw(performance.now()); };

  function at(x, y) {
    let best = -1, bd = 24 * 24;
    for (const n of nodes) {
      if (!n.p) continue;
      const d = (n.p.x - x) ** 2 + (n.p.y - y) ** 2 - n.p.k * 40;
      if (d < bd) { bd = d; best = n.i; }
    }
    return best;
  }
  function pos(ev) { const r = cv.getBoundingClientRect(); return [ev.clientX - r.left, ev.clientY - r.top]; }
  const gap = () => { const p = Array.from(pts.values()); return Math.hypot(p[0][0] - p[1][0], p[0][1] - p[1][1]); };
  function zoomBy(k) { zoom = Math.max(.6, Math.min(4, zoom * k)); again(); }

  function resize() {
    if (!cv) return;
    W0 = cv.clientWidth; H0 = cv.clientHeight; dpr = Math.min(2.5, window.devicePixelRatio || 1);
    cv.width = Math.round(W0 * dpr); cv.height = Math.round(H0 * dpr);
    draw(performance.now());
  }

  function mount(el, opt) {
    if (cv === el) return;
    stop();
    cv = el; g = cv.getContext('2d'); onPick = opt.pick; names = opt.name;
    quiet = matchMedia('(prefers-reduced-motion: reduce)').matches;
    pts.clear(); hover = -1; zoom = 1; spin = true;
    colors();
    cv.onpointerdown = ev => { cv.setPointerCapture(ev.pointerId); pts.set(ev.pointerId, pos(ev)); moved = 0; vx = vy = 0; if (pts.size === 2) pinch = gap(); };
    cv.onpointermove = ev => {
      const p = pos(ev), was = pts.get(ev.pointerId);
      if (!was) { const h = ev.pointerType === 'mouse' ? at(p[0], p[1]) : -1; if (h !== hover) { hover = h; cv.style.cursor = h < 0 ? 'grab' : 'pointer'; again(); } return; }
      pts.set(ev.pointerId, p);
      if (pts.size === 2) { const d = gap(); if (pinch) zoomBy(d / pinch); pinch = d; moved = 99; return; }
      const dx = p[0] - was[0], dy = p[1] - was[1];
      moved += Math.abs(dx) + Math.abs(dy);
      if (moved < 5) return;
      spin = false; hover = -1;
      vx = dx * .008; vy = dy * .006;
      yaw += vx; pitch = clampPitch(pitch + vy); again();
    };
    cv.onpointerup = cv.onpointercancel = ev => { pts.delete(ev.pointerId); pinch = 0; };
    // Picking may open a page, which browsers allow in a click but not everywhere in a pointerup.
    cv.onclick = ev => { if (moved < 5) onPick(at(...pos(ev))); };
    cv.onpointerleave = () => { if (hover >= 0) { hover = -1; again(); } };
    cv.onwheel = ev => { if (!ev.ctrlKey && !ev.metaKey) return; ev.preventDefault(); zoomBy(Math.exp(-ev.deltaY * .01)); };
    cv.onkeydown = ev => {
      const k = { ArrowLeft: [-.15, 0], ArrowRight: [.15, 0], ArrowUp: [0, -.12], ArrowDown: [0, .12] }[ev.key];
      if (k) { spin = false; yaw += k[0]; pitch = clampPitch(pitch + k[1]); }
      else if (ev.key === '+' || ev.key === '=') zoomBy(1.2);
      else if (ev.key === '-') zoomBy(1 / 1.2);
      else return;
      ev.preventDefault(); again();
    };
    resize();
    raf = requestAnimationFrame(frame);
  }
  function stop() { cancelAnimationFrame(raf); raf = 0; cv = g = null; }
  function pick(i) { picked = i; if (quiet) refit(1); again(); }
  // Forgets the layout, for a new drawing.
  function clear() { nodes = []; links = []; byAddr = new Map(); hop = null; picked = hover = -1; heat = 0; }

  // '' without one, else used, ready or lost.
  function wifi(state) { if (state !== air) { air = state; again(); } }

  window.addEventListener('resize', resize);
  const dark = matchMedia('(prefers-color-scheme: dark)');
  if (dark.addEventListener) dark.addEventListener('change', () => { colors(); again(); });  // Safari 13 has none
  return { mount, data, pick, wifi, clear, zoomBy, tier, links: () => links };
})();
