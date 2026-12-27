// SPDX-License-Identifier: GPL-3.0-or-later
// The ESP8266 on the serial adapter: what it is, a copy of its flash, and what
// is written. Espressif's esptool-js, which this site has beside it, speaks to
// the chip's own downloader.
//
// A plain adapter has no lines to the chip's reset and IO0, so the user puts
// it into the downloader and takes it out again. Nothing here counts on a
// restart, and nothing listens to the firmware afterwards: ZigRouter has the
// Zigbee chip on that line and says nothing there.
const BAUD = 115200, MB = 1 << 20;

// What the page has words for (x.<code>).
function fault(code, data) {
  const e = new Error(code);
  e.known = true; e.code = code; e.data = data || {};
  return e;
}
function pause(ms) { return new Promise(r => setTimeout(r, ms)); }
function hex(b) { return Array.from(new Uint8Array(b), x => x.toString(16).padStart(2, '0')).join(''); }

// The chip tells the MD5 of what is in its flash, and browsers have none.
const TURNS = [[7, 12, 17, 22], [5, 9, 14, 20], [4, 11, 16, 23], [6, 10, 15, 21]];
const SINES = Array.from({ length: 64 }, (_, i) => Math.floor(Math.abs(Math.sin(i + 1)) * 4294967296) | 0);
function md5(data) {
  const all = new Uint8Array((data.length + 72 >> 6) * 64), v = new DataView(all.buffer);
  let s = [0x67452301, 0xefcdab89 | 0, 0x98badcfe | 0, 0x10325476];
  all.set(data);
  all[data.length] = 128;
  v.setUint32(all.length - 8, data.length * 8, true);
  for (let at = 0; at < all.length; at += 64) {
    let [a, b, c, d] = s;
    for (let i = 0; i < 64; i++) {
      const r = i >> 4;
      const f = r === 0 ? b & c | ~b & d : r === 1 ? d & b | ~d & c : r === 2 ? b ^ c ^ d : c ^ (b | ~d);
      const g = r === 0 ? i : r === 1 ? 5 * i + 1 & 15 : r === 2 ? 3 * i + 5 & 15 : 7 * i & 15;
      const x = a + f + SINES[i] + v.getInt32(at + 4 * g, true) | 0, n = TURNS[r][i & 3];
      a = d; d = c; c = b;
      b = b + (x << n | x >>> 32 - n) | 0;
    }
    s = [s[0] + a | 0, s[1] + b | 0, s[2] + c | 0, s[3] + d | 0];
  }
  const out = new DataView(new ArrayBuffer(16));
  s.forEach((x, i) => out.setInt32(4 * i, x, true));
  return hex(out.buffer);
}

// The file that belongs to this very page, checked before the chip is touched.
let coming = null;
function firmware() {
  if (!coming) {
    coming = (async () => {
      let d = null;
      try {
        const r = await fetch('./firmware/' + INSTALL.bin.file);
        if (r.ok) d = new Uint8Array(await r.arrayBuffer());
      } catch (e) { /* no network */ }
      if (!d) throw fault('download');
      if (d.length !== INSTALL.bin.size || hex(await crypto.subtle.digest('SHA-256', d)) !== INSTALL.bin.sha256) throw fault('damaged');
      return d;
    })();
    coming.catch(() => { coming = null; });
  }
  return coming;
}
// Whether a file is a copy of all that such a chip has in its flash.
function copyOf(data, size) {
  if (data.length !== size) throw fault('bkSize', { n: Math.round(data.length / MB * 10) / 10, want: size / MB });
  if (data[0] !== 0xe9) throw fault('bkOther');
  return data;
}

class Loader {
  constructor(port) {
    this.port = port;
    this.gone = new Promise((_, no) => { this.left = e => { if (e.target === port) no(fault('portGone')); }; });
    this.gone.catch(() => {});
    navigator.serial.addEventListener('disconnect', this.left);
  }
  during(work) { return Promise.race([work, this.gone]); }
  // What a call threw, as something the page has words for.
  why(e, code) {
    if (e.known) return e;
    console.warn(e);
    return this.port.connected === false ? fault('portGone') : fault(code, { why: String(e.message || e).slice(0, 120) });
  }
  // Which chip it is. Nothing is written.
  async look() {
    let lib, found = false;
    try { lib = await import(INSTALL.tool); } catch (e) { throw fault('download'); }
    this.transport = new lib.Transport(this.port, false);
    // One speed all the way: changing it closes the port, and jumper wires
    // are happier at this one.
    this.tool = new lib.ESPLoader({ transport: this.transport, baudrate: BAUD, romBaudrate: BAUD, serialOptions: { bufferSize: 8192 },
      terminal: { clean() {}, write() {}, writeLine() {} } });
    // Before the library puts its program into a chip that can't be meant.
    const detect = this.tool.detectChip.bind(this.tool);
    this.tool.detectChip = async (mode, tries) => {
      await detect(mode, tries);
      found = true;
      const chip = this.tool.chip.CHIP_NAME;
      if (chip !== 'ESP8266') throw fault('wrongChip', { chip: chip });
    };
    try { await this.during(this.tool.main()); } catch (e) {
      if (e.known) throw e;
      if (e instanceof lib.UnexpectedChipIdError || e instanceof lib.UnexpectedChipMagicError) throw fault('wrongChip', { chip: '?' });
      if (!this.port.readable) throw fault(this.port.connected === false ? 'portGone' : 'portBusy');
      throw this.why(e, found ? 'stopped' : 'noBoard');
    }
    const size = await this.during(this.tool.detectFlashSize()).catch(e => { if (e.known) throw e; return ''; });
    const m = /^(\d+)(KB|MB)$/.exec(size || '');
    if (!m) throw fault('noFlash');
    this.flash = m[1] * (m[2] === 'MB' ? MB : 1024);
    if (this.flash < INSTALL.flash) throw fault('smallFlash', { n: this.flash / MB, want: INSTALL.flash / MB });
    const mac = await this.during(this.tool.chip.readMac(this.tool)).catch(e => { if (e.known) throw e; return ''; });
    // ZigRouter calls its hotspot after the last two bytes.
    return { flash: this.flash / MB, id: mac.replaceAll(':', '').slice(-4).toUpperCase() };
  }
  // All of its flash, in pieces: the chip sends an MD5 behind each.
  async copy(say) {
    const all = new Uint8Array(this.flash), step = 0x10000;
    try {
      for (let at = 0; at < all.length; at += step) {
        const part = await this.during(this.tool.readFlash(at, step, (_, n) => say((at + n) / all.length)));
        if (part.length !== step || hex(await this.during(this.transport.read(3000))) !== md5(part)) throw new Error('MD5 at ' + at);
        all.set(part, at);
      }
    } catch (e) { throw this.why(e, 'copy'); }
    return all;
  }
  // Erases everything, writes from the start of the flash, and has the chip
  // read it back. say(stage, part of it)
  async write(image, say) {
    try {
      say('erase', 0);
      await this.during(this.tool.eraseFlash());
      say('write', 0);
      await this.during(this.tool.writeFlash({ fileArray: [{ data: image, address: 0 }], flashMode: 'keep', flashFreq: 'keep', flashSize: 'keep',
        eraseAll: false, compress: true, calculateMD5Hash: md5, reportProgress: (_, n, all) => say(n < all ? 'write' : 'verify', n / all) }));
    } catch (e) { throw /MD5/.test(e.message) ? fault('verify') : this.why(e, 'write'); }
  }
  async close() {
    const line = this.transport;
    this.transport = null;
    navigator.serial.removeEventListener('disconnect', this.left);
    if (!line) return;
    // The library sends a block again when no answer came, also long after the
    // adapter was pulled out: into the next try, on the same port.
    line.write = async () => { throw new Error('closed'); };
    await Promise.race([line.disconnect().catch(e => console.warn(e)), pause(3000)]);
  }
}
